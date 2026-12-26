// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "SingleInstanceService.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <filesystem>

using qlogg::app::SingleInstanceService;

class SingleInstanceIpcTest : public QObject {
    Q_OBJECT

private slots:
    void flatpakAndHostSocketPaths() {
        const QString flatpakPath = SingleInstanceService::socketPathForEnvironment(
            true, QStringLiteral("/run/user/1000"), QStringLiteral("/tmp/runtime"));
        QCOMPARE(flatpakPath,
                 QStringLiteral("/run/user/1000/app/io.github.jatkeshave.QLogg/qlogg.sock"));

        const QString hostPath = SingleInstanceService::socketPathForEnvironment(
            false, QStringLiteral("/run/user/1000"), QStringLiteral("/run/user/1000/qt"));
        QCOMPARE(hostPath, QStringLiteral("/run/user/1000/qt/qlogg.sock"));
    }

    void framingAndRoundTrip() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("test.sock"));

        SingleInstanceService server(sockPath);
        QVERIFY(server.startListening());
        QVERIFY(server.isListening());

        QSignalSpy spy(&server, &SingleInstanceService::openFilesRequested);
        SingleInstanceService client(sockPath);

        const QString sampleFile = dir.filePath(QStringLiteral("sample.log"));
        QFile f(sampleFile);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("hello\n");
        f.close();

        QVERIFY(client.tryForwardOpenFiles({sampleFile}, QStringLiteral("tok-123")));
        QVERIFY(spy.count() == 1 || spy.wait(2000));
        QCOMPARE(spy.count(), 1);

        const QList<QVariant> args = spy.takeFirst();
        const QStringList paths = args.at(0).toStringList();
        const QString token = args.at(1).toString();
        QCOMPARE(paths.size(), 1);
        QCOMPARE(token, QStringLiteral("tok-123"));

        std::error_code ec;
        const auto expected =
            std::filesystem::weakly_canonical(std::filesystem::path(sampleFile.toStdString()), ec);
        QVERIFY(!ec);
        QCOMPARE(paths.first(), QString::fromStdString(expected.string()));
    }

    void rejectOversizedMessage() {
        const QByteArray oversized(
            static_cast<qsizetype>(SingleInstanceService::kMaxMessageBytes) + 1, 'x');
        QVERIFY(SingleInstanceService::frameMessage(oversized).isEmpty());

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("oversize.sock"));

        SingleInstanceService server(sockPath);
        QVERIFY(server.startListening());
        QSignalSpy spy(&server, &SingleInstanceService::openFilesRequested);

        // Send crafted header claiming > 1 MiB payload
        QByteArray badHeader(4, '\0');
        qToLittleEndian<std::uint32_t>(SingleInstanceService::kMaxMessageBytes + 128u,
                                       reinterpret_cast<uchar*>(badHeader.data()));
        SingleInstanceService client(sockPath);
        QVERIFY(client.sendRawFrame(badHeader));
        QTest::qWait(100);
        QCOMPARE(spy.count(), 0);
    }

    void staleSocketProbeAndRecovery() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("stale.sock"));

        // Create a stale socket file with no active listener.
        QFile stale(sockPath);
        QVERIFY(stale.open(QIODevice::WriteOnly));
        stale.close();

        SingleInstanceService server(sockPath);
        QVERIFY(server.startListening());
        QVERIFY(server.isListening());
    }

    void nonListeningInstanceDoesNotUnlinkPrimarySocket() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("primary.sock"));

        SingleInstanceService primary(sockPath);
        QVERIFY(primary.startListening());
        QVERIFY(QFile::exists(sockPath));

        {
            // Simulates --new-window / --diagnostics / qlogg - skipping listen()
            SingleInstanceService secondary(sockPath);
            QVERIFY(!secondary.isListening());
        }

        // Primary socket must still exist and accept connections.
        QVERIFY(QFile::exists(sockPath));
        SingleInstanceService client(sockPath);
        QSignalSpy spy(&primary, &SingleInstanceService::openFilesRequested);
        QVERIFY(client.tryForwardOpenFiles({}));
        QVERIFY(spy.count() == 1 || spy.wait(2000));
        QCOMPARE(spy.count(), 1);
    }
};

QTEST_MAIN(SingleInstanceIpcTest)
#include "tst_single_instance_ipc.moc"
