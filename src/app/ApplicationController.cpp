// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ApplicationController.h"

#include "LoggingCategories.h"

#include <QFileInfo>

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <thread>

namespace qlogg::app {

ApplicationController* ApplicationController::s_instance = nullptr;

ApplicationController::ApplicationController(QObject* parent)
    : QObject(parent), m_config(AppConfig::defaults()), m_workerThreads(autoWorkerThreadCount()) {
    constexpr std::size_t kMiB = std::size_t{1024} * std::size_t{1024};
    m_chunkCache.setGlobalCeilingBytes(
        static_cast<std::size_t>(std::max(1, m_config.engine.globalCacheMiB)) * kMiB);
}

ApplicationController::~ApplicationController() {
    for (LogTabController* tab : m_tabs) {
        if (tab) {
            tab->shutdownDetached();
            delete tab;
        }
    }
    m_tabs.clear();
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

void ApplicationController::setInstance(ApplicationController* instance) {
    s_instance = instance;
}

ApplicationController* ApplicationController::create(QQmlEngine* /*qmlEngine*/,
                                                     // cppcheck-suppress constParameterPointer
                                                     QJSEngine* jsEngine) {
    Q_ASSERT(s_instance != nullptr);
    if (jsEngine && s_instance) {
        QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    }
    return s_instance;
}

std::size_t ApplicationController::autoWorkerThreadCount() noexcept {
    const unsigned int hw = std::thread::hardware_concurrency();
    const unsigned int desired = (hw > 2U) ? (hw - 2U) : 1U;
    return static_cast<std::size_t>(std::clamp(desired, 1U, 12U));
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

    constexpr std::size_t kMiB = std::size_t{1024} * std::size_t{1024};
    const qlogg::core::TabId tabId = m_nextTabId++;
    m_chunkCache.setPerTabQuotaBytes(
        tabId, static_cast<std::size_t>(std::max(1, m_config.engine.perTabCacheMiB)) * kMiB);

    auto* tab = new LogTabController(tabId, m_chunkCache, m_workerThreads, this);
    tab->setWrapLines(m_config.view.wrapLines);
    tab->setShowGutter(m_config.view.showLineNumbers);
    tab->setSplitRatio(m_config.view.splitRatio);

    m_tabs.append(tab);
    emit tabsChanged();
    setActiveTabIndex(static_cast<int>(m_tabs.size()) - 1);
    tab->openFile(path);
}

void ApplicationController::openStdinTab(int stdinFd) {
    constexpr std::size_t kMiB = std::size_t{1024} * std::size_t{1024};
    const qlogg::core::TabId tabId = m_nextTabId++;
    m_chunkCache.setPerTabQuotaBytes(
        tabId, static_cast<std::size_t>(std::max(1, m_config.engine.perTabCacheMiB)) * kMiB);

    auto* tab = new LogTabController(tabId, m_chunkCache, m_workerThreads, this);
    tab->setWrapLines(m_config.view.wrapLines);
    tab->setShowGutter(m_config.view.showLineNumbers);
    tab->setSplitRatio(m_config.view.splitRatio);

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

    if (tab) {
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
