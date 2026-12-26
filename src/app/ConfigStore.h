// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "AppConfig.h"

#include <QList>
#include <QString>

namespace qlogg::app {

struct SessionTabState {
    QString path;
    qint64 topLine = 0;
    int leftColumn = 0;
    QString encoding = QStringLiteral("UTF-8");
    bool followTail = false;
    QList<qint64> bookmarks;
};

struct SessionState {
    int windowWidth = 1280;
    int windowHeight = 840;
    bool maximized = false;
    int activeTabIndex = -1;
    QList<SessionTabState> openTabs;
};

struct ConfigLoadStatus {
    bool existed = false;
    bool migrated = false;
    int migratedFromVersion = 0;
    QString backupPath;
    bool corruptQuarantined = false;
    QString quarantinedPath;
    bool readOnly = false;
    int loadedSchemaVersion = AppConfig::kCurrentSchemaVersion;
    QString warningMessage;
};

// Atomic, schema-versioned persistence for config.json (AppConfigLocation) and session.json
// (StateLocation). Creates parent directories via QDir().mkpath() before atomic QSaveFile writes,
// writes config.v<old>.bak.json before migrations, quarantines corrupt JSON to
// config.corrupt.<epoch>.json, opens unknown future schemaVersion > 1 read-only, and rejects
// Flatpak Document Portal paths (/run/user/*/doc/* and /run/flatpak/doc/*) from favorites and
// persisted session tabs.
class ConfigStore {
public:
    ConfigStore();
    ConfigStore(QString configDir, QString stateDir);

    [[nodiscard]] static QString defaultConfigDir();
    [[nodiscard]] static QString defaultStateDir();

    [[nodiscard]] QString configDir() const {
        return m_configDir;
    }
    [[nodiscard]] QString stateDir() const {
        return m_stateDir;
    }
    [[nodiscard]] QString configFilePath() const;
    [[nodiscard]] QString sessionFilePath() const;

    AppConfig loadConfig(ConfigLoadStatus* statusOut = nullptr);
    bool saveConfig(const AppConfig& config, QString* errorOut = nullptr);

    SessionState loadSession() const;
    bool saveSession(const SessionState& session, QString* errorOut = nullptr) const;

    [[nodiscard]] const AppConfig& currentConfig() const noexcept {
        return m_config;
    }
    [[nodiscard]] const ConfigLoadStatus& lastLoadStatus() const noexcept {
        return m_lastLoadStatus;
    }
    [[nodiscard]] bool isReadOnly() const noexcept {
        return m_readOnly;
    }

    // Validates and appends a favorite entry, rejecting Flatpak Document Portal paths.
    bool addFavorite(const FavoriteEntryConfig& entry, QString* errorOut = nullptr);
    static bool validateFavoritePath(const QString& path, QString* errorOut = nullptr);
    static bool isPortalPath(const QString& path);

    static int clampPerTabCacheMiB(int mib) noexcept;
    static int clampGlobalCacheMiB(int mib) noexcept;
    static int clampWorkerThreads(int count) noexcept;
    static int clampMonoFontSizePx(int px) noexcept;
    static double clampSplitRatio(double ratio) noexcept;
    static int clampPollIntervalMs(int ms) noexcept;
    static int clampCacheQuotaGiB(int gib) noexcept;
    static QString normalizeTheme(const QString& theme);
    static QString normalizeEncodingName(const QString& encodingName);

private:
    QString m_configDir;
    QString m_stateDir;
    AppConfig m_config;
    ConfigLoadStatus m_lastLoadStatus;
    bool m_readOnly = false;
};

} // namespace qlogg::app
