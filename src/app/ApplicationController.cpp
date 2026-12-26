// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ApplicationController.h"

#include "LoggingCategories.h"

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
    const QString canonical = canonicalizePath(path);
    for (int i = 0; i < m_tabs.size(); ++i) {
        if (m_tabs.at(i)->canonicalPath() == canonical) {
            setActiveTabIndex(i);
            return;
        }
    }

    const qlogg::core::TabId tabId = m_nextTabId++;
    auto* tab = new LogTabController(tabId, m_chunkCache, m_workerThreads, this, m_textDecoder);
    configureTabFromConfig(*tab);

    m_tabs.append(tab);
    emit tabsChanged();
    setActiveTabIndex(static_cast<int>(m_tabs.size()) - 1);
    tab->openFile(path);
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
