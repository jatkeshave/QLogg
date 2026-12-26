// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "AppConfig.h"

#include <QJSEngine>
#include <QList>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <functional>

namespace qlogg::app {

class ConfigStore;

// Screen 5 controller: predefined regex filter cards, favorites, staged archives, cache stats.
class PredefinedFiltersController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    // Filtered by searchQuery: [{ id, name, pattern, isRegex, caseSensitive }]
    Q_PROPERTY(QVariantList filters READ filters NOTIFY filtersChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY searchQueryChanged)
    // [{ path, displayName, isArchive, exists }]
    Q_PROPERTY(QVariantList favorites READ favorites NOTIFY favoritesChanged)
    // [{ dirPath, contentPath, originalName, sourcePath, sizeBytes, sizeText, locked,
    //    isComplete, truncated, isFavorite }]
    Q_PROPERTY(QVariantList stagedArchives READ stagedArchives NOTIFY stagedArchivesChanged)
    Q_PROPERTY(qint64 usedBytes READ usedBytes NOTIFY cacheStatsChanged)
    Q_PROPERTY(qint64 quotaBytes READ quotaBytes NOTIFY cacheStatsChanged)
    Q_PROPERTY(QString usedText READ usedText NOTIFY cacheStatsChanged)
    Q_PROPERTY(QString quotaText READ quotaText NOTIFY cacheStatsChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    // Opens a path (log or archive) in a tab; returns false on failure.
    using OpenPathFn = std::function<bool(const QString& path)>;
    // Applies (combineOr=false) or OR-combines (combineOr=true) a query on the active tab.
    using ApplyQueryFn = std::function<bool(const QString& pattern, bool isRegex,
                                            bool caseSensitive, bool combineOr)>;
    // Returns true if a staged directory is held open by this process.
    using IsDirOpenFn = std::function<bool(const QString& dirPath)>;

    // No default argument: Qt 6.8 QML_SINGLETON ignores create() if default-constructible.
    explicit PredefinedFiltersController(QObject* parent);
    explicit PredefinedFiltersController(ConfigStore& configStore, QObject* parent = nullptr);
    ~PredefinedFiltersController() override;

    PredefinedFiltersController(const PredefinedFiltersController&) = delete;
    PredefinedFiltersController& operator=(const PredefinedFiltersController&) = delete;
    PredefinedFiltersController(PredefinedFiltersController&&) = delete;
    PredefinedFiltersController& operator=(PredefinedFiltersController&&) = delete;

    static void setInstance(PredefinedFiltersController* instance);
    static PredefinedFiltersController* instance() noexcept {
        return s_instance;
    }
    static PredefinedFiltersController* create(QQmlEngine* qmlEngine, QJSEngine* jsEngine);

    void setOpenPathFn(OpenPathFn fn);
    void setApplyQueryFn(ApplyQueryFn fn);
    void setScreenSwitchFn(std::function<void(int)> fn);
    void setIsDirOpenFn(IsDirOpenFn fn);
    // Invoked after this controller writes config.json (lets ApplicationController resync).
    void setConfigPersistedFn(std::function<void()> fn);
    // Overrides $XDG_CACHE_HOME/qlogg/extracted (tests).
    void setStagingBaseDir(const QString& dir);
    QString stagingBaseDir() const;
    void reloadFromStore();

    QVariantList filters() const;
    QString searchQuery() const {
        return m_searchQuery;
    }
    void setSearchQuery(const QString& query);
    QVariantList favorites() const;
    QVariantList stagedArchives() const {
        return m_stagedArchives;
    }
    qint64 usedBytes() const noexcept {
        return m_usedBytes;
    }
    qint64 quotaBytes() const noexcept;
    QString usedText() const;
    QString quotaText() const;
    QString errorMessage() const {
        return m_errorMessage;
    }

    Q_INVOKABLE bool createFilter(const QString& name, const QString& pattern, bool isRegex,
                                  bool caseSensitive);
    Q_INVOKABLE bool deleteFilter(const QString& id);
    Q_INVOKABLE bool applyToActiveTab(const QString& id);
    Q_INVOKABLE bool combineOrWithActiveTab(const QString& id);
    Q_INVOKABLE bool toggleFavorite(const QString& path, bool isArchive);
    Q_INVOKABLE bool isFavorite(const QString& path) const;
    Q_INVOKABLE bool openOrExtract(const QString& path);
    Q_INVOKABLE void refreshStagedArchives();
    // Returns { removedBytes, skippedLockedDirs, skippedLockedBytes }.
    Q_INVOKABLE QVariantMap clearArchiveCache();
    Q_INVOKABLE void clearError();

    static bool isPortalPath(const QString& path);

signals:
    void filtersChanged();
    void searchQueryChanged();
    void favoritesChanged();
    void stagedArchivesChanged();
    void cacheStatsChanged();
    void errorMessageChanged();

private:
    void setErrorMessage(const QString& message);
    bool persist();
    const PredefinedFilterConfig* findFilter(const QString& id) const;
    bool applyFilter(const QString& id, bool combineOr);

    static PredefinedFiltersController* s_instance;

    ConfigStore* m_configStore = nullptr;
    AppConfig m_config;
    QString m_searchQuery;
    QString m_stagingBaseDir;
    QVariantList m_stagedArchives;
    qint64 m_usedBytes = 0;
    QString m_errorMessage;
    OpenPathFn m_openPathFn;
    ApplyQueryFn m_applyQueryFn;
    std::function<void(int)> m_screenSwitchFn;
    IsDirOpenFn m_isDirOpenFn;
    std::function<void()> m_configPersistedFn;
};

} // namespace qlogg::app
