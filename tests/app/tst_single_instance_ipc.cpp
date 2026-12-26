// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "SingleInstanceService.h"

#include <QCoreApplication>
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

#include <algorithm>
#include <filesystem>

using qlogg::app::SingleInstanceService;

class SingleInstanceIpcTest : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_xdgRoot;
    QByteArray m_prevConfigHome;
    QByteArray m_prevCacheHome;
    QByteArray m_prevStateHome;
    QByteArray m_prevDataHome;
    bool m_hadConfigHome = false;
    bool m_hadCacheHome = false;
    bool m_hadStateHome = false;
    bool m_hadDataHome = false;

private slots:
    void initTestCase() {
        QVERIFY(m_xdgRoot.isValid());
        const QString cfgDir = m_xdgRoot.filePath(QStringLiteral("config"));
        const QString cacheDir = m_xdgRoot.filePath(QStringLiteral("cache"));
        const QString stateDir = m_xdgRoot.filePath(QStringLiteral("state"));
        const QString dataDir = m_xdgRoot.filePath(QStringLiteral("data"));
        QVERIFY(QDir().mkpath(cfgDir));
        QVERIFY(QDir().mkpath(cacheDir));
        QVERIFY(QDir().mkpath(stateDir));
        QVERIFY(QDir().mkpath(dataDir));

        m_hadConfigHome = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
        m_hadCacheHome = qEnvironmentVariableIsSet("XDG_CACHE_HOME");
        m_hadStateHome = qEnvironmentVariableIsSet("XDG_STATE_HOME");
        m_hadDataHome = qEnvironmentVariableIsSet("XDG_DATA_HOME");
        m_prevConfigHome = qgetenv("XDG_CONFIG_HOME");
        m_prevCacheHome = qgetenv("XDG_CACHE_HOME");
        m_prevStateHome = qgetenv("XDG_STATE_HOME");
        m_prevDataHome = qgetenv("XDG_DATA_HOME");

        qputenv("XDG_CONFIG_HOME", cfgDir.toUtf8());
        qputenv("XDG_CACHE_HOME", cacheDir.toUtf8());
        qputenv("XDG_STATE_HOME", stateDir.toUtf8());
        qputenv("XDG_DATA_HOME", dataDir.toUtf8());
    }

    void cleanupTestCase() {
        auto restoreEnv = [](const char* name, bool had, const QByteArray& prev) {
            if (had) {
                qputenv(name, prev);
            } else {
                qunsetenv(name);
            }
        };
        restoreEnv("XDG_CONFIG_HOME", m_hadConfigHome, m_prevConfigHome);
        restoreEnv("XDG_CACHE_HOME", m_hadCacheHome, m_prevCacheHome);
        restoreEnv("XDG_STATE_HOME", m_hadStateHome, m_prevStateHome);
        restoreEnv("XDG_DATA_HOME", m_hadDataHome, m_prevDataHome);
    }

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

    void secondStartListeningRejectedWhilePrimaryAlive() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("mutex.sock"));
        const QString sampleFile = dir.filePath(QStringLiteral("forwarded.log"));
        {
            QFile f(sampleFile);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("primary-receives-this\n");
            f.close();
        }

        SingleInstanceService primary(sockPath);
        QVERIFY(primary.startListening());
        QVERIFY(primary.isListening());
        QCOMPARE(primary.socketPath(), sockPath);

        QSignalSpy spy(&primary, &SingleInstanceService::openFilesRequested);

        {
            // Critical mutual-exclusion regression test: a second instance binding the same socket
            // must fail startListening() without stealing or unlinking the primary listener.
            SingleInstanceService secondary(sockPath);
            QVERIFY(!secondary.startListening());
            QVERIFY(!secondary.isListening());
            QVERIFY(primary.isListening());
            QVERIFY(QFile::exists(sockPath));

            QVERIFY(secondary.tryForwardOpenFiles({sampleFile}, QStringLiteral("tok")));
            QVERIFY(spy.count() == 1 || spy.wait(2000));
            QCOMPARE(spy.count(), 1);

            const QList<QVariant> args = spy.takeFirst();
            const QStringList paths = args.at(0).toStringList();
            QCOMPARE(paths.size(), 1);
            QCOMPARE(args.at(1).toString(), QStringLiteral("tok"));

            std::error_code ec;
            const auto expected = std::filesystem::weakly_canonical(
                std::filesystem::path(sampleFile.toStdString()), ec);
            QVERIFY(!ec);
            QCOMPARE(paths.first(), QString::fromStdString(expected.string()));
        }

        // Destroying secondary must still leave primary alive and able to receive messages.
        QVERIFY(primary.isListening());
        QVERIFY(QFile::exists(sockPath));
        SingleInstanceService third(sockPath);
        QVERIFY(third.tryForwardOpenFiles({sampleFile}, QStringLiteral("tok-after-destroy")));
        QVERIFY(spy.count() == 1 || spy.wait(2000));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(1).toString(), QStringLiteral("tok-after-destroy"));
    }

    void idempotentStartStopAndInvalidPaths() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("idempotent.sock"));

        SingleInstanceService service(sockPath);
        QVERIFY(service.startListening());
        QVERIFY(service.isListening());
        // Second startListening() on already-listening instance is idempotent and returns true.
        QVERIFY(service.startListening());
        QVERIFY(service.isListening());

        service.stopListening();
        QVERIFY(!service.isListening());
        // Second stopListening() is a safe no-op.
        service.stopListening();
        QVERIFY(!service.isListening());

        // Parent path blocked by a regular file -> mkpath() fails even under root.
        const QString blockerFile = dir.filePath(QStringLiteral("not_a_directory"));
        {
            QFile f(blockerFile);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("block");
            f.close();
        }
        SingleInstanceService badDirService(blockerFile + QStringLiteral("/sub/qlogg.sock"));
        QVERIFY(!badDirService.startListening());
        QVERIFY(!badDirService.isListening());

        // Overlong socket path (> sun_path limit) passes mkpath() and fails listen().
        const QString overlongPath =
            dir.filePath(QString(240, QLatin1Char('s')) + QStringLiteral(".sock"));
        SingleInstanceService overlongService(overlongPath);
        QVERIFY(!overlongService.startListening());
        QVERIFY(!overlongService.isListening());
    }

    void socketPathFallbacksDefaultAndCanonicalizePaths() {
        const QString expectedTemp = QDir::tempPath() + QStringLiteral("/qlogg.sock");

        // Flatpak with empty XDG_RUNTIME_DIR falls back to qtRuntimeLocation.
        QCOMPARE(SingleInstanceService::socketPathForEnvironment(true, QString(),
                                                                 QStringLiteral("/tmp/qt-rt")),
                 QStringLiteral("/tmp/qt-rt/app/io.github.jatkeshave.QLogg/qlogg.sock"));
        // Flatpak with both empty falls back to QDir::tempPath().
        QCOMPARE(SingleInstanceService::socketPathForEnvironment(true, QString(), QString()),
                 expectedTemp);
        // Host with empty qtRuntimeLocation falls back to xdgRuntimeDir.
        QCOMPARE(SingleInstanceService::socketPathForEnvironment(
                     false, QStringLiteral("/run/user/1000"), QString()),
                 QStringLiteral("/run/user/1000/qlogg.sock"));
        // Host with both empty falls back to QDir::tempPath().
        QCOMPARE(SingleInstanceService::socketPathForEnvironment(false, QString(), QString()),
                 expectedTemp);

        // defaultSocketPath() and default-constructed service use a non-empty qlogg.sock path.
        const QString defPath = SingleInstanceService::defaultSocketPath();
        QVERIFY(defPath.endsWith(QStringLiteral("/qlogg.sock")));
        SingleInstanceService defaultSvc;
        QCOMPARE(defaultSvc.socketPath(), defPath);
        QVERIFY(!defaultSvc.isListening());

        // canonicalizePaths() skips empty strings and resolves both existing & nonexistent paths.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString subDir = dir.filePath(QStringLiteral("sub"));
        QVERIFY(QDir().mkpath(subDir));
        const QString existingFile = dir.filePath(QStringLiteral("sub/../real.log"));
        {
            QFile f(dir.filePath(QStringLiteral("real.log")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("x");
            f.close();
        }
        const QString missingFile = dir.filePath(QStringLiteral("does_not_exist/ghost.log"));

        const QStringList canonical =
            SingleInstanceService::canonicalizePaths({QString(), existingFile, missingFile});
        QCOMPARE(canonical.size(), 2);
        QVERIFY(canonical.at(0).endsWith(QStringLiteral("/real.log")));
        QVERIFY(!canonical.at(0).contains(QStringLiteral("/../")));
        QVERIFY(canonical.at(1).endsWith(QStringLiteral("/does_not_exist/ghost.log")));
    }

    void framingChunkedDeliveryAndMalformedPayloads() {
        // Empty payload framing produces 4 zero length bytes.
        const QByteArray emptyFramed = SingleInstanceService::frameMessage(QByteArray{});
        QCOMPARE(emptyFramed.size(), 4);
        QCOMPARE(emptyFramed, QByteArray(4, '\0'));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // sendRawFrame() to a nonexistent socket fails cleanly.
        SingleInstanceService missingClient(dir.filePath(QStringLiteral("missing.sock")));
        QVERIFY(!missingClient.sendRawFrame(emptyFramed));

        const QString sockPath = dir.filePath(QStringLiteral("proto.sock"));
        SingleInstanceService server(sockPath);
        QVERIFY(server.startListening());
        QSignalSpy spy(&server, &SingleInstanceService::openFilesRequested);

        SingleInstanceService client(sockPath);

        // 1. Malformed JSON, non-object JSON, and unknown command are safely ignored.
        QVERIFY(client.sendRawFrame(SingleInstanceService::frameMessage("{not valid json")));
        QVERIFY(client.sendRawFrame(SingleInstanceService::frameMessage("[1,2,3]")));
        QVERIFY(client.sendRawFrame(SingleInstanceService::frameMessage(R"({"command":"ping"})")));
        QTest::qWait(80);
        QCOMPARE(spy.count(), 0);

        // 2. Oversized payload in tryForwardOpenFiles() returns false (> 1 MiB).
        const QString hugePath = dir.filePath(QString(1024, QLatin1Char('p')));
        QStringList manyPaths;
        manyPaths.reserve(1100);
        for (int idx = 0; idx < 1100; ++idx) {
            manyPaths.append(hugePath + QString::number(idx));
        }
        QVERIFY(!client.tryForwardOpenFiles(manyPaths));

        // 3. XDG_ACTIVATION_TOKEN env fallback when activationToken parameter is empty.
        const bool hadToken = qEnvironmentVariableIsSet("XDG_ACTIVATION_TOKEN");
        const QByteArray prevToken = qgetenv("XDG_ACTIVATION_TOKEN");
        qputenv("XDG_ACTIVATION_TOKEN", "env-token-42");
        QVERIFY(client.tryForwardOpenFiles({}));
        if (hadToken) {
            qputenv("XDG_ACTIVATION_TOKEN", prevToken);
        } else {
            qunsetenv("XDG_ACTIVATION_TOKEN");
        }
        QVERIFY(spy.count() == 1 || spy.wait(2000));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(1).toString(), QStringLiteral("env-token-42"));

        // 4. Split/chunked frame delivery over raw QLocalSocket + mixed paths array filtering.
        {
            const QByteArray payload =
                R"({"command":"openFiles","paths":["/tmp/one.log",42,null,"/tmp/two.log"],)"
                R"("activationToken":"chunked"})";
            const QByteArray framed = SingleInstanceService::frameMessage(payload);
            QVERIFY(framed.size() > 10);

            QLocalSocket raw;
            raw.connectToServer(sockPath, QIODevice::WriteOnly);
            QVERIFY(raw.waitForConnected(2000));

            // Deliver 2 bytes of header, then remaining 2 bytes + first half, then rest.
            QCOMPARE(raw.write(framed.constData(), 2), 2LL);
            QVERIFY(raw.waitForBytesWritten(1000));
            QTest::qWait(30);
            QCOMPARE(spy.count(), 0);

            const qsizetype mid = framed.size() / 2;
            QCOMPARE(raw.write(framed.constData() + 2, mid - 2), static_cast<qint64>(mid - 2));
            QVERIFY(raw.waitForBytesWritten(1000));
            QTest::qWait(30);
            QCOMPARE(spy.count(), 0);

            QCOMPARE(raw.write(framed.constData() + mid, framed.size() - mid),
                     static_cast<qint64>(framed.size() - mid));
            QVERIFY(raw.waitForBytesWritten(1000));
            raw.disconnectFromServer();

            QVERIFY(spy.count() == 1 || spy.wait(2000));
            QCOMPARE(spy.count(), 1);
            const QList<QVariant> args = spy.takeFirst();
            QCOMPARE(args.at(0).toStringList(),
                     (QStringList{QStringLiteral("/tmp/one.log"), QStringLiteral("/tmp/two.log")}));
            QCOMPARE(args.at(1).toString(), QStringLiteral("chunked"));
        }

        // 5. Two back-to-back frames in a single write both dispatch cleanly.
        {
            const QByteArray f1 = SingleInstanceService::frameMessage(
                R"({"command":"openFiles","paths":["/tmp/a"],"activationToken":"t1"})");
            const QByteArray f2 = SingleInstanceService::frameMessage(
                R"({"command":"openFiles","paths":["/tmp/b"],"activationToken":"t2"})");
            QVERIFY(client.sendRawFrame(f1 + f2));
            QVERIFY(spy.count() >= 2 || spy.wait(2000));
            if (spy.count() < 2) {
                QVERIFY(spy.wait(2000));
            }
            QCOMPARE(spy.count(), 2);
            QCOMPARE(spy.at(0).at(1).toString(), QStringLiteral("t1"));
            QCOMPARE(spy.at(1).at(1).toString(), QStringLiteral("t2"));
            spy.clear();
        }

        // 6. Cumulative buffer overflow (> kMaxMessageBytes + 4) aborts client cleanly.
        {
            QLocalSocket raw;
            raw.connectToServer(sockPath, QIODevice::WriteOnly);
            QVERIFY(raw.waitForConnected(2000));

            QByteArray chunk1(4, '\0');
            qToLittleEndian<std::uint32_t>(SingleInstanceService::kMaxMessageBytes,
                                           reinterpret_cast<uchar*>(chunk1.data()));
            chunk1.append(QByteArray(
                static_cast<qsizetype>(SingleInstanceService::kMaxMessageBytes) - 16, ' '));
            qint64 written = 0;
            const qint64 totalBytes = static_cast<qint64>(chunk1.size());
            while (written < totalBytes) {
                const qint64 step = std::min<qint64>(65536, totalBytes - written);
                const qint64 n = raw.write(chunk1.constData() + written, step);
                QVERIFY(n > 0);
                written += n;
                raw.flush();
                QCoreApplication::processEvents();
            }
            QTest::qWait(40);

            const QByteArray overflowTail(64, ' ');
            static_cast<void>(raw.write(overflowTail));
            raw.flush();
            QTest::qWait(80);
            QCOMPARE(spy.count(), 0);
        }
    }
};

QTEST_MAIN(SingleInstanceIpcTest)
#include "tst_single_instance_ipc.moc"
