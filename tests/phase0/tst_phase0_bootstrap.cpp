// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include <QProcess>
#include <QString>
#include <QTest>

class Phase0BootstrapTest : public QObject {
    Q_OBJECT

private slots:
    void versionFlagPrintsVersionAndExitsZero() {
        QProcess proc;
        proc.start(QStringLiteral(QLOGG_EXECUTABLE_PATH), {QStringLiteral("--version")});
        QVERIFY2(proc.waitForStarted(5000), "Failed to start qlogg executable");
        QVERIFY2(proc.waitForFinished(5000), "qlogg --version timed out");

        QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(proc.exitCode(), 0);
        const QString stdoutText = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
        QCOMPARE(stdoutText, QStringLiteral("QLogg 0.1.0"));
    }

    void diagnosticsFlagExitsZero() {
        QProcess proc;
        proc.start(QStringLiteral(QLOGG_EXECUTABLE_PATH), {QStringLiteral("--diagnostics")});
        QVERIFY2(proc.waitForStarted(5000), "Failed to start qlogg executable");
        QVERIFY2(proc.waitForFinished(5000), "qlogg --diagnostics timed out");

        QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(proc.exitCode(), 0);
        const QString stdoutText = QString::fromUtf8(proc.readAllStandardOutput());
        QVERIFY2(stdoutText.contains(QStringLiteral("0.1.0")),
                 "Diagnostics output missing app version");
        QVERIFY2(stdoutText.contains(QStringLiteral("Qt Compile Version:")),
                 "Diagnostics output missing Qt compile version");
        QVERIFY2(stdoutText.contains(QStringLiteral("Qt Runtime Version:")),
                 "Diagnostics output missing Qt runtime version");
    }
};

QTEST_MAIN(Phase0BootstrapTest)
#include "tst_phase0_bootstrap.moc"
