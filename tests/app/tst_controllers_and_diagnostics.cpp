// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ApplicationController.h"
#include "ConfigStore.h"
#include "DiagnosticsReporter.h"
#include "LogTabController.h"
#include "PreferencesController.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/Pcre2SearchBackend.h"
#include "qlogg/core/Types.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <functional>
#include <limits>

using qlogg::app::AppConfig;
using qlogg::app::ApplicationController;
using qlogg::app::ConfigStore;
using qlogg::app::DiagnosticsReporter;
using qlogg::app::LogTabController;
using qlogg::app::PreferencesController;
using qlogg::app::SearchEngineProbeResult;

namespace {

bool waitUntil(const std::function<bool()>& predicate, int timeoutMs = 4000) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() >= timeoutMs) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QTest::qWait(10);
    }
    return true;
}

struct ScopedForceJitFailure {
    explicit ScopedForceJitFailure(bool force) {
        qlogg::core::detail::setForceJitFailureForTesting(force);
    }
    ~ScopedForceJitFailure() {
        qlogg::core::detail::setForceJitFailureForTesting(false);
    }
};

} // namespace

class ControllersAndDiagnosticsTest : public QObject {
    Q_OBJECT

private slots:
    void diagnosticsReporterFormatRefreshAndClipboard() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        qlogg::core::ChunkCacheCoordinator cache;
        ConfigStore store(root.filePath(QStringLiteral("cfg")),
                          root.filePath(QStringLiteral("state")));
        store.loadConfig();

        int probeCalls = 0;
        DiagnosticsReporter reporter(cache, store, [&probeCalls]() {
            ++probeCalls;
            SearchEngineProbeResult res;
            res.vectorscanCompiled = true;
            res.vectorscanPlatformSupported = true;
            res.vectorscanVersion = QStringLiteral("5.4.11");
            res.pcre2Version = QStringLiteral("10.44");
            res.pcre2JitAvailable = true;
            res.pcre2JitStatus = QStringLiteral("JIT OK");
            return res;
        });
        reporter.setPortalStateProbe([]() { return true; });

        QSignalSpy reportSpy(&reporter, &DiagnosticsReporter::reportChanged);
        QSignalSpy copySpy(&reporter, &DiagnosticsReporter::copiedToClipboard);

        reporter.refresh();
        QCOMPARE(reportSpy.count(), 1);
        QVERIFY(probeCalls >= 2);

        const QString report = reporter.reportText();
        QVERIFY(report.contains(QStringLiteral("QLogg Diagnostics Report")));
        QVERIFY(report.contains(QStringLiteral(QT_VERSION_STR)));
        QVERIFY(report.contains(QString::fromLatin1(qVersion())));
        QVERIFY(report.contains(QStringLiteral("QPA Platform:")));
        QVERIFY(report.contains(QStringLiteral("CPU SIMD Capabilities:")));
        QVERIFY(report.contains(QStringLiteral("Vectorscan Version: 5.4.11")));
        QVERIFY(report.contains(QStringLiteral("libpcre2-8 Version: 10.44")));
        QVERIFY(report.contains(QStringLiteral("libpcre2-8 JIT Probe: JIT OK")));
        QVERIFY(report.contains(QStringLiteral("Flatpak Sandbox (/.flatpak-info):")));
        QVERIFY(report.contains(QStringLiteral("active portal tab(s)")));
        QVERIFY(report.contains(QStringLiteral("Staging Cache Path:")));
        QVERIFY(report.contains(QStringLiteral("ChunkCache Resident:")));
        QVERIFY(report.contains(QStringLiteral("Config Schema Version: 1")));
        QVERIFY(!reporter.summaryText().isEmpty());

        reporter.copyToClipboard();
        QCOMPARE(copySpy.count(), 1);
        if (QClipboard* cb = QGuiApplication::clipboard(); cb != nullptr) {
            QCOMPARE(cb->text(), report);
        }

        // Verify default probe detects forced PCRE2 JIT denial cleanly.
        {
            const ScopedForceJitFailure guard(true);
            const SearchEngineProbeResult probed = DiagnosticsReporter::defaultSearchEngineProbe();
            QVERIFY(!probed.pcre2JitAvailable);
            QVERIFY(probed.pcre2JitStatus.contains(QStringLiteral("Interpreter")));
            QVERIFY(!probed.pcre2Version.isEmpty());
        }
    }

    void preferencesControllerClampingAndShortcutConflicts() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        ConfigStore store(root.filePath(QStringLiteral("cfg")),
                          root.filePath(QStringLiteral("state")));
        store.loadConfig();

        int applyCount = 0;
        AppConfig lastApplied;
        PreferencesController prefs(store, [&](const AppConfig& cfg) {
            ++applyCount;
            lastApplied = cfg;
        });

        // Clamping and snapping checks
        prefs.setMonoFontSizePx(2);
        QCOMPARE(prefs.monoFontSizePx(), 9);
        prefs.setMonoFontSizePx(99);
        QCOMPARE(prefs.monoFontSizePx(), 28);
        prefs.setMonoFontSizePx(15);
        QCOMPARE(prefs.monoFontSizePx(), 15);

        prefs.setSplitRatio(0.01);
        QVERIFY(qFuzzyCompare(prefs.splitRatio(), 0.15));
        prefs.setSplitRatio(0.99);
        QVERIFY(qFuzzyCompare(prefs.splitRatio(), 0.85));
        prefs.setSplitRatio(std::numeric_limits<double>::quiet_NaN());
        QVERIFY(qFuzzyCompare(prefs.splitRatio(), 0.65));

        prefs.setWorkerThreads(-5);
        QCOMPARE(prefs.workerThreads(), 0);
        QVERIFY(prefs.effectiveWorkerThreads() >= 1 && prefs.effectiveWorkerThreads() <= 12);
        prefs.setWorkerThreads(99);
        QCOMPARE(prefs.workerThreads(), 16);
        QCOMPARE(prefs.effectiveWorkerThreads(), 16);

        prefs.setPerTabCacheMiB(16);
        QCOMPARE(prefs.perTabCacheMiB(), 64);
        prefs.setPerTabCacheMiB(512);
        QCOMPARE(prefs.perTabCacheMiB(), 256);
        prefs.setPerTabCacheMiB(128);
        QCOMPARE(prefs.perTabCacheMiB(), 128);

        prefs.setGlobalCacheMiB(10);
        QCOMPARE(prefs.globalCacheMiB(), 64);
        prefs.setGlobalCacheMiB(99999);
        QCOMPARE(prefs.globalCacheMiB(), 4096);
        prefs.setGlobalCacheMiB(512);
        QCOMPARE(prefs.globalCacheMiB(), 512);

        prefs.setCacheQuotaGiB(1);
        QCOMPARE(prefs.cacheQuotaGiB(), 8);
        prefs.setCacheQuotaGiB(100);
        QCOMPARE(prefs.cacheQuotaGiB(), 32);
        prefs.setCacheQuotaGiB(16);
        QCOMPARE(prefs.cacheQuotaGiB(), 16);

        prefs.setPollIntervalMs(10);
        QCOMPARE(prefs.pollIntervalMs(), 100);
        prefs.setPollIntervalMs(5000);
        QCOMPARE(prefs.pollIntervalMs(), 1000);
        prefs.setPollIntervalMs(250);
        QCOMPARE(prefs.pollIntervalMs(), 250);

        QSignalSpy themeSpy(&prefs, &PreferencesController::themeChanged);
        prefs.setTheme(QStringLiteral("LIGHT"));
        QCOMPARE(prefs.theme(), QStringLiteral("light"));
        QVERIFY(!prefs.isDarkTheme());
        QCOMPARE(themeSpy.count(), 1);
        prefs.setTheme(QStringLiteral("bogus"));
        QCOMPARE(prefs.theme(), QStringLiteral("dark"));
        QVERIFY(prefs.isDarkTheme());
        QCOMPARE(themeSpy.count(), 2);

        prefs.setDefaultFallbackEncoding(QStringLiteral("gb18030"));
        QCOMPARE(prefs.defaultFallbackEncoding(), QStringLiteral("GB18030"));
        QCOMPARE(prefs.availableEncodings().size(), 10);

        QVERIFY(applyCount > 0);
        QCOMPARE(lastApplied.view.monoFontSizePx, 15);

        // Keyboard shortcuts: all 14 actions + key formatting + conflict rejection
        QCOMPARE(prefs.shortcutEntries().size(), 14);
        QCOMPARE(prefs.formatKeyCombination(Qt::Key_Control, Qt::ControlModifier), QString());
        QCOMPARE(prefs.formatKeyCombination(Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier),
                 QStringLiteral("Ctrl+Shift+K"));

        const QString conflictErr =
            prefs.recordShortcut(QStringLiteral("open"), QStringLiteral("Ctrl+W"));
        QVERIFY(!conflictErr.isEmpty());
        QCOMPARE(prefs.shortcutForAction(QStringLiteral("open")), QStringLiteral("Ctrl+O"));

        QVERIFY(!prefs.recordShortcut(QStringLiteral("open"), QString()).isEmpty());
        QVERIFY(!prefs.recordShortcut(QStringLiteral("unknownAction"), QStringLiteral("Ctrl+K"))
                     .isEmpty());

        QSignalSpy shortcutSpy(&prefs, &PreferencesController::shortcutsChanged);
        QCOMPARE(prefs.recordShortcut(QStringLiteral("open"), QStringLiteral("Ctrl+Shift+O")),
                 QString());
        QCOMPARE(prefs.shortcutForAction(QStringLiteral("open")), QStringLiteral("Ctrl+Shift+O"));
        QCOMPARE(shortcutSpy.count(), 1);

        prefs.removeShortcut(QStringLiteral("open"));
        QCOMPARE(prefs.shortcutForAction(QStringLiteral("open")), QString());

        prefs.restoreDefaultShortcuts();
        QCOMPARE(prefs.shortcutForAction(QStringLiteral("open")), QStringLiteral("Ctrl+O"));

        prefs.resetAllToDefaults();
        QCOMPARE(prefs.monoFontSizePx(), 13);
        QCOMPARE(prefs.perTabCacheMiB(), 64);
        QCOMPARE(prefs.theme(), QStringLiteral("dark"));
        QVERIFY(!prefs.thirdPartyNoticesText().isEmpty());
    }

    void applicationControllerLiveApplyAndSessionRestore() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        const QString cfgDir = root.filePath(QStringLiteral("cfg"));
        const QString stateDir = root.filePath(QStringLiteral("state"));
        const QString utf16Path = root.filePath(QStringLiteral("utf16_crlf.log"));

        // Write UTF-16LE with BOM + CRLF lines
        {
            QFile f(utf16Path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QByteArray raw;
            raw.append(static_cast<char>(0xFFU));
            raw.append(static_cast<char>(0xFEU));
            const QString content = QStringLiteral("INFO alpha\r\nERROR beta\r\nWARN gamma\r\n");
            for (const QChar ch : content) {
                const char16_t u = ch.unicode();
                raw.append(static_cast<char>(u & 0xFFU));
                raw.append(static_cast<char>((u >> 8U) & 0xFFU));
            }
            f.write(raw);
            f.close();
        }

        {
            ApplicationController appCtrl(cfgDir, stateDir);
            appCtrl.openFiles({QUrl::fromLocalFile(utf16Path)});
            QCOMPARE(appCtrl.tabCount(), 1);

            LogTabController* tab = appCtrl.activeTab();
            QVERIFY(tab != nullptr);
            QVERIFY(waitUntil([tab]() { return !tab->isIndexing() && tab->totalLines() == 3; }));
            QCOMPARE(tab->encodingName(), QStringLiteral("UTF-16LE"));
            QCOMPARE(tab->lineEndingMode(), qlogg::core::LineEndingMode::CrLf);

            // Live-apply preferences to open tab
            PreferencesController* prefs = appCtrl.preferencesController();
            QVERIFY(prefs != nullptr);
            prefs->setWrapLines(true);
            prefs->setShowLineNumbers(false);
            prefs->setSplitRatio(0.5);
            prefs->setPerTabCacheMiB(128);
            QCOMPARE(tab->wrapLines(), true);
            QCOMPARE(tab->showGutter(), false);
            QVERIFY(qFuzzyCompare(tab->splitRatio(), 0.5));
            QCOMPARE(tab->tailCacheStatusText(), QStringLiteral("128 MiB"));

            tab->toggleBookmark(1);
            tab->setTopLine(2);
            tab->setLeftColumn(5);
            appCtrl.updateWindowGeometry(1400, 920, false);
            appCtrl.saveSession();
        }

        // Restore into a brand-new ApplicationController instance
        {
            ApplicationController restored(cfgDir, stateDir);
            QCOMPARE(restored.sessionState().windowWidth, 1400);
            QCOMPARE(restored.sessionState().windowHeight, 920);

            restored.restoreSession();
            QCOMPARE(restored.tabCount(), 1);
            LogTabController* tab = restored.activeTab();
            QVERIFY(tab != nullptr);
            QVERIFY(waitUntil([tab]() { return !tab->isIndexing() && tab->totalLines() == 3; }));
            QCOMPARE(tab->encodingName(), QStringLiteral("UTF-16LE"));
            QCOMPARE(tab->leftColumn(), 5);
            QCOMPARE(tab->bookmarks().size(), 1);
            QCOMPARE(tab->bookmarks().first().toLongLong(), 1LL);
        }
    }

    void logTabControllerEscalationReanchoringAndDetachedTeardown() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString logPath = dir.filePath(QStringLiteral("service.log"));
        const QString rotatedPath = dir.filePath(QStringLiteral("service.log.1"));
        {
            QFile f(logPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("line-one\nline-two\n");
            f.close();
        }

        qlogg::core::ChunkCacheCoordinator cache;
        LogTabController tab(1, cache, 2);
        tab.setPollIntervalMs(100);
        tab.openFile(logPath);

        QVERIFY(waitUntil([&tab]() { return !tab.isIndexing() && tab.totalLines() == 2; }));
        const auto genBefore = tab.contentGeneration();

        QSignalSpy confirmSpy(&tab, &LogTabController::portalConfirmDialogRequested);
        QSignalSpy resetSpy(&tab, &LogTabController::documentReset);

        tab.requestParentFolderPortalAccess(QUrl::fromLocalFile(dir.path()));
        QCOMPARE(confirmSpy.count(), 1);
        QVERIFY(confirmSpy.takeFirst().at(0).toString().endsWith(QStringLiteral("/service.log")));

        tab.confirmParentFolderPortalAccess();
        QVERIFY(tab.isEscalatedToFolderPortal());

        // Re-anchoring must NOT emit a spurious rotation/documentReset.
        QTest::qWait(250);
        QCOMPARE(resetSpy.count(), 0);
        QCOMPARE(tab.contentGeneration(), genBefore);

        // Simulate rename-based log rotation; directory-portal fstatat polling should reopen.
        QVERIFY(QFile::rename(logPath, rotatedPath));
        {
            QFile f(logPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("rot-1\nrot-2\nrot-3\n");
            f.close();
        }

        QVERIFY(waitUntil([&tab, genBefore]() {
            return tab.contentGeneration() > genBefore && !tab.isIndexing() &&
                   tab.totalLines() == 3;
        }));

        // Non-blocking detached teardown must return promptly and be idempotent.
        QElapsedTimer teardownTimer;
        teardownTimer.start();
        tab.shutdownDetached();
        tab.shutdownDetached();
        QVERIFY(teardownTimer.elapsed() < 500);
    }
};

QTEST_MAIN(ControllersAndDiagnosticsTest)

#include "tst_controllers_and_diagnostics.moc"
