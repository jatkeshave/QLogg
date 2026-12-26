// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ApplicationController.h"

#include "LoggingCategories.h"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QWindow>

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <thread>
#include <utility>

namespace qlogg::app {

ApplicationController* ApplicationController::s_instance = nullptr;

ApplicationController::ApplicationController(QObject* parent)
    : QObject(parent), m_configStore(), m_config(AppConfig::defaults()),
      m_workerThreads(autoWorkerThreadCount()) {
    initializeStoreAndPreferences();
}

ApplicationController::ApplicationController(QString configDir, QString stateDir, QObject* parent)
    : QObject(parent), m_configStore(std::move(configDir), std::move(stateDir)),
      m_config(AppConfig::defaults()), m_workerThreads(autoWorkerThreadCount()) {
    initializeStoreAndPreferences();
}

ApplicationController::~ApplicationController() {
    for (LogTabController* tab : m_tabs) {
        if (tab != nullptr) {
            tab->shutdownDetached();
            delete tab;
        }
    }
    m_tabs.clear();
    if (m_preferences && PreferencesController::instance() == m_preferences.get()) {
        PreferencesController::setInstance(nullptr);
    }
    if (m_highlighters && HighlightersController::instance() == m_highlighters.get()) {
        HighlightersController::setInstance(nullptr);
    }
    if (m_scratchpad && ScratchpadPipelineController::instance() == m_scratchpad.get()) {
        ScratchpadPipelineController::setInstance(nullptr);
    }
    if (m_predefinedFilters &&
        PredefinedFiltersController::instance() == m_predefinedFilters.get()) {
        PredefinedFiltersController::setInstance(nullptr);
    }
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

void ApplicationController::initializeStoreAndPreferences() {
    m_config = m_configStore.loadConfig();
    m_session = m_configStore.loadSession();
    m_textDecoder = std::make_shared<QtTextDecoder>();
    m_preferences = std::make_unique<PreferencesController>(
        m_configStore, [this](const AppConfig& cfg) { applyConfig(cfg); }, this);
    applyConfig(m_config);
    initializePhase3Controllers();
}

void ApplicationController::initializePhase3Controllers() {
    m_highlighters = std::make_unique<HighlightersController>(m_configStore, this);
    connect(m_highlighters.get(), &HighlightersController::ruleSetsSaved, this, [this]() {
        // Apply the set the user just saved on Screen 2 to every open Screen 1 tab and persist it.
        const auto& sets = m_highlighters->ruleSetConfigs();
        const int idx = m_highlighters->activeSetIndex();
        if (idx >= 0 && idx < sets.size()) {
            m_activeHighlighterId = sets.at(idx).id;
            m_highlighterDisabled = false;
            if (!m_configStore.isReadOnly()) {
                AppConfig cfg = m_configStore.currentConfig();
                cfg.activeHighlighterId = m_activeHighlighterId;
                cfg.highlighterDisabled = m_highlighterDisabled;
                static_cast<void>(m_configStore.saveConfig(cfg));
            }
        }
        resyncConfigFromStore();
        rebuildHighlighterSnapshot();
    });

    m_scratchpad = std::make_unique<ScratchpadPipelineController>(this);

    m_predefinedFilters = std::make_unique<PredefinedFiltersController>(m_configStore, this);
    m_predefinedFilters->setOpenPathFn([this](const QString& path) { return openPath(path); });
    m_predefinedFilters->setScreenSwitchFn([this](int screen) { setActiveScreen(screen); });
    m_predefinedFilters->setIsDirOpenFn(
        [this](const QString& dirPath) { return isStagedDirOpen(dirPath); });
    m_predefinedFilters->setConfigPersistedFn([this]() { resyncConfigFromStore(); });
    m_predefinedFilters->setApplyQueryFn(
        [this](const QString& pattern, bool isRegex, bool caseSensitive, bool combineOr) {
            LogTabController* tab = activeTab();
            if (tab == nullptr) {
                return false;
            }
            SearchController* search = tab->search();
            if (combineOr) {
                if (!search->combineOrWith(pattern, isRegex)) {
                    return false;
                }
            } else {
                search->setPattern(pattern);
                search->setIsRegex(isRegex);
                search->setCaseSensitive(caseSensitive);
            }
            search->runSearch();
            return true;
        });

    m_highlighterDisabled = m_config.highlighterDisabled;
    m_activeHighlighterId = m_config.activeHighlighterId;
    if (!m_highlighterDisabled && !m_config.highlighterSets.isEmpty()) {
        bool found = false;
        for (const HighlighterRuleSetConfig& set : m_config.highlighterSets) {
            if (set.id == m_activeHighlighterId) {
                found = true;
                break;
            }
        }
        if (!found) {
            m_activeHighlighterId = m_config.highlighterSets.constFirst().id;
        }
    }
    rebuildHighlighterSnapshot();
}

void ApplicationController::resyncConfigFromStore() {
    // Keep PreferencesController's working copy in sync so its next save does not overwrite
    // highlighter sets, predefined filters, or favorites written by Phase 3 controllers.
    m_config = m_configStore.currentConfig();
    if (m_preferences) {
        m_preferences->reloadFromStore();
    }
    if (m_predefinedFilters) {
        m_predefinedFilters->reloadFromStore();
    }
}

void ApplicationController::rebuildHighlighterSnapshot() {
    std::shared_ptr<const qlogg::core::HighlighterEngine> engine;
    if (!m_highlighterDisabled) {
        for (const HighlighterRuleSetConfig& set : m_config.highlighterSets) {
            if (set.id != m_activeHighlighterId) {
                continue;
            }
            qlogg::core::HighlighterRuleSet core;
            core.id = set.id.toStdString();
            core.name = set.name.toStdString();
            for (const HighlighterRuleConfig& rule : set.rules) {
                qlogg::core::HighlighterRule r;
                r.id = rule.id.toStdString();
                r.enabled = rule.enabled;
                r.pattern = rule.pattern.toStdString();
                r.isRegex = rule.isRegex;
                r.caseSensitive = rule.caseSensitive;
                r.scope = rule.scope == HighlighterRuleScope::WholeLine
                              ? qlogg::core::HighlighterScope::WholeLine
                              : qlogg::core::HighlighterScope::MatchSpan;
                r.fgColorHex = rule.fgColorHex.toStdString();
                r.bgColorHex = rule.bgColorHex.toStdString();
                core.rules.push_back(std::move(r));
            }
            auto compiled = qlogg::core::HighlighterEngine::compileShared(core);
            if (qlogg::core::isOk(compiled)) {
                engine = std::get<std::shared_ptr<const qlogg::core::HighlighterEngine>>(compiled);
            } else {
                qCWarning(lcUi) << "Highlighter set" << set.id << "failed to compile:"
                                << QString::fromStdString(qlogg::core::getError(compiled).message);
            }
            break;
        }
    }
    m_highlighter = std::move(engine);
    for (LogTabController* tab : m_tabs) {
        if (tab != nullptr) {
            tab->setHighlighterEngine(m_highlighter);
        }
    }
    emit highlighterSnapshotChanged();
}

QStringList ApplicationController::highlighterSetNames() const {
    QStringList names;
    names.reserve(m_config.highlighterSets.size());
    for (const HighlighterRuleSetConfig& set : m_config.highlighterSets) {
        names.append(set.name);
    }
    return names;
}

int ApplicationController::activeHighlighterIndex() const {
    if (m_highlighterDisabled) {
        return -1;
    }
    for (qsizetype i = 0; i < m_config.highlighterSets.size(); ++i) {
        if (m_config.highlighterSets.at(i).id == m_activeHighlighterId) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void ApplicationController::setActiveHighlighterIndex(int index) {
    if (index < 0 || index >= m_config.highlighterSets.size()) {
        if (m_highlighterDisabled) {
            return;
        }
        m_highlighterDisabled = true;
    } else {
        const QString id = m_config.highlighterSets.at(index).id;
        if (!m_highlighterDisabled && id == m_activeHighlighterId) {
            return;
        }
        m_highlighterDisabled = false;
        m_activeHighlighterId = id;
    }
    m_config.activeHighlighterId = m_activeHighlighterId;
    m_config.highlighterDisabled = m_highlighterDisabled;
    if (!m_configStore.isReadOnly()) {
        AppConfig cfg = m_configStore.currentConfig();
        cfg.activeHighlighterId = m_activeHighlighterId;
        cfg.highlighterDisabled = m_highlighterDisabled;
        static_cast<void>(m_configStore.saveConfig(cfg));
    }
    resyncConfigFromStore();
    rebuildHighlighterSnapshot();
}

QString ApplicationController::activeHighlighterName() const {
    const int idx = activeHighlighterIndex();
    return idx >= 0 ? m_config.highlighterSets.at(idx).name : QString();
}

void ApplicationController::setInstance(ApplicationController* instance) {
    s_instance = instance;
}

ApplicationController* ApplicationController::create(QQmlEngine* /*qmlEngine*/,
                                                     // cppcheck-suppress constParameterPointer
                                                     QJSEngine* jsEngine) {
    Q_ASSERT(s_instance != nullptr);
    if (jsEngine != nullptr && s_instance != nullptr) {
        QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    }
    return s_instance;
}

std::size_t ApplicationController::autoWorkerThreadCount() noexcept {
    const unsigned int hw = std::thread::hardware_concurrency();
    const unsigned int desired = (hw > 2U) ? (hw - 2U) : 1U;
    return static_cast<std::size_t>(std::clamp(desired, 1U, 12U));
}

void ApplicationController::applyConfig(const AppConfig& config) {
    m_config = config;
    m_workerThreads = (m_config.engine.workerThreads == 0)
                          ? autoWorkerThreadCount()
                          : static_cast<std::size_t>(
                                ConfigStore::clampWorkerThreads(m_config.engine.workerThreads));

    constexpr std::size_t kMiB = std::size_t{1024} * std::size_t{1024};
    m_chunkCache.setGlobalCeilingBytes(
        static_cast<std::size_t>(std::max(1, m_config.engine.globalCacheMiB)) * kMiB);

    for (LogTabController* tab : m_tabs) {
        if (tab != nullptr) {
            configureTabFromConfig(*tab);
        }
    }
    if (m_predefinedFilters) {
        m_predefinedFilters->refreshStagedArchives();
    }
}

void ApplicationController::configureTabFromConfig(LogTabController& tab) {
    constexpr std::size_t kMiB = std::size_t{1024} * std::size_t{1024};
    m_chunkCache.setPerTabQuotaBytes(
        tab.tabId(), static_cast<std::size_t>(std::max(1, m_config.engine.perTabCacheMiB)) * kMiB);
    tab.setPerTabCacheMiB(m_config.engine.perTabCacheMiB);
    tab.setWrapLines(m_config.view.wrapLines);
    tab.setShowGutter(m_config.view.showLineNumbers);
    tab.setSplitRatio(m_config.view.splitRatio);
    tab.setWorkerThreadCount(m_workerThreads);
    tab.setPreferVectorscan(m_config.engine.enableVectorscan);
    tab.setPollIntervalMs(m_config.encoding.pollIntervalMs);
    tab.setDefaultFallbackEncoding(
        LogTabController::encodingFromString(m_config.encoding.defaultFallback));
    constexpr std::uint64_t kGiB = std::uint64_t{1024} * std::uint64_t{1024} * std::uint64_t{1024};
    tab.setStagingQuotaBytes(
        static_cast<std::uint64_t>(std::max(1, m_config.archives.cacheQuotaGiB)) * kGiB);
    tab.setHighlighterEngine(m_highlighter);
}

void ApplicationController::restoreSession() {
    if (m_session.openTabs.isEmpty()) {
        return;
    }

    int restoredActiveIndex = -1;
    for (int i = 0; i < m_session.openTabs.size(); ++i) {
        const SessionTabState& tabState = m_session.openTabs.at(i);
        if (tabState.path.isEmpty() || ConfigStore::isPortalPath(tabState.path) ||
            !QFileInfo::exists(tabState.path)) {
            continue;
        }

        const QString canonical = canonicalizePath(tabState.path);
        bool duplicate = false;
        for (const LogTabController* existing : m_tabs) {
            if (existing != nullptr && existing->canonicalPath() == canonical) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }

        const qlogg::core::TabId tabId = m_nextTabId++;
        auto* tab = new LogTabController(tabId, m_chunkCache, m_workerThreads, this, m_textDecoder);
        configureTabFromConfig(*tab);
        m_tabs.append(tab);
        const int newIdx = static_cast<int>(m_tabs.size()) - 1;
        if (i == m_session.activeTabIndex) {
            restoredActiveIndex = newIdx;
        }
        tab->openFileWithSession(tabState.path, tabState.encoding, tabState.topLine,
                                 tabState.leftColumn, tabState.followTail, tabState.bookmarks);
    }

    if (!m_tabs.isEmpty()) {
        emit tabsChanged();
        setActiveTabIndex(restoredActiveIndex >= 0 ? restoredActiveIndex : 0);
    }
}

void ApplicationController::saveSession() {
    for (QWindow* win : QGuiApplication::topLevelWindows()) {
        if (win != nullptr && win->width() >= 640 && win->height() >= 480) {
            m_session.windowWidth = win->width();
            m_session.windowHeight = win->height();
            m_session.maximized = win->windowStates().testFlag(Qt::WindowMaximized);
            break;
        }
    }

    SessionState snapshot;
    snapshot.windowWidth = m_session.windowWidth;
    snapshot.windowHeight = m_session.windowHeight;
    snapshot.maximized = m_session.maximized;
    snapshot.activeTabIndex = -1;

    for (int i = 0; i < m_tabs.size(); ++i) {
        const LogTabController* tab = m_tabs.at(i);
        if (tab == nullptr || tab->isStdinTab() || tab->isPortalMount() ||
            (!tab->isArchiveTab() && !tab->stagedDirPath().isEmpty()) ||
            ConfigStore::isPortalPath(tab->filePath()) || tab->filePath().isEmpty()) {
            continue;
        }
        if (i == m_activeTabIndex) {
            snapshot.activeTabIndex = static_cast<int>(snapshot.openTabs.size());
        }

        SessionTabState tabState;
        tabState.path = tab->filePath();
        tabState.topLine = tab->topLine();
        tabState.leftColumn = tab->leftColumn();
        tabState.encoding = tab->encodingName();
        tabState.followTail = tab->followTail();
        if (const auto marks = tab->lineMarks()) {
            for (const qlogg::core::LineNumber line : marks->all()) {
                tabState.bookmarks.append(line);
            }
        }
        snapshot.openTabs.append(std::move(tabState));
    }

    m_session = snapshot;
    static_cast<void>(m_configStore.saveSession(m_session));
}

void ApplicationController::updateWindowGeometry(int width, int height, bool maximized) {
    if (width >= 640) {
        m_session.windowWidth = width;
    }
    if (height >= 480) {
        m_session.windowHeight = height;
    }
    m_session.maximized = maximized;
}

bool ApplicationController::hasAnyPortalTab() const noexcept {
    for (const LogTabController* tab : m_tabs) {
        if (tab != nullptr && tab->isPortalMount()) {
            return true;
        }
    }
    return false;
}

QVariantList ApplicationController::tabs() const {
    QVariantList list;
    list.reserve(m_tabs.size());
    for (LogTabController* tab : m_tabs) {
        list.append(QVariant::fromValue(tab));
    }
    return list;
}

void ApplicationController::setActiveTabIndex(int index) {
    if (m_tabs.isEmpty()) {
        if (m_activeTabIndex != -1) {
            m_activeTabIndex = -1;
            emit activeTabIndexChanged();
            emit activeTabChanged();
        }
        return;
    }

    const int clamped = std::clamp(index, 0, static_cast<int>(m_tabs.size()) - 1);
    if (m_activeTabIndex == clamped) {
        return;
    }

    if (m_activeTabIndex >= 0 && m_activeTabIndex < m_tabs.size()) {
        m_tabs[m_activeTabIndex]->setActiveTab(false);
    }
    m_activeTabIndex = clamped;
    m_tabs[m_activeTabIndex]->setActiveTab(true);
    emit activeTabIndexChanged();
    emit activeTabChanged();
}

LogTabController* ApplicationController::activeTab() const noexcept {
    if (m_activeTabIndex < 0 || m_activeTabIndex >= m_tabs.size()) {
        return nullptr;
    }
    return m_tabs.at(m_activeTabIndex);
}

void ApplicationController::setActiveScreen(int screenIndex) {
    const int clamped = std::clamp(screenIndex, 0, 4);
    if (m_activeScreen == clamped) {
        return;
    }
    m_activeScreen = clamped;
    emit activeScreenChanged();
}

void ApplicationController::openFiles(const QList<QUrl>& urls) {
    for (const QUrl& url : urls) {
        const QString local = url.isLocalFile() ? url.toLocalFile() : url.toString();
        if (!local.isEmpty()) {
            openLocalPath(local);
        }
    }
    if (!m_tabs.isEmpty()) {
        setActiveScreen(0);
    }
}

void ApplicationController::handleIpcOpenFiles(const QStringList& paths,
                                               const QString& activationToken) {
    for (const QString& path : paths) {
        if (!path.isEmpty()) {
            openLocalPath(path);
        }
    }
    if (!paths.isEmpty()) {
        setActiveScreen(0);
    }
    emit raiseWindowRequested(activationToken);
}

void ApplicationController::openLocalPath(const QString& path) {
    static_cast<void>(openPath(path));
}

bool ApplicationController::openPath(const QString& path) {
    if (path.trimmed().isEmpty()) {
        return false;
    }
    const QString canonical = canonicalizePath(path);
    for (int i = 0; i < m_tabs.size(); ++i) {
        if (m_tabs.at(i)->canonicalPath() == canonical) {
            setActiveTabIndex(i);
            return true;
        }
    }

    const qlogg::core::TabId tabId = m_nextTabId++;
    auto* tab = new LogTabController(tabId, m_chunkCache, m_workerThreads, this, m_textDecoder);
    configureTabFromConfig(*tab);

    m_tabs.append(tab);
    emit tabsChanged();
    setActiveTabIndex(static_cast<int>(m_tabs.size()) - 1);
    tab->openFile(path);
    return true;
}

void ApplicationController::openStagedHandle(qlogg::core::StagedHandle handle,
                                             const QString& displayName) {
    const qlogg::core::TabId tabId = m_nextTabId++;
    auto* tab = new LogTabController(tabId, m_chunkCache, m_workerThreads, this, m_textDecoder);
    configureTabFromConfig(*tab);

    m_tabs.append(tab);
    emit tabsChanged();
    setActiveTabIndex(static_cast<int>(m_tabs.size()) - 1);
    tab->openStagedHandle(std::move(handle), displayName);
    setActiveScreen(0);
}

bool ApplicationController::isStagedDirOpen(const QString& dirPath) const {
    if (dirPath.isEmpty()) {
        return false;
    }
    const QString cleaned = QDir::cleanPath(dirPath);
    for (const LogTabController* tab : m_tabs) {
        if (tab != nullptr && !tab->stagedDirPath().isEmpty() &&
            QDir::cleanPath(tab->stagedDirPath()) == cleaned) {
            return true;
        }
    }
    return false;
}

void ApplicationController::openStdinTab(int stdinFd) {
    const qlogg::core::TabId tabId = m_nextTabId++;
    auto* tab = new LogTabController(tabId, m_chunkCache, m_workerThreads, this, m_textDecoder);
    configureTabFromConfig(*tab);

    m_tabs.append(tab);
    emit tabsChanged();
    setActiveTabIndex(static_cast<int>(m_tabs.size()) - 1);
    tab->openStdin(stdinFd);
}

void ApplicationController::closeTab(int index) {
    if (index < 0 || index >= m_tabs.size()) {
        return;
    }

    LogTabController* tab = m_tabs.takeAt(index);
    const int oldActive = m_activeTabIndex;
    if (m_tabs.isEmpty()) {
        m_activeTabIndex = -1;
    } else if (oldActive >= m_tabs.size()) {
        m_activeTabIndex = static_cast<int>(m_tabs.size()) - 1;
    } else if (oldActive > index) {
        m_activeTabIndex = oldActive - 1;
    }

    if (tab != nullptr) {
        tab->shutdownDetached();
        tab->deleteLater();
    }

    emit tabsChanged();
    if (m_activeTabIndex != oldActive) {
        emit activeTabIndexChanged();
    }
    if (m_activeTabIndex >= 0 && m_activeTabIndex < m_tabs.size()) {
        m_tabs.at(m_activeTabIndex)->setActiveTab(true);
    }
    emit activeTabChanged();
}

void ApplicationController::nextTab() {
    if (m_tabs.size() <= 1) {
        return;
    }
    setActiveTabIndex((m_activeTabIndex + 1) % static_cast<int>(m_tabs.size()));
}

void ApplicationController::sendSelectionToScratchpad(const QString& text) {
    emit scratchpadRequested(text);
    if (m_scratchpad) {
        m_scratchpad->setRawInput(text);
    }
    setActiveScreen(2);
}

QString ApplicationController::canonicalizePath(const QString& path) {
    std::error_code ec;
    const auto canonical =
        std::filesystem::weakly_canonical(std::filesystem::path(path.toStdString()), ec);
    if (!ec && !canonical.empty()) {
        return QString::fromStdString(canonical.string());
    }
    return QFileInfo(path).absoluteFilePath();
}

} // namespace qlogg::app
