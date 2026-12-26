// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "SearchController.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/DocumentSnapshot.h"
#include "qlogg/core/FileWatchService.h"
#include "qlogg/core/HighlighterEngine.h"
#include "qlogg/core/IByteSource.h"
#include "qlogg/core/ISearchBackend.h"
#include "qlogg/core/ITextDecoder.h"
#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/LineMarks.h"
#include "qlogg/core/MatchSet.h"
#include "qlogg/core/SearchCoordinator.h"
#include "qlogg/core/StagingDir.h"
#include "qlogg/core/Types.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>

namespace qlogg::app {

class LogTabController : public QObject {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString filePath READ filePath NOTIFY fileInfoChanged)
    Q_PROPERTY(QString displayName READ displayName NOTIFY fileInfoChanged)
    Q_PROPERTY(qint64 fileSizeBytes READ fileSizeBytes NOTIFY fileInfoChanged)
    Q_PROPERTY(QString fileSizeText READ fileSizeText NOTIFY fileInfoChanged)
    Q_PROPERTY(qint64 totalLines READ totalLines NOTIFY totalLinesChanged)
    Q_PROPERTY(bool followTail READ followTail WRITE setFollowTail NOTIFY followTailChanged)
    Q_PROPERTY(QString encodingName READ encodingName NOTIFY encodingChanged)
    Q_PROPERTY(bool isPortalMount READ isPortalMount NOTIFY fileInfoChanged)
    Q_PROPERTY(bool isIndexing READ isIndexing NOTIFY statusChanged)
    Q_PROPERTY(QString bannerSeverity READ bannerSeverity NOTIFY bannerChanged)
    Q_PROPERTY(QString bannerMessage READ bannerMessage NOTIFY bannerChanged)
    Q_PROPERTY(QString bannerActionText READ bannerActionText NOTIFY bannerChanged)
    Q_PROPERTY(bool bannerDismissible READ bannerDismissible NOTIFY bannerChanged)
    Q_PROPERTY(QVariantList bookmarks READ bookmarks NOTIFY bookmarksChanged)
    Q_PROPERTY(qlogg::app::SearchController* search READ search CONSTANT)
    Q_PROPERTY(qint64 cursorLine READ cursorLine WRITE setCursorLine NOTIFY cursorLineChanged)
    Q_PROPERTY(qint64 topLine READ topLine WRITE setTopLine NOTIFY topLineChanged)
    Q_PROPERTY(int leftColumn READ leftColumn WRITE setLeftColumn NOTIFY leftColumnChanged)
    Q_PROPERTY(bool wrapLines READ wrapLines WRITE setWrapLines NOTIFY wrapLinesChanged)
    Q_PROPERTY(bool showGutter READ showGutter WRITE setShowGutter NOTIFY showGutterChanged)
    Q_PROPERTY(double splitRatio READ splitRatio WRITE setSplitRatio NOTIFY splitRatioChanged)
    Q_PROPERTY(QString tailCacheStatusText READ tailCacheStatusText NOTIFY statusChanged)
    Q_PROPERTY(QString warningStatusText READ warningStatusText NOTIFY statusChanged)
    Q_PROPERTY(bool isArchive READ isArchiveTab NOTIFY fileInfoChanged)
    Q_PROPERTY(bool isExtracting READ isExtracting NOTIFY statusChanged)

public:
    explicit LogTabController(QObject* parent = nullptr);
    LogTabController(qlogg::core::TabId tabId, qlogg::core::ChunkCacheCoordinator& cache,
                     std::size_t workerThreads, QObject* parent = nullptr,
                     std::shared_ptr<const qlogg::core::ITextDecoder> decoder = nullptr);
    ~LogTabController() override;

    LogTabController(const LogTabController&) = delete;
    LogTabController& operator=(const LogTabController&) = delete;
    LogTabController(LogTabController&&) = delete;
    LogTabController& operator=(LogTabController&&) = delete;

    void openFile(const QString& path);
    void openFileWithSession(const QString& path, const QString& encodingName, qint64 topLine,
                             int leftColumn, bool followTail, const QList<qint64>& bookmarks);
    void openStdin(int stdinFd = 0);
    // Opens an already-staged file (e.g. Scratchpad "Open as tab"); holds handle.lockFd until
    // the tab closes.
    void openStagedHandle(qlogg::core::StagedHandle handle, const QString& displayName);
    void shutdownDetached();

    qlogg::core::TabId tabId() const noexcept {
        return m_tabId;
    }
    QString canonicalPath() const {
        return m_canonicalPath;
    }

    QString filePath() const {
        return m_filePath;
    }
    QString displayName() const {
        return m_displayName;
    }
    qint64 fileSizeBytes() const noexcept {
        return m_fileSizeBytes;
    }
    QString fileSizeText() const {
        return m_fileSizeText;
    }
    qint64 totalLines() const noexcept {
        return m_totalLines;
    }

    bool followTail() const noexcept {
        return m_followTail;
    }
    void setFollowTail(bool follow);

    QString encodingName() const {
        return encodingToString(m_encoding);
    }
    qlogg::core::EncodingId encoding() const noexcept {
        return m_encoding;
    }

    bool isPortalMount() const noexcept {
        return m_isPortalMount;
    }
    bool isIndexing() const noexcept {
        return m_isIndexing;
    }

    QString bannerSeverity() const {
        return m_bannerSeverity;
    }
    QString bannerMessage() const {
        return m_bannerMessage;
    }
    QString bannerActionText() const {
        return m_bannerActionText;
    }
    bool bannerDismissible() const noexcept {
        return m_bannerDismissible;
    }

    QVariantList bookmarks() const;
    SearchController* search() noexcept {
        return &m_search;
    }
    const SearchController* search() const noexcept {
        return &m_search;
    }

    qint64 cursorLine() const noexcept {
        return m_cursorLine;
    }
    void setCursorLine(qint64 line);

    qint64 topLine() const noexcept {
        return m_topLine;
    }
    void setTopLine(qint64 line);

    int leftColumn() const noexcept {
        return m_leftColumn;
    }
    void setLeftColumn(int col);

    bool wrapLines() const noexcept {
        return m_wrapLines;
    }
    void setWrapLines(bool wrap);

    bool showGutter() const noexcept {
        return m_showGutter;
    }
    void setShowGutter(bool show);

    double splitRatio() const noexcept {
        return m_splitRatio;
    }
    void setSplitRatio(double ratio);

    QString tailCacheStatusText() const {
        return m_tailCacheStatusText;
    }
    QString warningStatusText() const {
        return m_warningStatusText;
    }

    // Accessors for LogViewportItem / MatchOverviewBarItem
    std::shared_ptr<const qlogg::core::DocumentSnapshot> latestSnapshot() const;
    std::shared_ptr<const qlogg::core::MatchSet> latestMatchSet() const;
    std::shared_ptr<const qlogg::core::ISearchBackend> activeSearchBackend() const;
    std::shared_ptr<qlogg::core::IByteSource> byteSource() const;
    std::shared_ptr<qlogg::core::LineIndexer> lineIndexer() const;
    std::shared_ptr<qlogg::core::LineMarks> lineMarks() const;
    std::shared_ptr<const qlogg::core::ITextDecoder> textDecoder() const;

    void setEncodingOverrideId(qlogg::core::EncodingId encoding);
    void setDefaultFallbackEncoding(qlogg::core::EncodingId encoding);
    void setWorkerThreadCount(std::size_t count);
    void setPreferVectorscan(bool prefer);
    void setPollIntervalMs(int intervalMs);
    void setPerTabCacheMiB(int mib);
    void setStatFsFnForTesting(qlogg::core::StatFsFn statFsFn);
    void setWindowedFallbackIndicator(bool active);
    void setActiveTab(bool active);
    void setStagingQuotaBytes(std::uint64_t bytes);

    // Phase 3 highlighter snapshot consumed by LogViewportItem (GUI thread only).
    void setHighlighterEngine(std::shared_ptr<const qlogg::core::HighlighterEngine> engine);
    std::shared_ptr<const qlogg::core::HighlighterEngine> highlighterEngine() const {
        return m_highlighter;
    }

    [[nodiscard]] bool isArchiveTab() const noexcept {
        return m_isArchive;
    }
    [[nodiscard]] bool isExtracting() const noexcept {
        return m_isExtracting;
    }
    // Staged directory held by this tab (archive extraction or staged handle), or empty.
    [[nodiscard]] QString stagedDirPath() const {
        return m_stagedDirPath;
    }
    [[nodiscard]] bool isStdinTab() const noexcept {
        return m_isStdin;
    }
    [[nodiscard]] qlogg::core::ContentGeneration contentGeneration() const noexcept {
        return m_generation;
    }
    [[nodiscard]] qlogg::core::LineEndingMode lineEndingMode() const noexcept {
        return m_lineEnding;
    }
    [[nodiscard]] bool isEscalatedToFolderPortal() const noexcept {
        return m_res && m_res->folderPortalDirFd.isValid();
    }
    [[nodiscard]] std::uint64_t searchRevision() const noexcept {
        return m_publishedSearchRevision;
    }

    Q_INVOKABLE void setEncodingOverride(const QString& encodingName);
    Q_INVOKABLE void jumpToLine(qint64 oneBasedLine);
    Q_INVOKABLE void toggleBookmark(qint64 zeroBasedLine);
    Q_INVOKABLE void nextBookmark();
    Q_INVOKABLE void prevBookmark();
    Q_INVOKABLE void removeBookmark(qint64 zeroBasedLine);
    Q_INVOKABLE void clearBookmarks();
    Q_INVOKABLE void dismissBanner();
    Q_INVOKABLE void handleBannerAction();
    Q_INVOKABLE void requestParentFolderPortalAccess(const QUrl& folderUrl);
    Q_INVOKABLE void confirmParentFolderPortalAccess();
    Q_INVOKABLE void cancelParentFolderPortalAccess();

    // Called by SearchController
    void runSearch();
    void cancelSearch();
    void jumpToNextMatch();
    void jumpToPrevMatch();
    void exportMatchesToPath(const QString& destPath);
    void onInvertMatchToggled();

    static QString encodingToString(qlogg::core::EncodingId encoding);
    static qlogg::core::EncodingId encodingFromString(const QString& name);
    static QString formatFileSize(std::uint64_t bytes);

signals:
    void fileInfoChanged();
    void totalLinesChanged();
    void followTailChanged();
    void encodingChanged();
    void bannerChanged();
    void bookmarksChanged();
    void cursorLineChanged();
    void topLineChanged();
    void leftColumnChanged();
    void wrapLinesChanged();
    void showGutterChanged();
    void splitRatioChanged();
    void statusChanged();
    void documentReset();
    void snapshotUpdated();
    void matchSetUpdated();
    void folderPortalDialogRequested();
    void portalConfirmDialogRequested(const QString& fullPath);
    void jumpRequested(qint64 zeroBasedLine);
    void activeChanged(bool active);
    void highlighterChanged();

private:
    struct Resources {
        std::shared_ptr<qlogg::core::IByteSource> byteSource;
        std::shared_ptr<qlogg::core::LineIndexer> indexer;
        std::shared_ptr<qlogg::core::LineMarks> marks;
        std::shared_ptr<qlogg::core::SearchCoordinator> searchCoordinator;
        std::unique_ptr<qlogg::core::FileWatchService> watcher;
        std::shared_ptr<const qlogg::core::ITextDecoder> decoder;
        qlogg::core::UniqueFd folderPortalDirFd;
        std::string folderPortalBasename;
        std::optional<qlogg::core::StagedHandle> stagedHandle;
        qlogg::core::ChunkCacheCoordinator* cache = nullptr;
        qlogg::core::TabId tabId = 0;
        std::mutex stopMutex;
        std::mutex indexRunMutex;
        std::stop_source indexStop{std::nostopstate};
        std::stop_source searchStop{std::nostopstate};
        std::stop_source spoolStop{std::nostopstate};
        std::atomic<bool> closed{false};
    };

    void startIndexing(bool clearExisting, bool rerunSearchWhenDone);
    void startTailScan();
    void handleWatchEvent(qlogg::core::WatchEventKind kind,
                          const qlogg::core::FileIdentity& identity);
    void setBanner(const QString& severity, const QString& message, const QString& actionText = {},
                   bool dismissible = true, bool isPortalAction = false);
    void updateStatusTexts();
    void cancelActiveWorkers();
    void detectEncodingAndLineEnding();
    void reclassifyLineEnding();
    void checkDecoderFallbackBanner();
    void attachSourceAndWatch(const QString& path, bool isStdin);
    void openArchive(const QString& path);
    void applyStagedResultBanner(bool truncated, const QStringList& warnings);

    qlogg::core::TabId m_tabId = 0;
    qlogg::core::ChunkCacheCoordinator* m_cache = nullptr;
    std::size_t m_workerThreads = 0;

    std::shared_ptr<Resources> m_res;
    mutable std::mutex m_snapshotMutex;
    std::shared_ptr<const qlogg::core::DocumentSnapshot> m_latestSnapshot;
    std::shared_ptr<const qlogg::core::MatchSet> m_latestMatchSet;

    qlogg::core::ContentGeneration m_generation = 1;
    qlogg::core::EncodingId m_encoding = qlogg::core::EncodingId::Utf8;
    qlogg::core::EncodingId m_fallbackEncoding = qlogg::core::EncodingId::Utf8;
    qlogg::core::LineEndingMode m_lineEnding = qlogg::core::LineEndingMode::Lf;
    bool m_hasExplicitEncodingOverride = false;
    bool m_preferVectorscan = true;
    int m_pollIntervalMs = 250;
    int m_perTabCacheMiB = 64;
    qlogg::core::StatFsFn m_statFsFnForTesting;
    std::optional<qint64> m_pendingRestoreTopLine;
    bool m_hasRestoredBookmarks = false;

    QString m_filePath;
    QString m_canonicalPath;
    QString m_displayName;
    qint64 m_fileSizeBytes = 0;
    QString m_fileSizeText = QStringLiteral("0 B");
    qint64 m_totalLines = 0;
    bool m_followTail = false;
    bool m_isPortalMount = false;
    bool m_isIndexing = false;
    bool m_windowedFallback = false;
    bool m_bannerIsPortalAction = false;
    bool m_isActiveTab = true;
    bool m_isStdin = false;
    bool m_isArchive = false;
    bool m_isExtracting = false;
    QString m_stagedDirPath;
    std::uint64_t m_stagingQuotaBytes = qlogg::core::kDefaultStagingQuotaBytes;
    std::shared_ptr<const qlogg::core::HighlighterEngine> m_highlighter;

    QString m_bannerSeverity = QStringLiteral("info");
    QString m_bannerMessage;
    QString m_bannerActionText;
    bool m_bannerDismissible = true;

    SearchController m_search;
    qint64 m_cursorLine = 0;
    qint64 m_topLine = 0;
    int m_leftColumn = 0;
    bool m_wrapLines = false;
    bool m_showGutter = true;
    double m_splitRatio = 0.65;

    QString m_tailCacheStatusText = QStringLiteral("64 MiB");
    QString m_warningStatusText;

    qlogg::core::UniqueFd m_pendingPortalDirFd;
    std::string m_pendingPortalBasename;
    QString m_pendingPortalDisplayPath;
    bool m_hasActiveSearchQuery = false;
    std::uint64_t m_searchRevision = 0;
    std::uint64_t m_publishedSearchRevision = 0;
};

} // namespace qlogg::app
