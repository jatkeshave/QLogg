// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "AppConfig.h"
#include "ConfigStore.h"
#include "LogTabController.h"
#include "PreferencesController.h"
#include "QtTextDecoder.h"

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

#include <memory>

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
    ApplicationController(QString configDir, QString stateDir, QObject* parent = nullptr);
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
    Q_INVOKABLE void updateWindowGeometry(int width, int height, bool maximized);

    void openStdinTab(int stdinFd = 0);
    void handleIpcOpenFiles(const QStringList& paths, const QString& activationToken);
    void applyConfig(const AppConfig& config);
    void restoreSession();
    void saveSession();

    [[nodiscard]] bool hasAnyPortalTab() const noexcept;

    qlogg::core::ChunkCacheCoordinator& chunkCache() noexcept {
        return m_chunkCache;
    }
    const qlogg::core::ChunkCacheCoordinator& chunkCache() const noexcept {
        return m_chunkCache;
    }
    ConfigStore& configStore() noexcept {
        return m_configStore;
    }
    const ConfigStore& configStore() const noexcept {
        return m_configStore;
    }
    PreferencesController* preferencesController() noexcept {
        return m_preferences.get();
    }
    std::shared_ptr<const QtTextDecoder> textDecoder() const noexcept {
        return m_textDecoder;
    }
    const AppConfig& config() const noexcept {
        return m_config;
    }
    const SessionState& sessionState() const noexcept {
        return m_session;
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
    void initializeStoreAndPreferences();
    void configureTabFromConfig(LogTabController& tab);
    void openLocalPath(const QString& path);
    static QString canonicalizePath(const QString& path);

    static ApplicationController* s_instance;

    qlogg::core::ChunkCacheCoordinator m_chunkCache;
    ConfigStore m_configStore;
    AppConfig m_config;
    SessionState m_session;
    std::shared_ptr<QtTextDecoder> m_textDecoder;
    std::unique_ptr<PreferencesController> m_preferences;
    std::size_t m_workerThreads = 1;
    qlogg::core::TabId m_nextTabId = 1;

    QList<LogTabController*> m_tabs;
    int m_activeTabIndex = -1;
    int m_activeScreen = 0;
};

} // namespace qlogg::app
