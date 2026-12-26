// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ApplicationController.h"
#include "ConfigStore.h"
#include "DiagnosticsReporter.h"
#include "HighlightersController.h"
#include "LogTabController.h"
#include "PredefinedFiltersController.h"
#include "PreferencesController.h"
#include "ScratchpadPipelineController.h"
#include "SearchController.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/Pcre2SearchBackend.h"
#include "qlogg/core/Types.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <functional>
#include <limits>
#include <type_traits>
#include <unistd.h>

// Qt 6.8 QQmlPrivate::singletonConstructionMode() prefers default construction over create().
static_assert(!std::is_default_constructible_v<qlogg::app::ApplicationController>);
static_assert(!std::is_default_constructible_v<qlogg::app::PreferencesController>);
static_assert(!std::is_default_constructible_v<qlogg::app::HighlightersController>);
static_assert(!std::is_default_constructible_v<qlogg::app::PredefinedFiltersController>);
static_assert(!std::is_default_constructible_v<qlogg::app::ScratchpadPipelineController>);
static_assert(!std::is_default_constructible_v<qlogg::app::DiagnosticsReporter>);

using qlogg::app::AppConfig;
using qlogg::app::ApplicationController;
using qlogg::app::ConfigStore;
using qlogg::app::DiagnosticsReporter;
using qlogg::app::LogTabController;
using qlogg::app::PreferencesController;
using qlogg::app::SearchController;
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

        // Verify /proc/cpuinfo SIMD detection on Linux does not return "unknown".
#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
        const QString simd = DiagnosticsReporter::detectCpuSimdCapabilities();
        QVERIFY(!simd.isEmpty());
        QVERIFY2(simd != QLatin1String("unknown"), qPrintable(simd));
#endif

        // Default-constructed reporter (null cache / null config) + setter / singleton coverage.
        {
            DiagnosticsReporter standalone(nullptr);
            DiagnosticsReporter::setInstance(&standalone);
            QCOMPARE(DiagnosticsReporter::instance(), &standalone);
            QCOMPARE(DiagnosticsReporter::create(nullptr, nullptr), &standalone);

            const QString standaloneReport = standalone.formatPlainText();
            QVERIFY(standaloneReport.contains(QStringLiteral("ChunkCache Stats: unavailable")));

            standalone.setChunkCache(&cache);
            standalone.setConfigStore(&store);
            standalone.setSearchProbe([]() {
                SearchEngineProbeResult r;
                r.vectorscanCompiled = false;
                r.vectorscanPlatformSupported = false;
                r.pcre2Version = QStringLiteral("10.44");
                r.pcre2JitAvailable = false;
                r.pcre2JitStatus = QStringLiteral("Interpreter");
                return r;
            });
            standalone.setPortalStateProbe([]() { return false; });
            standalone.refresh();
            QVERIFY(standalone.summaryText().contains(QStringLiteral("Vectorscan unavailable")));
            QVERIFY(standalone.summaryText().contains(QStringLiteral("PCRE2-Interp")));

            standalone.setSearchProbe([]() {
                SearchEngineProbeResult r;
                r.vectorscanCompiled = true;
                r.vectorscanPlatformSupported = false;
                r.vectorscanVersion = QStringLiteral("5.4.11");
                r.pcre2Version = QStringLiteral("10.44");
                r.pcre2JitAvailable = true;
                r.pcre2JitStatus = QStringLiteral("JIT OK");
                return r;
            });
            standalone.refresh();
            QVERIFY(standalone.summaryText().contains(QStringLiteral("CPU unsupported")));
            DiagnosticsReporter::setInstance(nullptr);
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

    void searchControllerPropertiesCombineOrBadgesAndNavigation() {
        using qlogg::core::FallbackReason;
        using qlogg::core::SearchEngineKind;

        // 1. Detached controller: setters, no-ops, null-owner guards, buildQuery, static helpers.
        SearchController sc;
        QSignalSpy patSpy(&sc, &SearchController::patternChanged);
        QSignalSpy reSpy(&sc, &SearchController::isRegexChanged);
        QSignalSpy csSpy(&sc, &SearchController::caseSensitiveChanged);
        QSignalSpy invSpy(&sc, &SearchController::invertMatchChanged);
        QSignalSpy errSpy(&sc, &SearchController::errorMessageChanged);
        QSignalSpy searchSpy(&sc, &SearchController::searchingChanged);
        QSignalSpy engSpy(&sc, &SearchController::engineStateChanged);

        sc.setPattern(QStringLiteral("foo"));
        sc.setPattern(QStringLiteral("foo"));
        QCOMPARE(patSpy.count(), 1);
        sc.setIsRegex(false);
        sc.setIsRegex(false);
        QCOMPARE(reSpy.count(), 1);
        sc.setCaseSensitive(false);
        sc.setCaseSensitive(false);
        QCOMPARE(csSpy.count(), 1);
        sc.setInvertMatch(true);
        sc.setInvertMatch(true);
        QCOMPARE(invSpy.count(), 1);
        sc.setSearching(true);
        sc.setSearching(true);
        QCOMPARE(searchSpy.count(), 1);
        sc.setErrorMessage(QStringLiteral("err"));
        sc.setErrorMessage(QStringLiteral("err"));
        QCOMPARE(errSpy.count(), 1);

        // Null-owner calls must be safe no-ops.
        sc.runSearch();
        sc.cancelSearch();
        sc.nextMatch();
        sc.prevMatch();
        sc.exportMatches(QUrl::fromLocalFile(QStringLiteral("/tmp/unused.log")));

        const auto query = sc.buildQuery(false);
        QCOMPARE(query.pattern, std::string("foo"));
        QVERIFY(!query.isRegex);
        QVERIFY(!query.caseSensitive);
        QVERIFY(query.invertMatch);
        QVERIFY(!query.preferVectorscan);

        // All engine badge formatting branches.
        QCOMPARE(SearchController::formatEngineBadge(SearchEngineKind::VectorscanSimd,
                                                     FallbackReason::None),
                 QStringLiteral("Vectorscan SIMD"));
        QCOMPARE(SearchController::formatEngineBadge(SearchEngineKind::Pcre2Interpreter,
                                                     FallbackReason::JitBlockedByPolicy),
                 QStringLiteral("PCRE2-Interp (JIT blocked)"));
        QCOMPARE(SearchController::formatEngineBadge(SearchEngineKind::Pcre2Jit,
                                                     FallbackReason::DisabledByUser),
                 QStringLiteral("PCRE2-JIT (SIMD disabled)"));
        QCOMPARE(SearchController::formatEngineBadge(SearchEngineKind::Pcre2Jit,
                                                     FallbackReason::UnsupportedVectorscanSyntax),
                 QStringLiteral("PCRE2-JIT (syntax fallback)"));
        QCOMPARE(SearchController::formatEngineBadge(SearchEngineKind::Pcre2Jit,
                                                     FallbackReason::JitBlockedByPolicy),
                 QStringLiteral("PCRE2-Interp (JIT blocked)"));
        QCOMPARE(
            SearchController::formatEngineBadge(SearchEngineKind::Pcre2Jit, FallbackReason::None),
            QStringLiteral("PCRE2-JIT"));

        sc.updateEngineState(SearchEngineKind::VectorscanSimd, FallbackReason::None);
        sc.updateEngineState(SearchEngineKind::VectorscanSimd, FallbackReason::None);
        QCOMPARE(engSpy.count(), 1);
        QVERIFY(!sc.isFallbackActive());
        QCOMPARE(sc.engineBadgeText(), QStringLiteral("Vectorscan SIMD"));

        sc.updateEngineState(SearchEngineKind::Pcre2Jit, FallbackReason::DisabledByUser);
        QVERIFY(sc.isFallbackActive());
        QCOMPARE(engSpy.count(), 2);

        // Static regex safety analyzers.
        QCOMPARE(SearchController::escapeRegexLiteral(QStringLiteral("a.b+c?")),
                 QStringLiteral(R"(a\.b\+c\?)"));
        QVERIFY(SearchController::containsNumberedBackref(QStringLiteral(R"((a)\1)")));
        QVERIFY(!SearchController::containsNumberedBackref(QStringLiteral(R"([\1])")));
        QVERIFY(!SearchController::containsNumberedBackref(QStringLiteral(R"(\Q\1\E)")));
        QVERIFY(!SearchController::containsNumberedBackref(QStringLiteral(R"(abc\)")));
        QVERIFY(!SearchController::containsNumberedBackref(QStringLiteral(R"(\Q\1)")));
        QVERIFY(!SearchController::containsNumberedBackref(QStringLiteral(R"([^\]\1])")));
        QVERIFY(SearchController::endsWithExtendedHashComment(QStringLiteral("(?x)foo # tail")));
        QVERIFY(
            !SearchController::endsWithExtendedHashComment(QStringLiteral("(?x)foo # line\nbar")));
        QVERIFY(!SearchController::endsWithExtendedHashComment(QStringLiteral("(?x)[#]bar")));
        QVERIFY(!SearchController::endsWithExtendedHashComment(QStringLiteral(R"((?x)\#bar)")));
        QVERIFY(!SearchController::endsWithExtendedHashComment(QStringLiteral("foo # not-ext")));

        // combineOrWith() across empty, literal, regex, backref, and (?x) comment cases.
        sc.setPattern(QString());
        QVERIFY(!sc.combineOrWith(QString(), false));
        QVERIFY(!sc.errorMessage().isEmpty());
        QVERIFY(sc.combineOrWith(QStringLiteral("a.b"), false));
        QCOMPARE(sc.pattern(), QStringLiteral("a.b"));
        QVERIFY(!sc.isRegex());
        QVERIFY(sc.combineOrWith(QStringLiteral("c+d"), false));
        QCOMPARE(sc.pattern(), QStringLiteral(R"((?:a\.b)|(?:c\+d))"));
        QVERIFY(sc.isRegex());
        QVERIFY(!sc.combineOrWith(QStringLiteral(R"((x)\1)"), true));
        QVERIFY(sc.errorMessage().contains(QStringLiteral("backref")));
        QVERIFY(!sc.combineOrWith(QStringLiteral("(?x)abc # comment"), true));
        QVERIFY(sc.errorMessage().contains(QStringLiteral("(?x)")));

        // 2. Attached SearchController: search, invalid regex error, wrap-around next/prev,
        //    empty search clear, cancelSearch, exportMatches.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString logPath = dir.filePath(QStringLiteral("search.log"));
        {
            QFile f(logPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("INFO 0\nERROR 1\nINFO 2\nERROR 3\nINFO 4\n");
            f.close();
        }

        qlogg::core::ChunkCacheCoordinator cache;
        LogTabController tab(1, cache, 2);
        tab.openFile(logPath);
        QVERIFY(waitUntil([&tab]() { return !tab.isIndexing() && tab.totalLines() == 5; }));

        SearchController* tabSearch = tab.search();
        QVERIFY(tabSearch != nullptr);
        tabSearch->exportMatches(QUrl()); // empty URL sets error
        QVERIFY(!tabSearch->errorMessage().isEmpty());

        // Invalid regex reports error cleanly.
        tabSearch->setPattern(QStringLiteral("[unclosed"));
        tabSearch->setIsRegex(true);
        tabSearch->runSearch();
        QVERIFY(waitUntil([tabSearch]() { return !tabSearch->isSearching(); }));
        QVERIFY(!tabSearch->errorMessage().isEmpty());

        // Valid search + nextMatch()/prevMatch() wrap-around.
        tabSearch->setPattern(QStringLiteral("ERROR"));
        tabSearch->setIsRegex(false);
        tabSearch->setCaseSensitive(true);
        tabSearch->runSearch();
        QVERIFY(waitUntil([&tab, tabSearch]() {
            return !tabSearch->isSearching() && tab.latestMatchSet() != nullptr;
        }));
        QCOMPARE(tabSearch->matchCount(), 2LL);
        QCOMPARE(tabSearch->limitExceededCount(), 0LL);
        QCOMPARE(tabSearch->oversizedLinesSkipped(), 0LL);
        QVERIFY(tabSearch->elapsedMs() >= 0.0);

        tab.setCursorLine(0);
        tabSearch->nextMatch();
        QCOMPARE(tab.cursorLine(), 1LL);
        tabSearch->nextMatch();
        QCOMPARE(tab.cursorLine(), 3LL);
        tabSearch->nextMatch(); // wraps to 1
        QCOMPARE(tab.cursorLine(), 1LL);
        tabSearch->prevMatch(); // wraps to 3
        QCOMPARE(tab.cursorLine(), 3LL);
        tabSearch->prevMatch();
        QCOMPARE(tab.cursorLine(), 1LL);

        // Export matches to file.
        const QString exportPath = dir.filePath(QStringLiteral("matches.txt"));
        tabSearch->exportMatches(QUrl::fromLocalFile(exportPath));
        QVERIFY(waitUntil([&exportPath]() {
            return QFileInfo::exists(exportPath) && QFileInfo(exportPath).size() > 0;
        }));
        QTest::qWait(20);

        // Cancel & clear search with empty pattern.
        tabSearch->cancelSearch();
        QVERIFY(!tabSearch->isSearching());
        tabSearch->setPattern(QString());
        tabSearch->runSearch();
        QCOMPARE(tabSearch->matchCount(), 0LL);
        tab.shutdownDetached();
    }

    void logTabControllerAndAppControllerEdgeCases() {
        // Static helpers: formatFileSize & encodingToString / encodingFromString
        QCOMPARE(LogTabController::formatFileSize(512ULL), QStringLiteral("512 B"));
        QCOMPARE(LogTabController::formatFileSize(2048ULL), QStringLiteral("2.0 KiB"));
        QCOMPARE(LogTabController::formatFileSize(3ULL * 1024ULL * 1024ULL),
                 QStringLiteral("3.0 MiB"));
        QCOMPARE(LogTabController::formatFileSize(2ULL * 1024ULL * 1024ULL * 1024ULL),
                 QStringLiteral("2.00 GiB"));

        const QStringList allEncNames{
            QStringLiteral("UTF-8"),        QStringLiteral("UTF-16LE"),
            QStringLiteral("UTF-16BE"),     QStringLiteral("UTF-32LE"),
            QStringLiteral("UTF-32BE"),     QStringLiteral("ISO-8859-1"),
            QStringLiteral("windows-1252"), QStringLiteral("Shift_JIS"),
            QStringLiteral("GB18030"),      QStringLiteral("EUC-KR"),
        };
        for (const QString& name : allEncNames) {
            const auto id = LogTabController::encodingFromString(name);
            QCOMPARE(LogTabController::encodingToString(id), name);
        }
        QCOMPARE(LogTabController::encodingFromString(QStringLiteral("unknown-enc")),
                 qlogg::core::EncodingId::Utf8);

        // Standalone PreferencesController helpers & singleton
        {
            PreferencesController standalone(nullptr);
            PreferencesController::setInstance(&standalone);
            QCOMPARE(PreferencesController::instance(), &standalone);
            QCOMPARE(PreferencesController::create(nullptr, nullptr), &standalone);
            QVERIFY(!standalone.appVersion().isEmpty());
            QCOMPARE(standalone.appId(), QStringLiteral("io.github.jatkeshave.QLogg"));
            QCOMPARE(standalone.licenseId(), QStringLiteral("Apache-2.0"));
            QVERIFY(!standalone.configFilePath().isEmpty());
            QCOMPARE(standalone.configSchemaVersion(), 1);
            QVERIFY(!standalone.configReadOnly());
            QVERIFY(standalone.configWarningMessage().isEmpty());
            QVERIFY(!standalone.stagingDirectoryPath().isEmpty());
            standalone.setEnableVectorscan(false);
            QVERIFY(!standalone.enableVectorscan());
            standalone.setWrapLines(true);
            QVERIFY(standalone.wrapLines());
            standalone.setShowLineNumbers(false);
            QVERIFY(!standalone.showLineNumbers());
            standalone.reloadFromStore(); // no-op when m_configStore == nullptr
            QCOMPARE(PreferencesController::actionDisplayName(QStringLiteral("customId")),
                     QStringLiteral("customId"));
            QCOMPARE(standalone.formatKeyCombination(Qt::Key_Backtab, Qt::ShiftModifier),
                     QStringLiteral("Shift+Tab"));
            QCOMPARE(standalone.recordShortcut(QStringLiteral("open"), QStringLiteral("Ctrl+O")),
                     QString()); // same sequence no-op
            standalone.removeShortcut(QStringLiteral("unknown"));
            standalone.removeShortcut(QStringLiteral("open"));
            standalone.removeShortcut(QStringLiteral("open")); // already empty no-op
            QVERIFY(PreferencesController::loadThirdPartyNoticesText(
                        QStringLiteral(":/does/not/exist.md"))
                        .contains(QStringLiteral("Apache-2.0")));
            PreferencesController::setInstance(nullptr);
        }

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString f1 = root.filePath(QStringLiteral("one.log"));
        const QString f2 = root.filePath(QStringLiteral("two.log"));
        for (const QString& p : {f1, f2}) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("line-a\nline-b\nline-c\n");
            f.close();
        }

        ApplicationController app(root.filePath(QStringLiteral("cfg")),
                                  root.filePath(QStringLiteral("state")));
        ApplicationController::setInstance(&app);
        QCOMPARE(ApplicationController::instance(), &app);
        QCOMPARE(ApplicationController::create(nullptr, nullptr), &app);
        QVERIFY(ApplicationController::autoWorkerThreadCount() >= 1U);
        QVERIFY(!app.hasAnyPortalTab());
        QVERIFY(!app.openPath(QStringLiteral("   ")));

        // Highlighter selector switching & disabling
        QVERIFY(!app.highlighterSetNames().isEmpty());
        QCOMPARE(app.activeHighlighterIndex(), 0);
        QVERIFY(!app.activeHighlighterName().isEmpty());
        app.setActiveHighlighterIndex(-1);
        QCOMPARE(app.activeHighlighterIndex(), -1);
        QCOMPARE(app.activeHighlighterName(), QString());
        app.setActiveHighlighterIndex(-1); // no-op
        app.setActiveHighlighterIndex(0);
        QCOMPARE(app.activeHighlighterIndex(), 0);

        // Open two tabs, dedupe existing, nextTab, sendSelectionToScratchpad, handleIpcOpenFiles
        QSignalSpy raiseSpy(&app, &ApplicationController::raiseWindowRequested);
        app.handleIpcOpenFiles({f1, f2}, QStringLiteral("tok-ipc"));
        QCOMPARE(raiseSpy.count(), 1);
        QCOMPARE(app.tabCount(), 2);
        QCOMPARE(app.tabs().size(), 2);
        QVERIFY(app.openPath(f1)); // focuses existing tab 0
        QCOMPARE(app.activeTabIndex(), 0);
        app.nextTab();
        QCOMPARE(app.activeTabIndex(), 1);
        app.sendSelectionToScratchpad(QStringLiteral("hello"));
        QCOMPARE(app.activeScreen(), 2);
        app.scratchpadController()->waitForIdle();

        // LogTabController bookmarks, banners, portal request error branches, stdin pipe tab
        LogTabController* tab = app.activeTab();
        QVERIFY(tab != nullptr);
        QVERIFY(waitUntil([tab]() { return !tab->isIndexing() && tab->totalLines() == 3; }));
        tab->toggleBookmark(0);
        tab->toggleBookmark(2);
        tab->setCursorLine(0);
        tab->nextBookmark();
        QCOMPARE(tab->cursorLine(), 2LL);
        tab->nextBookmark(); // wraps to 0
        QCOMPARE(tab->cursorLine(), 0LL);
        tab->prevBookmark(); // wraps to 2
        QCOMPARE(tab->cursorLine(), 2LL);
        tab->removeBookmark(2);
        QCOMPARE(tab->bookmarks().size(), 1);
        tab->clearBookmarks();
        QVERIFY(tab->bookmarks().isEmpty());

        tab->jumpToLine(2);
        QCOMPARE(tab->cursorLine(), 1LL);
        tab->setFollowTail(true);
        QCOMPARE(tab->tailCacheStatusText(), QStringLiteral("LIVE"));
        tab->setFollowTail(false);
        tab->setWindowedFallbackIndicator(true);
        QVERIFY(tab->warningStatusText().contains(QStringLiteral("Win")));
        tab->setWindowedFallbackIndicator(false);
        tab->dismissBanner();
        tab->requestParentFolderPortalAccess(
            QUrl::fromLocalFile(root.filePath(QStringLiteral("no"))));
        QCOMPARE(tab->bannerSeverity(), QStringLiteral("error"));
        tab->cancelParentFolderPortalAccess();

        // Stdin tab via POSIX pipe
        int pipeFds[2]{-1, -1};
        QCOMPARE(::pipe(pipeFds), 0);
        const char stdinData[] = "stdin-1\nstdin-2\n";
        const ssize_t wrote = ::write(pipeFds[1], stdinData, sizeof(stdinData) - 1U);
        QCOMPARE(wrote, static_cast<ssize_t>(sizeof(stdinData) - 1U));
        ::close(pipeFds[1]);
        app.openStdinTab(pipeFds[0]);
        QCOMPARE(app.tabCount(), 3);
        LogTabController* stdinTab = app.activeTab();
        QVERIFY(stdinTab != nullptr && stdinTab->isStdinTab());
        QVERIFY(waitUntil([stdinTab]() {
            const auto snap = stdinTab->latestSnapshot();
            return snap != nullptr && snap->isSourceComplete && !stdinTab->isIndexing() &&
                   stdinTab->totalLines() == 2;
        }));
        ::close(pipeFds[0]);
        QCoreApplication::processEvents();

        app.closeTab(2);
        app.closeTab(1);
        app.closeTab(0);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(app.tabCount(), 0);
        app.setActiveTabIndex(0);
        app.nextTab(); // no-op when <= 1 tab

        ApplicationController::setInstance(nullptr);
    }
};

QTEST_MAIN(ControllersAndDiagnosticsTest)

#include "tst_controllers_and_diagnostics.moc"
