// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "PredefinedFiltersController.h"

#include "ConfigStore.h"
#include "LoggingCategories.h"

#include "qlogg/core/HighlighterEngine.h"
#include "qlogg/core/StagingDir.h"
#include "qlogg/core/Types.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <iterator>
#include <sys/file.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

namespace qlogg::app {

namespace {

constexpr qint64 kGiB = qint64{1024} * qint64{1024} * qint64{1024};
constexpr qint64 kMaxMetaJsonBytes = 64 * 1024;
constexpr int kMaxFilterPatternBytes = 512;

QString formatBytes(qint64 bytes) {
    static const char* const kUnits[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double value = static_cast<double>(std::max<qint64>(0, bytes));
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < std::size(kUnits)) {
        value /= 1024.0;
        ++unit;
    }
    if (unit == 0) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    return QStringLiteral("%1 %2").arg(value, 0, 'f', 1).arg(QLatin1String(kUnits[unit]));
}

std::uint64_t directorySizeBytes(const std::filesystem::path& dir) {
    std::uint64_t total = 0;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(
             dir, std::filesystem::directory_options::skip_permission_denied, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code fileEc;
        if (it->is_regular_file(fileEc) && !fileEc) {
            const auto size = it->file_size(fileEc);
            if (!fileEc) {
                total += size;
            }
        }
    }
    return total;
}

// Tries to take the staging directory's flock. Returns a valid fd (lock held) when the directory
// is not in use, or an invalid fd when another open file description holds the lock.
qlogg::core::UniqueFd tryLockStagingDir(const std::filesystem::path& dir, bool& lockedOut) {
    lockedOut = false;
    const std::filesystem::path lockPath = dir / ".lock";
    std::error_code ec;
    if (!std::filesystem::exists(lockPath, ec)) {
        return qlogg::core::UniqueFd{};
    }
    qlogg::core::UniqueFd fd(::open(lockPath.c_str(), O_RDONLY | O_CLOEXEC));
    if (!fd.isValid()) {
        lockedOut = true; // Inaccessible: treat as in use and never delete.
        return fd;
    }
    if (::flock(fd.get(), LOCK_EX | LOCK_NB) != 0) {
        lockedOut = true;
        return qlogg::core::UniqueFd{};
    }
    return fd;
}

QString slugify(const QString& name) {
    QString slug = name.trimmed().toLower();
    static const QRegularExpression kNonAlnum(QStringLiteral("[^a-z0-9]+"));
    slug.replace(kNonAlnum, QStringLiteral("-"));
    while (slug.startsWith(QLatin1Char('-'))) {
        slug.remove(0, 1);
    }
    while (slug.endsWith(QLatin1Char('-'))) {
        slug.chop(1);
    }
    return slug.isEmpty() ? QStringLiteral("filter") : slug.left(48);
}

} // namespace

PredefinedFiltersController* PredefinedFiltersController::s_instance = nullptr;

PredefinedFiltersController::PredefinedFiltersController(QObject* parent)
    : QObject(parent), m_config(AppConfig::defaults()) {
    refreshStagedArchives();
}

PredefinedFiltersController::PredefinedFiltersController(ConfigStore& configStore, QObject* parent)
    : QObject(parent), m_configStore(&configStore), m_config(configStore.currentConfig()) {
    refreshStagedArchives();
}

PredefinedFiltersController::~PredefinedFiltersController() {
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

void PredefinedFiltersController::setInstance(PredefinedFiltersController* instance) {
    s_instance = instance;
}

PredefinedFiltersController*
PredefinedFiltersController::create(QQmlEngine* qmlEngine,
                                    // cppcheck-suppress constParameterPointer
                                    QJSEngine* jsEngine) {
    if (s_instance != nullptr) {
        if (jsEngine != nullptr) {
            QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
        }
        return s_instance;
    }
    return new PredefinedFiltersController(qmlEngine);
}

void PredefinedFiltersController::setOpenPathFn(OpenPathFn fn) {
    m_openPathFn = std::move(fn);
}

void PredefinedFiltersController::setApplyQueryFn(ApplyQueryFn fn) {
    m_applyQueryFn = std::move(fn);
}

void PredefinedFiltersController::setScreenSwitchFn(std::function<void(int)> fn) {
    m_screenSwitchFn = std::move(fn);
}

void PredefinedFiltersController::setIsDirOpenFn(IsDirOpenFn fn) {
    m_isDirOpenFn = std::move(fn);
}

void PredefinedFiltersController::setConfigPersistedFn(std::function<void()> fn) {
    m_configPersistedFn = std::move(fn);
}

void PredefinedFiltersController::setStagingBaseDir(const QString& dir) {
    m_stagingBaseDir = dir;
    refreshStagedArchives();
}

QString PredefinedFiltersController::stagingBaseDir() const {
    if (!m_stagingBaseDir.isEmpty()) {
        return m_stagingBaseDir;
    }
    return QString::fromStdString(qlogg::core::StagingDir::defaultBaseDir().string());
}

void PredefinedFiltersController::reloadFromStore() {
    if (m_configStore == nullptr) {
        return;
    }
    const AppConfig next = m_configStore->currentConfig();
    bool filtersModified = (next.predefinedFilters.size() != m_config.predefinedFilters.size());
    if (!filtersModified) {
        for (qsizetype i = 0; i < next.predefinedFilters.size(); ++i) {
            const auto& a = next.predefinedFilters.at(i);
            const auto& b = m_config.predefinedFilters.at(i);
            if (a.id != b.id || a.name != b.name || a.pattern != b.pattern ||
                a.isRegex != b.isRegex || a.caseSensitive != b.caseSensitive) {
                filtersModified = true;
                break;
            }
        }
    }
    bool favsModified = (next.favorites.size() != m_config.favorites.size());
    if (!favsModified) {
        for (qsizetype i = 0; i < next.favorites.size(); ++i) {
            const auto& a = next.favorites.at(i);
            const auto& b = m_config.favorites.at(i);
            if (a.path != b.path || a.isArchive != b.isArchive) {
                favsModified = true;
                break;
            }
        }
    }
    const bool quotaModified = (next.archives.cacheQuotaGiB != m_config.archives.cacheQuotaGiB);
    m_config = next;
    if (filtersModified) {
        emit filtersChanged();
    }
    if (favsModified) {
        emit favoritesChanged();
    }
    if (quotaModified) {
        emit cacheStatsChanged();
    }
    refreshStagedArchives();
}

QVariantList PredefinedFiltersController::filters() const {
    const QString query = m_searchQuery.trimmed();
    QVariantList list;
    for (const PredefinedFilterConfig& filter : m_config.predefinedFilters) {
        if (!query.isEmpty() && !filter.name.contains(query, Qt::CaseInsensitive) &&
            !filter.pattern.contains(query, Qt::CaseInsensitive)) {
            continue;
        }
        list.append(QVariantMap{
            {QStringLiteral("id"), filter.id},
            {QStringLiteral("name"), filter.name},
            {QStringLiteral("pattern"), filter.pattern},
            {QStringLiteral("isRegex"), filter.isRegex},
            {QStringLiteral("caseSensitive"), filter.caseSensitive},
        });
    }
    return list;
}

void PredefinedFiltersController::setSearchQuery(const QString& query) {
    if (m_searchQuery == query) {
        return;
    }
    m_searchQuery = query;
    emit searchQueryChanged();
    emit filtersChanged();
}

QVariantList PredefinedFiltersController::favorites() const {
    QVariantList list;
    for (const FavoriteEntryConfig& fav : m_config.favorites) {
        const QFileInfo info(fav.path);
        list.append(QVariantMap{
            {QStringLiteral("path"), fav.path},
            {QStringLiteral("displayName"), info.fileName().isEmpty() ? fav.path : info.fileName()},
            {QStringLiteral("isArchive"), fav.isArchive},
            {QStringLiteral("exists"), info.exists()},
        });
    }
    return list;
}

qint64 PredefinedFiltersController::quotaBytes() const noexcept {
    const int gib = (m_configStore != nullptr)
                        ? m_configStore->currentConfig().archives.cacheQuotaGiB
                        : m_config.archives.cacheQuotaGiB;
    return static_cast<qint64>(std::max(1, gib)) * kGiB;
}

QString PredefinedFiltersController::usedText() const {
    return formatBytes(m_usedBytes);
}

QString PredefinedFiltersController::quotaText() const {
    return formatBytes(quotaBytes());
}

const PredefinedFilterConfig* PredefinedFiltersController::findFilter(const QString& id) const {
    for (const PredefinedFilterConfig& filter : m_config.predefinedFilters) {
        if (filter.id == id) {
            return &filter;
        }
    }
    return nullptr;
}

bool PredefinedFiltersController::createFilter(const QString& name, const QString& pattern,
                                               bool isRegex, bool caseSensitive) {
    const QString trimmedName = name.trimmed();
    if (trimmedName.isEmpty()) {
        setErrorMessage(tr("Filter name must not be empty."));
        return false;
    }
    if (pattern.isEmpty()) {
        setErrorMessage(tr("Filter pattern must not be empty."));
        return false;
    }
    if (pattern.toUtf8().size() > kMaxFilterPatternBytes) {
        setErrorMessage(tr("Filter pattern exceeds %1 bytes.").arg(kMaxFilterPatternBytes));
        return false;
    }
    const auto valid =
        qlogg::core::HighlighterEngine::validatePattern(pattern.toStdString(), isRegex);
    if (!qlogg::core::isOk(valid)) {
        setErrorMessage(tr("Invalid pattern: %1")
                            .arg(QString::fromStdString(qlogg::core::getError(valid).message)));
        return false;
    }

    QSet<QString> usedIds;
    for (const PredefinedFilterConfig& filter : m_config.predefinedFilters) {
        usedIds.insert(filter.id);
    }
    const QString base = slugify(trimmedName);
    QString id = base;
    for (int n = 2; usedIds.contains(id); ++n) {
        id = QStringLiteral("%1-%2").arg(base).arg(n);
    }

    PredefinedFilterConfig filter;
    filter.id = id;
    filter.name = trimmedName;
    filter.pattern = pattern;
    filter.isRegex = isRegex;
    filter.caseSensitive = caseSensitive;
    m_config.predefinedFilters.append(std::move(filter));
    if (!persist()) {
        m_config.predefinedFilters.removeLast();
        return false;
    }
    clearError();
    emit filtersChanged();
    return true;
}

bool PredefinedFiltersController::deleteFilter(const QString& id) {
    const auto it =
        std::find_if(m_config.predefinedFilters.begin(), m_config.predefinedFilters.end(),
                     [&id](const PredefinedFilterConfig& f) { return f.id == id; });
    if (it == m_config.predefinedFilters.end()) {
        return false;
    }
    const PredefinedFilterConfig removed = *it;
    const auto index = std::distance(m_config.predefinedFilters.begin(), it);
    m_config.predefinedFilters.erase(it);
    if (!persist()) {
        m_config.predefinedFilters.insert(index, removed);
        return false;
    }
    clearError();
    emit filtersChanged();
    return true;
}

bool PredefinedFiltersController::applyFilter(const QString& id, bool combineOr) {
    const PredefinedFilterConfig* filter = findFilter(id);
    if (filter == nullptr) {
        setErrorMessage(tr("Unknown filter '%1'.").arg(id));
        return false;
    }
    if (!m_applyQueryFn) {
        setErrorMessage(tr("Open a log tab before applying a filter."));
        return false;
    }
    if (!m_applyQueryFn(filter->pattern, filter->isRegex, filter->caseSensitive, combineOr)) {
        setErrorMessage(combineOr
                            ? tr("Could not combine '%1' with the active search.").arg(filter->name)
                            : tr("Open a log tab before applying a filter."));
        return false;
    }
    clearError();
    if (m_screenSwitchFn) {
        m_screenSwitchFn(0);
    }
    return true;
}

bool PredefinedFiltersController::applyToActiveTab(const QString& id) {
    return applyFilter(id, false);
}

bool PredefinedFiltersController::combineOrWithActiveTab(const QString& id) {
    return applyFilter(id, true);
}

bool PredefinedFiltersController::isPortalPath(const QString& path) {
    return ConfigStore::isPortalPath(path);
}

bool PredefinedFiltersController::isFavorite(const QString& path) const {
    return std::any_of(m_config.favorites.cbegin(), m_config.favorites.cend(),
                       [&path](const FavoriteEntryConfig& fav) { return fav.path == path; });
}

bool PredefinedFiltersController::toggleFavorite(const QString& path, bool isArchive) {
    const QString trimmed = path.trimmed();
    for (qsizetype i = 0; i < m_config.favorites.size(); ++i) {
        if (m_config.favorites.at(i).path == trimmed) {
            const FavoriteEntryConfig removed = m_config.favorites.at(i);
            m_config.favorites.removeAt(i);
            if (!persist()) {
                m_config.favorites.insert(i, removed);
                return false;
            }
            clearError();
            emit favoritesChanged();
            refreshStagedArchives();
            return true;
        }
    }

    QString error;
    if (!ConfigStore::validateFavoritePath(trimmed, &error)) {
        setErrorMessage(error);
        return false;
    }
    m_config.favorites.append(FavoriteEntryConfig{trimmed, isArchive});
    if (!persist()) {
        m_config.favorites.removeLast();
        return false;
    }
    clearError();
    emit favoritesChanged();
    refreshStagedArchives();
    return true;
}

bool PredefinedFiltersController::openOrExtract(const QString& path) {
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty() || !QFileInfo::exists(trimmed)) {
        setErrorMessage(tr("File not found: %1").arg(trimmed));
        return false;
    }
    if (!m_openPathFn) {
        setErrorMessage(tr("Opening files is unavailable."));
        return false;
    }
    // ApplicationController dedupes by canonical path, focusing the tab that already holds the
    // staged directory instead of extracting again.
    if (!m_openPathFn(trimmed)) {
        setErrorMessage(tr("Could not open %1.").arg(trimmed));
        return false;
    }
    clearError();
    if (m_screenSwitchFn) {
        m_screenSwitchFn(0);
    }
    refreshStagedArchives();
    return true;
}

void PredefinedFiltersController::refreshStagedArchives() {
    struct Row {
        QVariantMap map;
        qint64 createdMs = 0;
    };
    std::vector<Row> rows;
    std::uint64_t totalBytes = 0;

    const std::filesystem::path baseDir(stagingBaseDir().toStdString());
    std::error_code ec;
    if (std::filesystem::is_directory(baseDir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(baseDir, ec)) {
            std::error_code entryEc;
            if (!entry.is_directory(entryEc) || entryEc) {
                continue;
            }
            const std::filesystem::path dir = entry.path();
            const std::uint64_t sizeBytes = directorySizeBytes(dir);
            totalBytes += sizeBytes;
            if (dir.filename().string().ends_with(".tmp")) {
                continue;
            }

            QJsonObject meta;
            QFile metaFile(QString::fromStdString((dir / "meta.json").string()));
            if (metaFile.open(QIODevice::ReadOnly) && metaFile.size() <= kMaxMetaJsonBytes) {
                meta = QJsonDocument::fromJson(metaFile.read(kMaxMetaJsonBytes)).object();
            }

            bool locked = false;
            static_cast<void>(tryLockStagingDir(dir, locked));

            const QString dirPath = QString::fromStdString(dir.string());
            const QString contentPath = QString::fromStdString((dir / "content.log").string());
            const QString sourcePath = meta.value(QStringLiteral("sourcePath")).toString();
            QString originalName = meta.value(QStringLiteral("originalName")).toString();
            if (originalName.isEmpty()) {
                originalName = QString::fromStdString(dir.filename().string());
            }
            const bool isOpen = m_isDirOpenFn ? m_isDirOpenFn(dirPath) : false;
            const qint64 size = static_cast<qint64>(sizeBytes);
            Row row;
            row.createdMs = meta.value(QStringLiteral("createdEpochMs")).toInteger();
            row.map = QVariantMap{
                {QStringLiteral("dirPath"), dirPath},
                {QStringLiteral("contentPath"), contentPath},
                {QStringLiteral("originalName"), originalName},
                {QStringLiteral("sourcePath"), sourcePath},
                {QStringLiteral("sizeBytes"), size},
                {QStringLiteral("sizeText"), formatBytes(size)},
                {QStringLiteral("locked"), locked},
                {QStringLiteral("isOpen"), isOpen || locked},
                {QStringLiteral("isComplete"), meta.value(QStringLiteral("isComplete")).toBool()},
                {QStringLiteral("truncated"), meta.value(QStringLiteral("truncated")).toBool()},
                {QStringLiteral("isFavorite"),
                 isFavorite(sourcePath.isEmpty() ? contentPath : sourcePath)},
            };
            rows.push_back(std::move(row));
        }
    }

    std::sort(rows.begin(), rows.end(),
              [](const Row& a, const Row& b) { return a.createdMs > b.createdMs; });
    QVariantList list;
    list.reserve(static_cast<qsizetype>(rows.size()));
    for (Row& row : rows) {
        list.append(std::move(row.map));
    }
    m_stagedArchives = std::move(list);
    m_usedBytes = static_cast<qint64>(totalBytes);
    emit stagedArchivesChanged();
    emit cacheStatsChanged();
}

QVariantMap PredefinedFiltersController::clearArchiveCache() {
    qint64 removedBytes = 0;
    int skippedLockedDirs = 0;
    qint64 skippedLockedBytes = 0;

    const std::filesystem::path baseDir(stagingBaseDir().toStdString());
    std::error_code ec;
    if (std::filesystem::is_directory(baseDir, ec)) {
        std::vector<std::filesystem::path> dirs;
        for (const auto& entry : std::filesystem::directory_iterator(baseDir, ec)) {
            std::error_code entryEc;
            if (entry.is_directory(entryEc) && !entryEc) {
                dirs.push_back(entry.path());
            }
        }
        for (const std::filesystem::path& dir : dirs) {
            const qint64 size = static_cast<qint64>(directorySizeBytes(dir));
            bool locked = false;
            // Hold the flock across removal so a concurrent opener cannot race us.
            const qlogg::core::UniqueFd lockFd = tryLockStagingDir(dir, locked);
            Q_UNUSED(lockFd);
            const QString dirPath = QString::fromStdString(dir.string());
            if (locked || (m_isDirOpenFn && m_isDirOpenFn(dirPath))) {
                ++skippedLockedDirs;
                skippedLockedBytes += size;
                continue;
            }
            std::error_code rmEc;
            std::filesystem::remove_all(dir, rmEc);
            if (!rmEc) {
                removedBytes += size;
            } else {
                qCWarning(lcArchive) << "Failed to remove staging dir" << dirPath
                                     << QString::fromStdString(rmEc.message());
            }
        }
    }

    refreshStagedArchives();
    return QVariantMap{
        {QStringLiteral("removedBytes"), removedBytes},
        {QStringLiteral("skippedLockedDirs"), skippedLockedDirs},
        {QStringLiteral("skippedLockedBytes"), skippedLockedBytes},
    };
}

void PredefinedFiltersController::clearError() {
    setErrorMessage(QString());
}

void PredefinedFiltersController::setErrorMessage(const QString& message) {
    if (m_errorMessage == message) {
        return;
    }
    m_errorMessage = message;
    emit errorMessageChanged();
}

bool PredefinedFiltersController::persist() {
    if (m_configStore == nullptr) {
        return true;
    }
    AppConfig cfg = m_configStore->currentConfig();
    cfg.predefinedFilters = m_config.predefinedFilters;
    cfg.favorites = m_config.favorites;
    QString error;
    if (!m_configStore->saveConfig(cfg, &error)) {
        setErrorMessage(tr("Failed to save configuration: %1").arg(error));
        return false;
    }
    if (m_configPersistedFn) {
        m_configPersistedFn();
    }
    return true;
}

} // namespace qlogg::app
