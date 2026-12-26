// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "ConfigStore.h"

#include "LoggingCategories.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <utility>

namespace qlogg::app {

namespace {

[[nodiscard]] int snapToNearestOption(int value, std::initializer_list<int> options) noexcept {
    int best = *options.begin();
    int bestDiff = std::abs(value - best);
    for (int opt : options) {
        const int diff = std::abs(value - opt);
        if (diff < bestDiff) {
            best = opt;
            bestDiff = diff;
        }
    }
    return best;
}

[[nodiscard]] bool writeBytesAtomically(const QString& filePath, const QByteArray& bytes,
                                        QString* errorOut) {
    const QString parentDir = QFileInfo(filePath).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        const QString msg =
            QStringLiteral("Failed to create parent directory '%1'.").arg(parentDir);
        qCWarning(lcIo) << msg;
        if (errorOut != nullptr) {
            *errorOut = msg;
        }
        return false;
    }

    QSaveFile saveFile(filePath);
    if (!saveFile.open(QIODevice::WriteOnly)) {
        const QString msg = QStringLiteral("Failed to open '%1' for atomic write: %2")
                                .arg(filePath, saveFile.errorString());
        qCWarning(lcIo) << msg;
        if (errorOut != nullptr) {
            *errorOut = msg;
        }
        return false;
    }

    const qint64 written = saveFile.write(bytes);
    if (written != static_cast<qint64>(bytes.size())) {
        saveFile.cancelWriting();
        const QString msg =
            QStringLiteral("Short write to '%1': %2").arg(filePath, saveFile.errorString());
        qCWarning(lcIo) << msg;
        if (errorOut != nullptr) {
            *errorOut = msg;
        }
        return false;
    }

    if (!saveFile.commit()) {
        const QString msg = QStringLiteral("Failed to commit atomic write to '%1': %2")
                                .arg(filePath, saveFile.errorString());
        qCWarning(lcIo) << msg;
        if (errorOut != nullptr) {
            *errorOut = msg;
        }
        return false;
    }

    return true;
}

[[nodiscard]] QJsonObject serializeConfig(const AppConfig& config) {
    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), config.schemaVersion);

    QJsonObject engine;
    engine.insert(QStringLiteral("perTabCacheMiB"),
                  ConfigStore::clampPerTabCacheMiB(config.engine.perTabCacheMiB));
    engine.insert(QStringLiteral("globalCacheMiB"),
                  ConfigStore::clampGlobalCacheMiB(config.engine.globalCacheMiB));
    engine.insert(QStringLiteral("enableVectorscan"), config.engine.enableVectorscan);
    engine.insert(QStringLiteral("workerThreads"),
                  ConfigStore::clampWorkerThreads(config.engine.workerThreads));
    root.insert(QStringLiteral("engine"), engine);

    QJsonObject view;
    view.insert(QStringLiteral("theme"), ConfigStore::normalizeTheme(config.view.theme));
    view.insert(QStringLiteral("monoFontSizePx"),
                ConfigStore::clampMonoFontSizePx(config.view.monoFontSizePx));
    view.insert(QStringLiteral("wrapLines"), config.view.wrapLines);
    view.insert(QStringLiteral("showLineNumbers"), config.view.showLineNumbers);
    view.insert(QStringLiteral("showOverviewBar"), config.view.showOverviewBar);
    view.insert(QStringLiteral("splitRatio"), ConfigStore::clampSplitRatio(config.view.splitRatio));
    root.insert(QStringLiteral("view"), view);

    QJsonObject encoding;
    encoding.insert(QStringLiteral("defaultFallback"),
                    ConfigStore::normalizeEncodingName(config.encoding.defaultFallback));
    encoding.insert(QStringLiteral("pollIntervalMs"),
                    ConfigStore::clampPollIntervalMs(config.encoding.pollIntervalMs));
    root.insert(QStringLiteral("encoding"), encoding);

    QJsonObject archives;
    archives.insert(QStringLiteral("cacheQuotaGiB"),
                    ConfigStore::clampCacheQuotaGiB(config.archives.cacheQuotaGiB));
    root.insert(QStringLiteral("archives"), archives);

    QJsonObject shortcuts;
    for (auto it = config.shortcuts.cbegin(); it != config.shortcuts.cend(); ++it) {
        shortcuts.insert(it.key(), it.value());
    }
    root.insert(QStringLiteral("shortcuts"), shortcuts);

    QJsonArray highlighterSets;
    for (const HighlighterRuleSetConfig& set : config.highlighterSets) {
        QJsonObject setObj;
        setObj.insert(QStringLiteral("id"), set.id);
        setObj.insert(QStringLiteral("name"), set.name);
        QJsonArray rulesArr;
        for (const HighlighterRuleConfig& rule : set.rules) {
            QJsonObject ruleObj;
            ruleObj.insert(QStringLiteral("id"), rule.id);
            ruleObj.insert(QStringLiteral("enabled"), rule.enabled);
            ruleObj.insert(QStringLiteral("pattern"), rule.pattern);
            ruleObj.insert(QStringLiteral("isRegex"), rule.isRegex);
            ruleObj.insert(QStringLiteral("caseSensitive"), rule.caseSensitive);
            ruleObj.insert(QStringLiteral("scope"), rule.scope == HighlighterRuleScope::WholeLine
                                                        ? QStringLiteral("wholeLine")
                                                        : QStringLiteral("matchSpan"));
            ruleObj.insert(QStringLiteral("fgColorHex"), rule.fgColorHex);
            ruleObj.insert(QStringLiteral("bgColorHex"), rule.bgColorHex);
            rulesArr.append(ruleObj);
        }
        setObj.insert(QStringLiteral("rules"), rulesArr);
        highlighterSets.append(setObj);
    }
    root.insert(QStringLiteral("highlighterSets"), highlighterSets);
    root.insert(QStringLiteral("activeHighlighterId"), config.activeHighlighterId);
    root.insert(QStringLiteral("highlighterDisabled"), config.highlighterDisabled);

    QJsonArray predefinedFilters;
    for (const PredefinedFilterConfig& filter : config.predefinedFilters) {
        QJsonObject filterObj;
        filterObj.insert(QStringLiteral("id"), filter.id);
        filterObj.insert(QStringLiteral("name"), filter.name);
        filterObj.insert(QStringLiteral("pattern"), filter.pattern);
        filterObj.insert(QStringLiteral("isRegex"), filter.isRegex);
        filterObj.insert(QStringLiteral("caseSensitive"), filter.caseSensitive);
        predefinedFilters.append(filterObj);
    }
    root.insert(QStringLiteral("predefinedFilters"), predefinedFilters);

    QJsonArray favorites;
    for (const FavoriteEntryConfig& fav : config.favorites) {
        if (fav.path.trimmed().isEmpty() || ConfigStore::isPortalPath(fav.path)) {
            continue;
        }
        QJsonObject favObj;
        favObj.insert(QStringLiteral("path"), fav.path);
        favObj.insert(QStringLiteral("isArchive"), fav.isArchive);
        favorites.append(favObj);
    }
    root.insert(QStringLiteral("favorites"), favorites);

    return root;
}

[[nodiscard]] AppConfig parseConfigObject(const QJsonObject& root, int schemaVersion) {
    AppConfig cfg = AppConfig::defaults();
    cfg.schemaVersion = schemaVersion;

    if (const QJsonValue engineVal = root.value(QStringLiteral("engine")); engineVal.isObject()) {
        const QJsonObject engine = engineVal.toObject();
        if (engine.contains(QStringLiteral("perTabCacheMiB"))) {
            cfg.engine.perTabCacheMiB = ConfigStore::clampPerTabCacheMiB(
                engine.value(QStringLiteral("perTabCacheMiB")).toInt(cfg.engine.perTabCacheMiB));
        }
        if (engine.contains(QStringLiteral("globalCacheMiB"))) {
            cfg.engine.globalCacheMiB = ConfigStore::clampGlobalCacheMiB(
                engine.value(QStringLiteral("globalCacheMiB")).toInt(cfg.engine.globalCacheMiB));
        }
        if (engine.contains(QStringLiteral("enableVectorscan"))) {
            cfg.engine.enableVectorscan = engine.value(QStringLiteral("enableVectorscan"))
                                              .toBool(cfg.engine.enableVectorscan);
        }
        if (engine.contains(QStringLiteral("workerThreads"))) {
            cfg.engine.workerThreads = ConfigStore::clampWorkerThreads(
                engine.value(QStringLiteral("workerThreads")).toInt(cfg.engine.workerThreads));
        }
    }

    if (const QJsonValue viewVal = root.value(QStringLiteral("view")); viewVal.isObject()) {
        const QJsonObject view = viewVal.toObject();
        if (view.contains(QStringLiteral("theme"))) {
            cfg.view.theme =
                ConfigStore::normalizeTheme(view.value(QStringLiteral("theme")).toString());
        }
        if (view.contains(QStringLiteral("monoFontSizePx"))) {
            cfg.view.monoFontSizePx = ConfigStore::clampMonoFontSizePx(
                view.value(QStringLiteral("monoFontSizePx")).toInt(cfg.view.monoFontSizePx));
        }
        if (view.contains(QStringLiteral("wrapLines"))) {
            cfg.view.wrapLines = view.value(QStringLiteral("wrapLines")).toBool(cfg.view.wrapLines);
        }
        if (view.contains(QStringLiteral("showLineNumbers"))) {
            cfg.view.showLineNumbers =
                view.value(QStringLiteral("showLineNumbers")).toBool(cfg.view.showLineNumbers);
        }
        if (view.contains(QStringLiteral("showOverviewBar"))) {
            cfg.view.showOverviewBar =
                view.value(QStringLiteral("showOverviewBar")).toBool(cfg.view.showOverviewBar);
        }
        if (view.contains(QStringLiteral("splitRatio"))) {
            cfg.view.splitRatio = ConfigStore::clampSplitRatio(
                view.value(QStringLiteral("splitRatio")).toDouble(cfg.view.splitRatio));
        }
    }

    if (const QJsonValue encVal = root.value(QStringLiteral("encoding")); encVal.isObject()) {
        const QJsonObject enc = encVal.toObject();
        if (enc.contains(QStringLiteral("defaultFallback"))) {
            cfg.encoding.defaultFallback = ConfigStore::normalizeEncodingName(
                enc.value(QStringLiteral("defaultFallback")).toString());
        }
        if (enc.contains(QStringLiteral("pollIntervalMs"))) {
            cfg.encoding.pollIntervalMs = ConfigStore::clampPollIntervalMs(
                enc.value(QStringLiteral("pollIntervalMs")).toInt(cfg.encoding.pollIntervalMs));
        }
    }

    if (const QJsonValue archVal = root.value(QStringLiteral("archives")); archVal.isObject()) {
        const QJsonObject arch = archVal.toObject();
        if (arch.contains(QStringLiteral("cacheQuotaGiB"))) {
            cfg.archives.cacheQuotaGiB = ConfigStore::clampCacheQuotaGiB(
                arch.value(QStringLiteral("cacheQuotaGiB")).toInt(cfg.archives.cacheQuotaGiB));
        }
    }

    if (const QJsonValue scVal = root.value(QStringLiteral("shortcuts")); scVal.isObject()) {
        const QJsonObject sc = scVal.toObject();
        for (auto it = sc.constBegin(); it != sc.constEnd(); ++it) {
            if (it.value().isString()) {
                cfg.shortcuts.insert(it.key(), it.value().toString());
            }
        }
    }

    if (const QJsonValue hsVal = root.value(QStringLiteral("highlighterSets")); hsVal.isArray()) {
        QList<HighlighterRuleSetConfig> sets;
        const QJsonArray hsArr = hsVal.toArray();
        for (const QJsonValue& setVal : hsArr) {
            if (!setVal.isObject()) {
                continue;
            }
            const QJsonObject setObj = setVal.toObject();
            HighlighterRuleSetConfig set;
            set.id = setObj.value(QStringLiteral("id")).toString();
            set.name = setObj.value(QStringLiteral("name")).toString();
            const QJsonArray rulesArr = setObj.value(QStringLiteral("rules")).toArray();
            for (const QJsonValue& ruleVal : rulesArr) {
                if (!ruleVal.isObject()) {
                    continue;
                }
                const QJsonObject ruleObj = ruleVal.toObject();
                HighlighterRuleConfig rule;
                rule.id = ruleObj.value(QStringLiteral("id")).toString();
                rule.enabled = ruleObj.value(QStringLiteral("enabled")).toBool(true);
                rule.pattern = ruleObj.value(QStringLiteral("pattern")).toString();
                rule.isRegex = ruleObj.value(QStringLiteral("isRegex")).toBool(false);
                rule.caseSensitive = ruleObj.value(QStringLiteral("caseSensitive")).toBool(true);
                const QString scopeStr = ruleObj.value(QStringLiteral("scope")).toString();
                rule.scope = (scopeStr == QLatin1String("wholeLine"))
                                 ? HighlighterRuleScope::WholeLine
                                 : HighlighterRuleScope::MatchSpan;
                rule.fgColorHex = ruleObj.value(QStringLiteral("fgColorHex")).toString();
                rule.bgColorHex = ruleObj.value(QStringLiteral("bgColorHex")).toString();
                set.rules.append(std::move(rule));
            }
            sets.append(std::move(set));
        }
        cfg.highlighterSets = std::move(sets);
    }

    if (root.contains(QStringLiteral("activeHighlighterId"))) {
        cfg.activeHighlighterId = root.value(QStringLiteral("activeHighlighterId")).toString();
    }
    if (root.contains(QStringLiteral("highlighterDisabled"))) {
        cfg.highlighterDisabled = root.value(QStringLiteral("highlighterDisabled")).toBool(false);
    }

    if (const QJsonValue pfVal = root.value(QStringLiteral("predefinedFilters")); pfVal.isArray()) {
        QList<PredefinedFilterConfig> filters;
        const QJsonArray pfArr = pfVal.toArray();
        for (const QJsonValue& filterVal : pfArr) {
            if (!filterVal.isObject()) {
                continue;
            }
            const QJsonObject filterObj = filterVal.toObject();
            PredefinedFilterConfig filter;
            filter.id = filterObj.value(QStringLiteral("id")).toString();
            filter.name = filterObj.value(QStringLiteral("name")).toString();
            filter.pattern = filterObj.value(QStringLiteral("pattern")).toString();
            filter.isRegex = filterObj.value(QStringLiteral("isRegex")).toBool(false);
            filter.caseSensitive = filterObj.value(QStringLiteral("caseSensitive")).toBool(false);
            filters.append(std::move(filter));
        }
        cfg.predefinedFilters = std::move(filters);
    }

    if (const QJsonValue favVal = root.value(QStringLiteral("favorites")); favVal.isArray()) {
        QList<FavoriteEntryConfig> favorites;
        const QJsonArray favArr = favVal.toArray();
        for (const QJsonValue& itemVal : favArr) {
            if (!itemVal.isObject()) {
                continue;
            }
            const QJsonObject favObj = itemVal.toObject();
            const QString path = favObj.value(QStringLiteral("path")).toString().trimmed();
            if (path.isEmpty() || ConfigStore::isPortalPath(path)) {
                continue;
            }
            FavoriteEntryConfig fav;
            fav.path = path;
            fav.isArchive = favObj.value(QStringLiteral("isArchive")).toBool(false);
            favorites.append(std::move(fav));
        }
        cfg.favorites = std::move(favorites);
    }

    return cfg;
}

[[nodiscard]] QString quarantineCorruptFile(const QString& configPath, const QString& configDir) {
    const qint64 epoch = QDateTime::currentSecsSinceEpoch();
    QString target = QDir(configDir).filePath(QStringLiteral("config.corrupt.%1.json").arg(epoch));
    int suffix = 1;
    while (QFileInfo::exists(target)) {
        target = QDir(configDir).filePath(
            QStringLiteral("config.corrupt.%1.%2.json").arg(epoch).arg(suffix));
        ++suffix;
    }

    if (!QFile::rename(configPath, target)) {
        qCWarning(lcIo) << "Failed to rename corrupt config" << configPath << "to" << target;
        return {};
    }
    return target;
}

} // namespace

ConfigStore::ConfigStore() : ConfigStore(defaultConfigDir(), defaultStateDir()) {}

ConfigStore::ConfigStore(QString configDir, QString stateDir)
    : m_configDir(std::move(configDir)), m_stateDir(std::move(stateDir)),
      m_config(AppConfig::defaults()) {}

QString ConfigStore::defaultConfigDir() {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty()) {
        dir = QDir::home().filePath(QStringLiteral(".config/qlogg"));
    }
    return dir;
}

QString ConfigStore::defaultStateDir() {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::StateLocation);
    if (dir.isEmpty()) {
        dir = QDir::home().filePath(QStringLiteral(".local/state/qlogg"));
    }
    return dir;
}

QString ConfigStore::configFilePath() const {
    return QDir(m_configDir).filePath(QStringLiteral("config.json"));
}

QString ConfigStore::sessionFilePath() const {
    return QDir(m_stateDir).filePath(QStringLiteral("session.json"));
}

AppConfig ConfigStore::loadConfig(ConfigLoadStatus* statusOut) {
    ConfigLoadStatus status;
    m_readOnly = false;

    const QString path = configFilePath();
    QFile file(path);
    if (!file.exists()) {
        m_config = AppConfig::defaults();
        m_lastLoadStatus = status;
        if (statusOut != nullptr) {
            *statusOut = status;
        }
        return m_config;
    }

    status.existed = true;
    if (!file.open(QIODevice::ReadOnly)) {
        status.warningMessage = QStringLiteral("Failed to read '%1': %2; using default settings.")
                                    .arg(path, file.errorString());
        qCWarning(lcIo) << status.warningMessage;
        m_config = AppConfig::defaults();
        m_lastLoadStatus = status;
        if (statusOut != nullptr) {
            *statusOut = status;
        }
        return m_config;
    }

    const QByteArray rawBytes = file.readAll();
    file.close();

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(rawBytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        const QString quarantined = quarantineCorruptFile(path, m_configDir);
        status.corruptQuarantined = !quarantined.isEmpty();
        status.quarantinedPath = quarantined;
        status.warningMessage =
            QStringLiteral("Corrupt configuration JSON was moved to '%1'; defaults were loaded.")
                .arg(quarantined.isEmpty() ? path : QFileInfo(quarantined).fileName());
        qCWarning(lcIo) << status.warningMessage << "Parse error:" << parseError.errorString();
        m_config = AppConfig::defaults();
        m_lastLoadStatus = status;
        if (statusOut != nullptr) {
            *statusOut = status;
        }
        return m_config;
    }

    const QJsonObject root = doc.object();
    int schemaVersion = 0;
    if (root.contains(QStringLiteral("schemaVersion"))) {
        const QJsonValue sv = root.value(QStringLiteral("schemaVersion"));
        if (!sv.isDouble()) {
            const QString quarantined = quarantineCorruptFile(path, m_configDir);
            status.corruptQuarantined = !quarantined.isEmpty();
            status.quarantinedPath = quarantined;
            status.warningMessage =
                QStringLiteral(
                    "Invalid schemaVersion in configuration; moved to '%1' and loaded defaults.")
                    .arg(quarantined.isEmpty() ? path : QFileInfo(quarantined).fileName());
            qCWarning(lcIo) << status.warningMessage;
            m_config = AppConfig::defaults();
            m_lastLoadStatus = status;
            if (statusOut != nullptr) {
                *statusOut = status;
            }
            return m_config;
        }
        schemaVersion = sv.toInt(-1);
    }

    if (schemaVersion < 0) {
        const QString quarantined = quarantineCorruptFile(path, m_configDir);
        status.corruptQuarantined = !quarantined.isEmpty();
        status.quarantinedPath = quarantined;
        status.warningMessage =
            QStringLiteral(
                "Invalid negative schemaVersion in configuration; moved to '%1' and loaded "
                "defaults.")
                .arg(quarantined.isEmpty() ? path : QFileInfo(quarantined).fileName());
        qCWarning(lcIo) << status.warningMessage;
        m_config = AppConfig::defaults();
        m_lastLoadStatus = status;
        if (statusOut != nullptr) {
            *statusOut = status;
        }
        return m_config;
    }

    status.loadedSchemaVersion = schemaVersion;

    if (schemaVersion > AppConfig::kCurrentSchemaVersion) {
        m_readOnly = true;
        status.readOnly = true;
        status.warningMessage =
            QStringLiteral("Configuration file uses newer schemaVersion %1 (this version supports "
                           "up to %2); opened read-only.")
                .arg(schemaVersion)
                .arg(AppConfig::kCurrentSchemaVersion);
        qCWarning(lcIo) << status.warningMessage;
        m_config = parseConfigObject(root, schemaVersion);
        m_lastLoadStatus = status;
        if (statusOut != nullptr) {
            *statusOut = status;
        }
        return m_config;
    }

    if (schemaVersion < AppConfig::kCurrentSchemaVersion) {
        // Create pre-migration backup config.v<old>.bak.json before upgrading schemaVersion.
        const QString backupPath =
            QDir(m_configDir).filePath(QStringLiteral("config.v%1.bak.json").arg(schemaVersion));
        QString backupErr;
        if (!writeBytesAtomically(backupPath, rawBytes, &backupErr)) {
            status.warningMessage =
                QStringLiteral("Failed to create pre-migration config backup '%1': %2")
                    .arg(backupPath, backupErr);
            qCWarning(lcIo) << status.warningMessage;
        } else {
            status.backupPath = backupPath;
        }

        AppConfig migrated = parseConfigObject(root, AppConfig::kCurrentSchemaVersion);
        migrated.schemaVersion = AppConfig::kCurrentSchemaVersion;
        m_config = migrated;
        status.migrated = true;
        status.migratedFromVersion = schemaVersion;
        status.loadedSchemaVersion = AppConfig::kCurrentSchemaVersion;

        QString saveErr;
        if (!saveConfig(m_config, &saveErr)) {
            status.warningMessage =
                QStringLiteral("Migrated config v%1 -> v%2 in memory, but saving failed: %3")
                    .arg(schemaVersion)
                    .arg(AppConfig::kCurrentSchemaVersion)
                    .arg(saveErr);
        }

        m_lastLoadStatus = status;
        if (statusOut != nullptr) {
            *statusOut = status;
        }
        return m_config;
    }

    m_config = parseConfigObject(root, AppConfig::kCurrentSchemaVersion);
    m_lastLoadStatus = status;
    if (statusOut != nullptr) {
        *statusOut = status;
    }
    return m_config;
}

bool ConfigStore::saveConfig(const AppConfig& config, QString* errorOut) {
    if (m_readOnly) {
        const QString msg = QStringLiteral(
            "Configuration is opened read-only because its schemaVersion is newer than supported.");
        qCWarning(lcIo) << msg;
        if (errorOut != nullptr) {
            *errorOut = msg;
        }
        return false;
    }

    AppConfig sanitized = config;
    sanitized.schemaVersion = AppConfig::kCurrentSchemaVersion;
    sanitized.engine.perTabCacheMiB = clampPerTabCacheMiB(sanitized.engine.perTabCacheMiB);
    sanitized.engine.globalCacheMiB = clampGlobalCacheMiB(sanitized.engine.globalCacheMiB);
    sanitized.engine.workerThreads = clampWorkerThreads(sanitized.engine.workerThreads);
    sanitized.view.theme = normalizeTheme(sanitized.view.theme);
    sanitized.view.monoFontSizePx = clampMonoFontSizePx(sanitized.view.monoFontSizePx);
    sanitized.view.splitRatio = clampSplitRatio(sanitized.view.splitRatio);
    sanitized.encoding.defaultFallback = normalizeEncodingName(sanitized.encoding.defaultFallback);
    sanitized.encoding.pollIntervalMs = clampPollIntervalMs(sanitized.encoding.pollIntervalMs);
    sanitized.archives.cacheQuotaGiB = clampCacheQuotaGiB(sanitized.archives.cacheQuotaGiB);

    QList<FavoriteEntryConfig> filteredFavorites;
    filteredFavorites.reserve(sanitized.favorites.size());
    for (const FavoriteEntryConfig& fav : sanitized.favorites) {
        if (!fav.path.trimmed().isEmpty() && !isPortalPath(fav.path)) {
            filteredFavorites.append(fav);
        }
    }
    sanitized.favorites = std::move(filteredFavorites);

    const QJsonDocument doc(serializeConfig(sanitized));
    if (!writeBytesAtomically(configFilePath(), doc.toJson(QJsonDocument::Indented), errorOut)) {
        return false;
    }

    m_config = std::move(sanitized);
    return true;
}

SessionState ConfigStore::loadSession() const {
    SessionState state;
    const QString path = sessionFilePath();
    QFile file(path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return state;
    }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        qCWarning(lcIo) << "Ignoring corrupt session.json at" << path << ":"
                        << parseError.errorString();
        return state;
    }

    const QJsonObject root = doc.object();
    state.windowWidth =
        std::clamp(root.value(QStringLiteral("windowWidth")).toInt(1280), 640, 16384);
    state.windowHeight =
        std::clamp(root.value(QStringLiteral("windowHeight")).toInt(840), 480, 16384);
    state.maximized = root.value(QStringLiteral("maximized")).toBool(false);
    state.activeTabIndex = root.value(QStringLiteral("activeTabIndex")).toInt(-1);

    const QJsonArray tabsArr = root.value(QStringLiteral("openTabs")).toArray();
    for (const QJsonValue& tabVal : tabsArr) {
        if (!tabVal.isObject()) {
            continue;
        }
        const QJsonObject tabObj = tabVal.toObject();
        const QString tabPath = tabObj.value(QStringLiteral("path")).toString().trimmed();
        if (tabPath.isEmpty() || tabPath == QLatin1String("stdin") ||
            tabPath.startsWith(QLatin1String("<stdin")) || isPortalPath(tabPath)) {
            continue;
        }

        SessionTabState tab;
        tab.path = tabPath;
        tab.topLine = std::max<qint64>(0, tabObj.value(QStringLiteral("topLine")).toInteger(0));
        tab.leftColumn = std::max(0, tabObj.value(QStringLiteral("leftColumn")).toInt(0));
        tab.encoding = normalizeEncodingName(tabObj.value(QStringLiteral("encoding")).toString());
        tab.followTail = tabObj.value(QStringLiteral("followTail")).toBool(false);

        const QJsonArray marksArr = tabObj.value(QStringLiteral("bookmarks")).toArray();
        QList<qint64> marks;
        marks.reserve(marksArr.size());
        for (const QJsonValue& markVal : marksArr) {
            const qint64 line = markVal.toInteger(-1);
            if (line >= 0) {
                marks.append(line);
            }
        }
        std::sort(marks.begin(), marks.end());
        marks.erase(std::unique(marks.begin(), marks.end()), marks.end());
        tab.bookmarks = std::move(marks);

        state.openTabs.append(std::move(tab));
    }

    if (state.openTabs.isEmpty()) {
        state.activeTabIndex = -1;
    } else if (state.activeTabIndex < 0 || state.activeTabIndex >= state.openTabs.size()) {
        state.activeTabIndex = 0;
    }

    return state;
}

bool ConfigStore::saveSession(const SessionState& session, QString* errorOut) const {
    QJsonObject root;
    root.insert(QStringLiteral("windowWidth"), std::clamp(session.windowWidth, 640, 16384));
    root.insert(QStringLiteral("windowHeight"), std::clamp(session.windowHeight, 480, 16384));
    root.insert(QStringLiteral("maximized"), session.maximized);

    QJsonArray openTabs;
    int adjustedActive = -1;
    int keptIndex = 0;
    for (int i = 0; i < session.openTabs.size(); ++i) {
        const SessionTabState& tab = session.openTabs.at(i);
        const QString trimmedPath = tab.path.trimmed();
        if (trimmedPath.isEmpty() || trimmedPath == QLatin1String("stdin") ||
            trimmedPath.startsWith(QLatin1String("<stdin")) || isPortalPath(trimmedPath)) {
            continue;
        }

        if (i == session.activeTabIndex) {
            adjustedActive = keptIndex;
        }

        QJsonObject tabObj;
        tabObj.insert(QStringLiteral("path"), trimmedPath);
        tabObj.insert(QStringLiteral("topLine"), std::max<qint64>(0, tab.topLine));
        tabObj.insert(QStringLiteral("leftColumn"), std::max(0, tab.leftColumn));
        tabObj.insert(QStringLiteral("encoding"), normalizeEncodingName(tab.encoding));
        tabObj.insert(QStringLiteral("followTail"), tab.followTail);

        QJsonArray marksArr;
        QList<qint64> sortedMarks = tab.bookmarks;
        std::sort(sortedMarks.begin(), sortedMarks.end());
        sortedMarks.erase(std::unique(sortedMarks.begin(), sortedMarks.end()), sortedMarks.end());
        for (const qint64 line : sortedMarks) {
            if (line >= 0) {
                marksArr.append(line);
            }
        }
        tabObj.insert(QStringLiteral("bookmarks"), marksArr);
        openTabs.append(tabObj);
        ++keptIndex;
    }

    if (adjustedActive < 0 && !openTabs.isEmpty()) {
        adjustedActive = 0;
    }
    root.insert(QStringLiteral("activeTabIndex"), adjustedActive);
    root.insert(QStringLiteral("openTabs"), openTabs);

    const QJsonDocument doc(root);
    return writeBytesAtomically(sessionFilePath(), doc.toJson(QJsonDocument::Indented), errorOut);
}

bool ConfigStore::addFavorite(const FavoriteEntryConfig& entry, QString* errorOut) {
    if (!validateFavoritePath(entry.path, errorOut)) {
        return false;
    }
    for (const FavoriteEntryConfig& existing : m_config.favorites) {
        if (existing.path == entry.path) {
            return true;
        }
    }
    AppConfig updated = m_config;
    updated.favorites.append(entry);
    return saveConfig(updated, errorOut);
}

bool ConfigStore::validateFavoritePath(const QString& path, QString* errorOut) {
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty()) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("Favorite path must not be empty.");
        }
        return false;
    }
    if (isPortalPath(trimmed)) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral(
                "Flatpak Document Portal paths (/run/user/*/doc/* and /run/flatpak/doc/*) "
                "are temporary and cannot be pinned as favorites.");
        }
        return false;
    }
    return true;
}

bool ConfigStore::isPortalPath(const QString& path) {
    const QString cleaned = QDir::cleanPath(path.trimmed());
    if (cleaned.startsWith(QLatin1String("/run/flatpak/doc/"))) {
        return true;
    }
    if (cleaned.startsWith(QLatin1String("/run/user/"))) {
        constexpr qsizetype kRunUserPrefixLen = 10; // "/run/user/"
        const qsizetype slashPos = cleaned.indexOf(QLatin1Char('/'), kRunUserPrefixLen);
        if (slashPos > kRunUserPrefixLen) {
            return QStringView(cleaned).mid(slashPos).startsWith(QLatin1String("/doc/"));
        }
    }
    return false;
}

int ConfigStore::clampPerTabCacheMiB(int mib) noexcept {
    return snapToNearestOption(mib, {64, 128, 256});
}

int ConfigStore::clampGlobalCacheMiB(int mib) noexcept {
    return std::clamp(mib, 64, 4096);
}

int ConfigStore::clampWorkerThreads(int count) noexcept {
    return std::clamp(count, 0, 16);
}

int ConfigStore::clampMonoFontSizePx(int px) noexcept {
    return std::clamp(px, 9, 28);
}

double ConfigStore::clampSplitRatio(double ratio) noexcept {
    if (!std::isfinite(ratio)) {
        return 0.65;
    }
    return std::clamp(ratio, 0.15, 0.85);
}

int ConfigStore::clampPollIntervalMs(int ms) noexcept {
    return snapToNearestOption(ms, {100, 250, 1000});
}

int ConfigStore::clampCacheQuotaGiB(int gib) noexcept {
    return snapToNearestOption(gib, {8, 16, 32});
}

QString ConfigStore::normalizeTheme(const QString& theme) {
    const QString trimmed = theme.trimmed();
    if (trimmed.compare(QLatin1String("light"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("light");
    }
    if (trimmed.compare(QLatin1String("system"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("system");
    }
    return QStringLiteral("dark");
}

QString ConfigStore::normalizeEncodingName(const QString& encodingName) {
    const QString lower = encodingName.trimmed().toLower();
    if (lower == QLatin1String("utf-16le")) {
        return QStringLiteral("UTF-16LE");
    }
    if (lower == QLatin1String("utf-16be")) {
        return QStringLiteral("UTF-16BE");
    }
    if (lower == QLatin1String("utf-32le")) {
        return QStringLiteral("UTF-32LE");
    }
    if (lower == QLatin1String("utf-32be")) {
        return QStringLiteral("UTF-32BE");
    }
    if (lower == QLatin1String("iso-8859-1")) {
        return QStringLiteral("ISO-8859-1");
    }
    if (lower == QLatin1String("windows-1252")) {
        return QStringLiteral("windows-1252");
    }
    if (lower == QLatin1String("shift_jis")) {
        return QStringLiteral("Shift_JIS");
    }
    if (lower == QLatin1String("gb18030")) {
        return QStringLiteral("GB18030");
    }
    if (lower == QLatin1String("euc-kr")) {
        return QStringLiteral("EUC-KR");
    }
    return QStringLiteral("UTF-8");
}

} // namespace qlogg::app
