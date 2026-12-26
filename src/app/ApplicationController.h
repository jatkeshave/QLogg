// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "AppConfig.h"
#include "ConfigStore.h"
#include "HighlightersController.h"
#include "LogTabController.h"
#include "PredefinedFiltersController.h"
#include "PreferencesController.h"
#include "QtTextDecoder.h"
#include "ScratchpadPipelineController.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/HighlighterEngine.h"
#include "qlogg/core/StagingDir.h"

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
    // Phase 3 Screen 1 highlighter selector (-1 = no highlighter).
    Q_PROPERTY(
        QStringList highlighterSetNames READ highlighterSetNames NOTIFY highlighterSnapshotChanged)
    Q_PROPERTY(int activeHighlighterIndex READ activeHighlighterIndex WRITE
                   setActiveHighlighterIndex NOTIFY highlighterSnapshotChanged)
    Q_PROPERTY(
        QString activeHighlighterName READ activeHighlighterName NOTIFY highlighterSnapshotChanged)

public:
    // No default argument: Qt 6.8 QML_SINGLETON ignores create() if default-constructible.
    explicit ApplicationController(QObject* parent);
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
    // Opens an already-staged file (Scratchpad "Open as tab") in a new read-only tab.
    void openStagedHandle(qlogg::core::StagedHandle handle, const QString& displayName);
    // Opens (or focuses, by canonical path) a log or archive path. Returns false on empty path.
    bool openPath(const QString& path);
    [[nodiscard]] bool isStagedDirOpen(const QString& dirPath) const;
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

    QStringList highlighterSetNames() const;
    int activeHighlighterIndex() const;
    Q_INVOKABLE void setActiveHighlighterIndex(int index);
    QString activeHighlighterName() const;
    std::shared_ptr<const qlogg::core::HighlighterEngine> highlighterEngine() const noexcept {
        return m_highlighter;
    }
    HighlightersController* highlightersController() noexcept {
        return m_highlighters.get();
    }
    ScratchpadPipelineController* scratchpadController() noexcept {
        return m_scratchpad.get();
    }
    PredefinedFiltersController* predefinedFiltersController() noexcept {
        return m_predefinedFilters.get();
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
    void initializePhase3Controllers();
    void resyncConfigFromStore();
    void rebuildHighlighterSnapshot();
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
    std::unique_ptr<HighlightersController> m_highlighters;
    std::unique_ptr<ScratchpadPipelineController> m_scratchpad;
    std::unique_ptr<PredefinedFiltersController> m_predefinedFilters;
    std::shared_ptr<const qlogg::core::HighlighterEngine> m_highlighter;
    QString m_activeHighlighterId;
    bool m_highlighterDisabled = false;
    std::size_t m_workerThreads = 1;
    qlogg::core::TabId m_nextTabId = 1;

    QList<LogTabController*> m_tabs;
    int m_activeTabIndex = -1;
    int m_activeScreen = 0;
};

} // namespace qlogg::app
