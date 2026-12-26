// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "AppConfig.h"
#include "LogTabController.h"

#include "qlogg/core/ChunkCacheCoordinator.h"

#include <QJSEngine>
#include <QList>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

namespace qlogg::app {

class ApplicationController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QVariantList tabs READ tabs NOTIFY tabsChanged)
    Q_PROPERTY(int tabCount READ tabCount NOTIFY tabsChanged)
    Q_PROPERTY(
        int activeTabIndex READ activeTabIndex WRITE setActiveTabIndex NOTIFY activeTabIndexChanged)
    Q_PROPERTY(qlogg::app::LogTabController* activeTab READ activeTab NOTIFY activeTabChanged)
    Q_PROPERTY(int activeScreen READ activeScreen WRITE setActiveScreen NOTIFY activeScreenChanged)

public:
    explicit ApplicationController(QObject* parent = nullptr);
    ~ApplicationController() override;

    ApplicationController(const ApplicationController&) = delete;
    ApplicationController& operator=(const ApplicationController&) = delete;
    ApplicationController(ApplicationController&&) = delete;
    ApplicationController& operator=(ApplicationController&&) = delete;

    static void setInstance(ApplicationController* instance);
    static ApplicationController* instance() noexcept {
        return s_instance;
    }
    static ApplicationController* create(QQmlEngine* qmlEngine, QJSEngine* jsEngine);

    static std::size_t autoWorkerThreadCount() noexcept;

    QVariantList tabs() const;
    int tabCount() const noexcept {
        return static_cast<int>(m_tabs.size());
    }

    int activeTabIndex() const noexcept {
        return m_activeTabIndex;
    }
    void setActiveTabIndex(int index);

    LogTabController* activeTab() const noexcept;

    int activeScreen() const noexcept {
        return m_activeScreen;
    }
    Q_INVOKABLE void setActiveScreen(int screenIndex);

    Q_INVOKABLE void openFiles(const QList<QUrl>& urls);
    Q_INVOKABLE void closeTab(int index);
    Q_INVOKABLE void nextTab();
    Q_INVOKABLE void sendSelectionToScratchpad(const QString& text);

    void openStdinTab(int stdinFd = 0);
    void handleIpcOpenFiles(const QStringList& paths, const QString& activationToken);

    qlogg::core::ChunkCacheCoordinator& chunkCache() noexcept {
        return m_chunkCache;
    }
    const AppConfig& config() const noexcept {
        return m_config;
    }

signals:
    void tabsChanged();
    void activeTabIndexChanged();
    void activeTabChanged();
    void activeScreenChanged();
    void highlighterSnapshotChanged();
    void scratchpadRequested(const QString& text);
    void raiseWindowRequested(const QString& activationToken);

private:
    void openLocalPath(const QString& path);
    static QString canonicalizePath(const QString& path);

    static ApplicationController* s_instance;

    qlogg::core::ChunkCacheCoordinator m_chunkCache;
    AppConfig m_config;
    std::size_t m_workerThreads = 1;
    qlogg::core::TabId m_nextTabId = 1;

    QList<LogTabController*> m_tabs;
    int m_activeTabIndex = -1;
    int m_activeScreen = 0;
};

} // namespace qlogg::app
