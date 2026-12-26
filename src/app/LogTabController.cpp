// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "LogTabController.h"

#include "LoggingCategories.h"
#include "QtTextDecoder.h"

#include "qlogg/core/ArchiveExtractor.h"
#include "qlogg/core/EncodingDetector.h"
#include "qlogg/core/PreadByteSource.h"
#include "qlogg/core/StdinSpooler.h"

#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <fcntl.h>
#include <filesystem>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace qlogg::app {

LogTabController::LogTabController(QObject* parent) : QObject(parent) {
    m_search.attachTabController(this);
}

LogTabController::LogTabController(qlogg::core::TabId tabId,
                                   qlogg::core::ChunkCacheCoordinator& cache,
                                   std::size_t workerThreads, QObject* parent,
                                   std::shared_ptr<const qlogg::core::ITextDecoder> decoder)
    : QObject(parent), m_tabId(tabId), m_cache(&cache), m_workerThreads(workerThreads) {
    m_search.attachTabController(this);
    m_res = std::make_shared<Resources>();
    m_res->marks = std::make_shared<qlogg::core::LineMarks>();
    m_res->decoder = decoder ? std::move(decoder) : std::make_shared<QtTextDecoder>();
    m_res->cache = m_cache;
    m_res->tabId = m_tabId;
}

LogTabController::~LogTabController() {
    shutdownDetached();
}

void LogTabController::shutdownDetached() {
    if (!m_res) {
        return;
    }
    auto res = std::move(m_res);
    res->closed.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(res->stopMutex);
        res->indexStop.request_stop();
        res->searchStop.request_stop();
        res->spoolStop.request_stop();
    }
    if (res->searchCoordinator) {
        res->searchCoordinator->cancel();
    }
    if (res->cache) {
        res->cache->releaseTab(res->tabId);
        res->cache = nullptr;
    }

    // Non-blocking detached teardown so stalled Document Portal FUSE reads cannot freeze UI.
    // Rely on shared_ptr<Resources> refcounting so in-flight index/search/spool workers never
    // race against member resets; they drop their reference upon exiting.
    std::thread([res = std::move(res)]() mutable {
        if (res->watcher) {
            res->watcher->stop();
        }
        if (res->searchCoordinator) {
            res->searchCoordinator->cancel();
        }
        res.reset();
    }).detach();
}

void LogTabController::openFile(const QString& path) {
    if (!m_res || !m_cache) {
        return;
    }

    m_isStdin = false;
    m_filePath = path;
    std::error_code ec;
    const auto canonical =
        std::filesystem::weakly_canonical(std::filesystem::path(path.toStdString()), ec);
    m_canonicalPath = (!ec && !canonical.empty()) ? QString::fromStdString(canonical.string())
                                                  : QFileInfo(path).absoluteFilePath();
    m_displayName = QFileInfo(path).fileName();
    if (m_displayName.isEmpty()) {
        m_displayName = m_filePath;
    }

    if (qlogg::core::ArchiveExtractor::isSupportedArchivePath(
            std::filesystem::path(path.toStdString()))) {
        openArchive(path);
        return;
    }

    attachSourceAndWatch(path, false);
}

void LogTabController::openArchive(const QString& path) {
    m_isArchive = true;
    m_isExtracting = true;
    emit fileInfoChanged();
    emit statusChanged();
    setBanner(QStringLiteral("info"), tr("Extracting %1…").arg(m_displayName), {}, true);

    std::stop_source spoolStop;
    {
        std::lock_guard<std::mutex> lock(m_res->stopMutex);
        m_res->spoolStop = spoolStop;
    }

    qlogg::core::StagingOptions opts;
    opts.cacheQuotaBytes = m_stagingQuotaBytes;

    QPointer<LogTabController> guard(this);
    auto res = m_res;
    const std::filesystem::path archivePath(path.toStdString());
    std::thread([guard, res, archivePath, opts, stopToken = spoolStop.get_token()]() {
        auto result = qlogg::core::ArchiveExtractor::extract(
            archivePath, opts,
            [guard](std::uint64_t bytesWritten, bool /*isComplete*/) {
                if (!guard) {
                    return;
                }
                QMetaObject::invokeMethod(
                    guard,
                    [guard, bytesWritten]() {
                        if (!guard) {
                            return;
                        }
                        if (guard->m_res && guard->m_res->byteSource) {
                            static_cast<void>(guard->m_res->byteSource->refreshSize());
                        }
                        guard->m_fileSizeBytes = static_cast<qint64>(bytesWritten);
                        guard->m_fileSizeText = formatFileSize(bytesWritten);
                        emit guard->fileInfoChanged();
                    },
                    Qt::QueuedConnection);
            },
            stopToken,
            [guard](const std::filesystem::path& contentPath) {
                if (!guard) {
                    return;
                }
                const QString qPath = QString::fromStdString(contentPath.string());
                const QString qDir = QString::fromStdString(contentPath.parent_path().string());
                QMetaObject::invokeMethod(
                    guard,
                    [guard, qPath, qDir]() {
                        if (guard && guard->m_res && !guard->m_res->closed.load() &&
                            !guard->m_res->byteSource) {
                            guard->m_stagedDirPath = qDir;
                            guard->attachSourceAndWatch(qPath, true);
                        }
                    },
                    Qt::QueuedConnection);
            });

        if (!guard || res->closed.load()) {
            return;
        }
        if (!qlogg::core::isOk(result)) {
            const auto& err = qlogg::core::getError(result);
            const bool cancelled = err.code == qlogg::core::ErrorCode::Cancelled;
            const QString msg = QString::fromStdString(err.message);
            QMetaObject::invokeMethod(
                guard,
                [guard, msg, cancelled]() {
                    if (!guard) {
                        return;
                    }
                    guard->m_isExtracting = false;
                    emit guard->statusChanged();
                    if (!cancelled) {
                        guard->setBanner(QStringLiteral("error"),
                                         tr("Archive extraction failed: %1").arg(msg), {}, true);
                    }
                },
                Qt::QueuedConnection);
            return;
        }

        auto handle = std::move(std::get<qlogg::core::StagedHandle>(result));
        const bool truncated = handle.truncated;
        QStringList warnings;
        for (const std::string& w : handle.warnings) {
            warnings.append(QString::fromStdString(w));
        }
        const QString contentPath = QString::fromStdString(handle.contentPath.string());
        const QString dirPath = QString::fromStdString(handle.dirPath.string());
        {
            std::lock_guard<std::mutex> lock(res->stopMutex);
            if (res->closed.load(std::memory_order_acquire)) {
                return;
            }
            // Hold the staging lock fd until the tab closes (Resources teardown).
            res->stagedHandle = std::move(handle);
        }

        QMetaObject::invokeMethod(
            guard,
            [guard, truncated, warnings, contentPath, dirPath]() {
                if (!guard || !guard->m_res) {
                    return;
                }
                guard->m_isExtracting = false;
                guard->m_stagedDirPath = dirPath;
                if (!guard->m_res->byteSource && !contentPath.isEmpty()) {
                    guard->attachSourceAndWatch(contentPath, true);
                } else if (guard->m_res->byteSource) {
                    static_cast<void>(guard->m_res->byteSource->refreshSize());
                    guard->m_fileSizeBytes = static_cast<qint64>(guard->m_res->byteSource->size());
                    guard->m_fileSizeText =
                        formatFileSize(static_cast<std::uint64_t>(guard->m_fileSizeBytes));
                    guard->detectEncodingAndLineEnding();
                    guard->startIndexing(true, false);
                }
                guard->applyStagedResultBanner(truncated, warnings);
                emit guard->fileInfoChanged();
                emit guard->statusChanged();
            },
            Qt::QueuedConnection);
    }).detach();
}

void LogTabController::applyStagedResultBanner(bool truncated, const QStringList& warnings) {
    if (truncated) {
        const QString detail = warnings.isEmpty()
                                   ? tr("Extraction stopped early; showing complete lines only.")
                                   : warnings.join(QLatin1Char(' '));
        setBanner(QStringLiteral("warn"), detail, {}, false);
    } else if (!warnings.isEmpty()) {
        // Multi-entry bundle (first regular file shown) and 200:1 ratio notices.
        setBanner(QStringLiteral("info"), warnings.join(QLatin1Char(' ')), {}, true);
    } else if (m_bannerMessage == tr("Extracting %1…").arg(m_displayName)) {
        dismissBanner();
    }
}

void LogTabController::openStagedHandle(qlogg::core::StagedHandle handle,
                                        const QString& displayName) {
    if (!m_res || !m_cache) {
        return;
    }
    m_isStdin = false;
    const QString contentPath = QString::fromStdString(handle.contentPath.string());
    m_filePath = contentPath;
    m_canonicalPath = QFileInfo(contentPath).absoluteFilePath();
    m_displayName = displayName.isEmpty() ? QFileInfo(contentPath).fileName() : displayName;
    m_stagedDirPath = QString::fromStdString(handle.dirPath.string());
    const bool truncated = handle.truncated;
    QStringList warnings;
    for (const std::string& w : handle.warnings) {
        warnings.append(QString::fromStdString(w));
    }
    {
        std::lock_guard<std::mutex> lock(m_res->stopMutex);
        m_res->stagedHandle = std::move(handle);
    }
    attachSourceAndWatch(contentPath, true);
    if (truncated || !warnings.isEmpty()) {
        applyStagedResultBanner(truncated, warnings);
    }
}

void LogTabController::setStagingQuotaBytes(std::uint64_t bytes) {
    m_stagingQuotaBytes = bytes;
}

void LogTabController::setHighlighterEngine(
    std::shared_ptr<const qlogg::core::HighlighterEngine> engine) {
    if (m_highlighter == engine) {
        return;
    }
    m_highlighter = std::move(engine);
    emit highlighterChanged();
}

void LogTabController::openFileWithSession(const QString& path, const QString& encodingName,
                                           qint64 topLine, int leftColumn, bool followTail,
                                           const QList<qint64>& bookmarks) {
    if (!encodingName.trimmed().isEmpty()) {
        m_hasExplicitEncodingOverride = true;
        m_encoding = encodingFromString(encodingName);
        emit encodingChanged();
    }
    m_pendingRestoreTopLine = std::max<qint64>(0, topLine);
    setLeftColumn(leftColumn);
    if (m_res && m_res->marks && !bookmarks.isEmpty()) {
        m_res->marks->clear();
        for (const qint64 line : bookmarks) {
            if (line >= 0) {
                m_res->marks->toggle(line);
            }
        }
        m_hasRestoredBookmarks = true;
        emit bookmarksChanged();
    }
    openFile(path);
    setFollowTail(followTail);
}

void LogTabController::detectEncodingAndLineEnding() {
    if (!m_res || !m_res->byteSource) {
        return;
    }
    const std::size_t sampleSize = static_cast<std::size_t>(
        std::min<std::uint64_t>(m_res->byteSource->size(), qlogg::core::kEncodingSampleBytes));
    if (sampleSize == 0U) {
        if (!m_hasExplicitEncodingOverride) {
            m_encoding = m_fallbackEncoding;
            emit encodingChanged();
        }
        m_lineEnding = qlogg::core::LineEndingMode::Lf;
        return;
    }

    std::vector<std::byte> sample(sampleSize);
    const auto readRes =
        m_res->byteSource->readSpan(0U, std::span<std::byte>(sample.data(), sample.size()));
    if (!qlogg::core::isOk(readRes)) {
        return;
    }
    const std::size_t got = std::get<std::size_t>(readRes);
    const std::span<const std::byte> sampleSpan(sample.data(), got);

    if (!m_hasExplicitEncodingOverride) {
        const auto detected = qlogg::core::detectEncoding(sampleSpan, m_fallbackEncoding);
        const bool encChanged = (m_encoding != detected.encoding);
        m_encoding = detected.encoding;
        m_lineEnding = detected.lineEnding;
        if (encChanged) {
            emit encodingChanged();
        }
    } else {
        m_lineEnding = qlogg::core::classifyLineEndingMode(
            sampleSpan, qlogg::core::framingClassForEncoding(m_encoding));
    }
}

void LogTabController::reclassifyLineEnding() {
    if (!m_res || !m_res->byteSource) {
        return;
    }
    const std::size_t sampleSize = static_cast<std::size_t>(
        std::min<std::uint64_t>(m_res->byteSource->size(), qlogg::core::kEncodingSampleBytes));
    if (sampleSize == 0U) {
        m_lineEnding = qlogg::core::LineEndingMode::Lf;
        return;
    }
    std::vector<std::byte> sample(sampleSize);
    const auto readRes =
        m_res->byteSource->readSpan(0U, std::span<std::byte>(sample.data(), sample.size()));
    if (!qlogg::core::isOk(readRes)) {
        return;
    }
    const std::size_t got = std::get<std::size_t>(readRes);
    m_lineEnding =
        qlogg::core::classifyLineEndingMode(std::span<const std::byte>(sample.data(), got),
                                            qlogg::core::framingClassForEncoding(m_encoding));
}

void LogTabController::checkDecoderFallbackBanner() {
    if (!m_res || !m_res->decoder) {
        return;
    }
    if (const auto* qtDecoder = dynamic_cast<const QtTextDecoder*>(m_res->decoder.get());
        qtDecoder != nullptr && qtDecoder->hadDecoderFallback()) {
        const QString failedEnc = encodingToString(qtDecoder->lastFallbackEncoding());
        qtDecoder->clearDecoderFallbackFlag();
        setBanner(QStringLiteral("warn"),
                  tr("ICU codec '%1' is unavailable; fell back to UTF-8 with U+FFFD replacement.")
                      .arg(failedEnc),
                  {}, true);
    }
}

void LogTabController::attachSourceAndWatch(const QString& path, bool isStdin) {
    auto opened = qlogg::core::PreadByteSource::open(path.toStdString(), m_tabId, *m_cache);
    if (!qlogg::core::isOk(opened)) {
        const auto& err = qlogg::core::getError(opened);
        setBanner(QStringLiteral("error"),
                  tr("Failed to open file: %1").arg(QString::fromStdString(err.message)), {}, true);
        emit fileInfoChanged();
        return;
    }

    m_res->byteSource = std::move(std::get<std::unique_ptr<qlogg::core::PreadByteSource>>(opened));
    m_res->indexer = std::make_shared<qlogg::core::LineIndexer>();
    m_res->indexer->setSource(m_res->byteSource.get());

    qlogg::core::SearchCoordinatorOptions searchOpts;
    searchOpts.workerThreads = m_workerThreads;
    searchOpts.decoder = m_res->decoder;
    m_res->searchCoordinator = std::make_shared<qlogg::core::SearchCoordinator>(
        *m_res->byteSource, *m_res->indexer, searchOpts);

    m_fileSizeBytes = static_cast<qint64>(m_res->byteSource->size());
    m_fileSizeText = formatFileSize(static_cast<std::uint64_t>(m_fileSizeBytes));

    detectEncodingAndLineEnding();

    if (!isStdin) {
        m_res->watcher = std::make_unique<qlogg::core::FileWatchService>();
        qlogg::core::WatchOptions watchOpts;
        watchOpts.pollIntervalMs = m_pollIntervalMs;
        watchOpts.statFsFn = m_statFsFnForTesting;
        QPointer<LogTabController> guard(this);
        auto watchRes = m_res->watcher->start(
            path.toStdString(), std::move(watchOpts),
            [guard](qlogg::core::WatchEventKind kind, const qlogg::core::FileIdentity& identity) {
                if (!guard) {
                    return;
                }
                QMetaObject::invokeMethod(
                    guard,
                    [guard, kind, identity]() {
                        if (guard) {
                            guard->handleWatchEvent(kind, identity);
                        }
                    },
                    Qt::QueuedConnection);
            });

        if (qlogg::core::isOk(watchRes)) {
            m_isPortalMount =
                (m_res->watcher->backendKind() == qlogg::core::WatchBackendKind::PortalFstatPoll);
            if (m_isPortalMount) {
                setBanner(
                    QStringLiteral("info"),
                    tr("Opened via Flatpak single-file portal. Rename-based log rotation requires "
                       "parent folder access."),
                    tr("Grant folder access"), true, true);
            }
        }
    }

    updateStatusTexts();
    emit fileInfoChanged();
    startIndexing(true, false);
}

void LogTabController::openStdin(int stdinFd) {
    if (!m_res || !m_cache) {
        return;
    }

    m_isStdin = true;
    m_filePath = QStringLiteral("stdin");
    m_canonicalPath = QStringLiteral("<stdin:%1>").arg(m_tabId);
    m_displayName = QStringLiteral("stdin");
    emit fileInfoChanged();

    std::stop_source spoolStop;
    {
        std::lock_guard<std::mutex> lock(m_res->stopMutex);
        m_res->spoolStop = spoolStop;
    }

    QPointer<LogTabController> guard(this);
    auto res = m_res;
    std::thread([guard, res, stdinFd, stopToken = spoolStop.get_token()]() {
        qlogg::core::StagingOptions opts;
        auto result = qlogg::core::StdinSpooler::spool(
            stdinFd, opts,
            [guard](std::uint64_t bytesWritten, bool isComplete) {
                if (!guard) {
                    return;
                }
                QMetaObject::invokeMethod(
                    guard,
                    [guard, bytesWritten, isComplete]() {
                        if (!guard) {
                            return;
                        }
                        if (guard->m_res && guard->m_res->byteSource) {
                            static_cast<void>(guard->m_res->byteSource->refreshSize());
                        }
                        guard->m_fileSizeBytes = static_cast<qint64>(bytesWritten);
                        guard->m_fileSizeText = formatFileSize(bytesWritten);
                        emit guard->fileInfoChanged();
                        if (isComplete && guard->m_res && guard->m_res->indexer) {
                            guard->m_res->indexer->markSourceComplete();
                            guard->startTailScan();
                        }
                    },
                    Qt::QueuedConnection);
            },
            stopToken, {},
            [guard](const std::filesystem::path& contentPath) {
                if (!guard) {
                    return;
                }
                const QString qPath = QString::fromStdString(contentPath.string());
                QMetaObject::invokeMethod(
                    guard,
                    [guard, qPath]() {
                        if (guard && guard->m_res && !guard->m_res->closed.load()) {
                            guard->m_filePath = qPath;
                            guard->attachSourceAndWatch(qPath, true);
                        }
                    },
                    Qt::QueuedConnection);
            });

        if (!guard || res->closed.load()) {
            return;
        }
        if (!qlogg::core::isOk(result)) {
            const auto& err = qlogg::core::getError(result);
            const QString msg = QString::fromStdString(err.message);
            QMetaObject::invokeMethod(
                guard,
                [guard, msg]() {
                    if (guard) {
                        guard->setBanner(QStringLiteral("error"),
                                         tr("stdin spooling failed: %1").arg(msg), {}, true);
                    }
                },
                Qt::QueuedConnection);
            return;
        }

        auto handle = std::move(std::get<qlogg::core::StagedHandle>(result));
        const bool truncated = handle.truncated;
        const bool hadWarnings = !handle.warnings.empty();
        const QString warnMsg =
            hadWarnings ? QString::fromStdString(handle.warnings.front()) : QString();
        const QString contentPath = QString::fromStdString(handle.contentPath.string());
        {
            std::lock_guard<std::mutex> lock(res->stopMutex);
            if (res->closed.load(std::memory_order_acquire)) {
                return;
            }
            res->stagedHandle = std::move(handle);
        }

        QMetaObject::invokeMethod(
            guard,
            [guard, truncated, warnMsg, contentPath]() {
                if (!guard || !guard->m_res) {
                    return;
                }
                if (!guard->m_res->byteSource && !contentPath.isEmpty()) {
                    guard->m_filePath = contentPath;
                    guard->attachSourceAndWatch(contentPath, true);
                }
                if (guard->m_res->byteSource) {
                    static_cast<void>(guard->m_res->byteSource->refreshSize());
                }
                if (guard->m_res->indexer) {
                    guard->m_res->indexer->markSourceComplete();
                }
                if (truncated && !warnMsg.isEmpty()) {
                    guard->setBanner(QStringLiteral("warn"), warnMsg, {}, false);
                }
                guard->startIndexing(false, false);
            },
            Qt::QueuedConnection);
    }).detach();
}

void LogTabController::startIndexing(bool clearExisting, bool rerunSearchWhenDone) {
    if (!m_res || !m_res->byteSource || !m_res->indexer) {
        return;
    }

    if (clearExisting) {
        m_res->indexer->reset(m_generation, m_encoding,
                              qlogg::core::framingClassForEncoding(m_encoding));
        {
            std::lock_guard<std::mutex> lock(m_snapshotMutex);
            m_latestSnapshot = m_res->indexer->snapshot();
            m_latestMatchSet.reset();
        }
        m_publishedSearchRevision = ++m_searchRevision;
        m_totalLines = 0;
        emit totalLinesChanged();
        emit documentReset();
    }

    std::stop_source stopSource;
    {
        std::lock_guard<std::mutex> lock(m_res->stopMutex);
        m_res->indexStop.request_stop();
        m_res->indexStop = stopSource;
    }

    m_isIndexing = true;
    emit statusChanged();

    QPointer<LogTabController> guard(this);
    auto res = m_res;
    const auto encoding = m_encoding;
    const auto framing = qlogg::core::framingClassForEncoding(encoding);
    const auto gen = m_generation;
    const bool isStdin = m_isStdin;

    std::thread([guard, res, encoding, framing, gen, isStdin, rerunSearchWhenDone,
                 stopToken = stopSource.get_token()]() {
        if (stopToken.stop_requested() || res->closed.load(std::memory_order_acquire)) {
            return;
        }
        std::lock_guard<std::mutex> runLock(res->indexRunMutex);
        if (stopToken.stop_requested() || res->closed.load(std::memory_order_acquire)) {
            return;
        }

        auto progressFn = [guard,
                           gen](const std::shared_ptr<const qlogg::core::DocumentSnapshot>& snap) {
            if (!guard || !snap || snap->generation != gen) {
                return;
            }
            QMetaObject::invokeMethod(
                guard,
                [guard, snap, gen]() {
                    if (!guard || guard->m_generation != gen) {
                        return;
                    }
                    {
                        std::lock_guard<std::mutex> lock(guard->m_snapshotMutex);
                        guard->m_latestSnapshot = snap;
                    }
                    if (guard->m_totalLines != snap->totalLines) {
                        guard->m_totalLines = snap->totalLines;
                        emit guard->totalLinesChanged();
                    }
                    emit guard->snapshotUpdated();
                    if (guard->m_followTail && snap->totalLines > 0) {
                        emit guard->jumpRequested(snap->totalLines - 1);
                    }
                },
                Qt::QueuedConnection);
        };

        auto result =
            res->indexer->start(*res->byteSource, encoding, framing, gen, progressFn, stopToken);
        if (!isStdin && qlogg::core::isOk(result) && !stopToken.stop_requested()) {
            res->indexer->markSourceComplete();
        }
        const auto finalSnap = res->indexer->snapshot();

        if (!guard || res->closed.load() || stopToken.stop_requested()) {
            return;
        }
        QMetaObject::invokeMethod(
            guard,
            [guard, finalSnap, gen, rerunSearchWhenDone]() {
                if (!guard || guard->m_generation != gen) {
                    return;
                }
                guard->m_isIndexing = false;
                if (finalSnap) {
                    {
                        std::lock_guard<std::mutex> lock(guard->m_snapshotMutex);
                        guard->m_latestSnapshot = finalSnap;
                    }
                    if (guard->m_totalLines != finalSnap->totalLines) {
                        guard->m_totalLines = finalSnap->totalLines;
                        emit guard->totalLinesChanged();
                    }
                    emit guard->snapshotUpdated();
                    if (guard->m_hasRestoredBookmarks && guard->m_res && guard->m_res->marks) {
                        guard->m_res->marks->pruneBeyond(finalSnap->totalLines);
                        guard->m_hasRestoredBookmarks = false;
                        emit guard->bookmarksChanged();
                    }
                    if (guard->m_pendingRestoreTopLine.has_value() && finalSnap->totalLines > 0) {
                        const qint64 clampedTop = std::clamp<qint64>(
                            *guard->m_pendingRestoreTopLine, 0, finalSnap->totalLines - 1);
                        guard->m_pendingRestoreTopLine.reset();
                        guard->setTopLine(clampedTop);
                        if (!guard->m_followTail) {
                            emit guard->jumpRequested(clampedTop);
                        }
                    }
                    if (guard->m_followTail && finalSnap->totalLines > 0) {
                        emit guard->jumpRequested(finalSnap->totalLines - 1);
                    }
                }
                guard->checkDecoderFallbackBanner();
                guard->updateStatusTexts();
                emit guard->statusChanged();
                if (rerunSearchWhenDone && guard->m_hasActiveSearchQuery) {
                    guard->runSearch();
                }
            },
            Qt::QueuedConnection);
    }).detach();
}

void LogTabController::startTailScan() {
    if (!m_res || !m_res->searchCoordinator || !m_hasActiveSearchQuery) {
        return;
    }
    const auto snap = latestSnapshot();
    const auto ms = latestMatchSet();
    if (!snap || !ms) {
        return;
    }
    const qlogg::core::LineNumber fromLine = ms->scannedLineCount;
    if (snap->totalLines <= fromLine) {
        return;
    }

    std::stop_source stopSource;
    {
        std::lock_guard<std::mutex> lock(m_res->stopMutex);
        m_res->searchStop = stopSource;
    }
    QPointer<LogTabController> guard(this);
    auto res = m_res;
    const auto gen = m_generation;
    std::thread([guard, res, snap, fromLine, gen, stopToken = stopSource.get_token()]() {
        auto r = res->searchCoordinator->appendTailScan(*snap, fromLine, stopToken);
        if (!qlogg::core::isOk(r) || !guard || res->closed.load() || stopToken.stop_requested()) {
            return;
        }
        const auto updatedMs = res->searchCoordinator->latestMatchSet();
        QMetaObject::invokeMethod(
            guard,
            [guard, updatedMs, gen]() {
                if (!guard || guard->m_generation != gen || !updatedMs) {
                    return;
                }
                {
                    std::lock_guard<std::mutex> lock(guard->m_snapshotMutex);
                    guard->m_latestMatchSet = updatedMs;
                }
                const bool inv = guard->m_search.invertMatch();
                guard->m_search.updateResults(
                    updatedMs->totalMatches(inv), updatedMs->indeterminateCount,
                    updatedMs->oversizedSkippedCount, static_cast<double>(updatedMs->elapsedMs));
                emit guard->matchSetUpdated();
                guard->checkDecoderFallbackBanner();
                guard->updateStatusTexts();
                emit guard->statusChanged();
            },
            Qt::QueuedConnection);
    }).detach();
}

void LogTabController::handleWatchEvent(qlogg::core::WatchEventKind kind,
                                        const qlogg::core::FileIdentity& /*identity*/) {
    if (!m_res || !m_res->byteSource) {
        return;
    }

    switch (kind) {
    case qlogg::core::WatchEventKind::Appended: {
        const auto oldSize = m_res->byteSource->size();
        if (m_cache) {
            m_cache->invalidateTabFromOffset(m_tabId, oldSize);
        }
        auto newSizeRes = m_res->byteSource->refreshSize();
        if (qlogg::core::isOk(newSizeRes)) {
            m_fileSizeBytes = static_cast<qint64>(std::get<std::uint64_t>(newSizeRes));
            m_fileSizeText = formatFileSize(static_cast<std::uint64_t>(m_fileSizeBytes));
            emit fileInfoChanged();
        }
        startIndexing(false, false);
        startTailScan();
        break;
    }
    case qlogg::core::WatchEventKind::Truncated: {
        cancelActiveWorkers();
        ++m_generation;
        if (m_cache) {
            m_cache->clearTab(m_tabId);
        }
        static_cast<void>(m_res->byteSource->refreshSize());
        m_fileSizeBytes = static_cast<qint64>(m_res->byteSource->size());
        m_fileSizeText = formatFileSize(static_cast<std::uint64_t>(m_fileSizeBytes));
        if (m_res->marks) {
            m_res->marks->pruneBeyond(0);
            emit bookmarksChanged();
        }
        emit fileInfoChanged();
        startIndexing(true, m_hasActiveSearchQuery);
        break;
    }
    case qlogg::core::WatchEventKind::Rotated: {
        cancelActiveWorkers();
        ++m_generation;
        qlogg::core::Result<> reopenRes = std::monostate{};
        if (m_res->folderPortalDirFd.isValid() && !m_res->folderPortalBasename.empty()) {
            reopenRes = m_res->byteSource->reopenFromDirectory(m_res->folderPortalDirFd.get(),
                                                               m_res->folderPortalBasename.c_str());
        } else {
            reopenRes = m_res->byteSource->reopenHostPath();
        }
        if (!qlogg::core::isOk(reopenRes)) {
            const auto& err = qlogg::core::getError(reopenRes);
            setBanner(
                QStringLiteral("warn"),
                tr("Log rotated but reopen failed: %1").arg(QString::fromStdString(err.message)),
                {}, true);
            return;
        }
        if (m_cache) {
            m_cache->clearTab(m_tabId);
        }
        m_fileSizeBytes = static_cast<qint64>(m_res->byteSource->size());
        m_fileSizeText = formatFileSize(static_cast<std::uint64_t>(m_fileSizeBytes));
        if (m_res->marks) {
            m_res->marks->clear();
            emit bookmarksChanged();
        }
        reclassifyLineEnding();
        emit fileInfoChanged();
        startIndexing(true, m_hasActiveSearchQuery);
        break;
    }
    case qlogg::core::WatchEventKind::Deleted:
        setBanner(QStringLiteral("warn"), tr("Source file was deleted or moved on disk"), {}, true);
        break;
    case qlogg::core::WatchEventKind::WatchFallbackActivated:
        setBanner(
            QStringLiteral("info"),
            tr("inotify watch limit reached; switched to %1 ms polling.").arg(m_pollIntervalMs), {},
            true);
        break;
    }
}

void LogTabController::cancelActiveWorkers() {
    if (!m_res) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_res->stopMutex);
    m_res->indexStop.request_stop();
    m_res->searchStop.request_stop();
    if (m_res->searchCoordinator) {
        m_res->searchCoordinator->cancel();
    }
}

void LogTabController::setFollowTail(bool follow) {
    if (m_followTail == follow) {
        return;
    }
    m_followTail = follow;
    if (m_res && m_res->watcher) {
        m_res->watcher->setFollowTail(follow);
    }
    emit followTailChanged();
    updateStatusTexts();
    emit statusChanged();
    if (m_followTail && m_totalLines > 0) {
        emit jumpRequested(m_totalLines - 1);
    }
}

void LogTabController::setEncodingOverride(const QString& encodingName) {
    setEncodingOverrideId(encodingFromString(encodingName));
}

void LogTabController::setEncodingOverrideId(qlogg::core::EncodingId encoding) {
    m_hasExplicitEncodingOverride = true;
    if (m_encoding == encoding) {
        return;
    }
    cancelActiveWorkers();
    m_encoding = encoding;
    reclassifyLineEnding();
    ++m_generation;
    emit encodingChanged();
    if (m_res && m_res->marks) {
        m_res->marks->pruneBeyond(m_totalLines);
        emit bookmarksChanged();
    }
    startIndexing(true, m_hasActiveSearchQuery);
}

void LogTabController::setDefaultFallbackEncoding(qlogg::core::EncodingId encoding) {
    m_fallbackEncoding = encoding;
}

void LogTabController::setWorkerThreadCount(std::size_t count) {
    m_workerThreads = count;
    if (m_res && m_res->searchCoordinator) {
        m_res->searchCoordinator->setWorkerThreadCount(count);
    }
}

void LogTabController::setPreferVectorscan(bool prefer) {
    m_preferVectorscan = prefer;
}

void LogTabController::setPollIntervalMs(int intervalMs) {
    m_pollIntervalMs = std::max(50, intervalMs);
    if (m_res && m_res->watcher) {
        m_res->watcher->setPollIntervalMs(m_pollIntervalMs);
    }
}

void LogTabController::setPerTabCacheMiB(int mib) {
    const int clamped = std::max(1, mib);
    if (m_perTabCacheMiB == clamped) {
        return;
    }
    m_perTabCacheMiB = clamped;
    updateStatusTexts();
    emit statusChanged();
}

void LogTabController::setStatFsFnForTesting(qlogg::core::StatFsFn statFsFn) {
    m_statFsFnForTesting = std::move(statFsFn);
}

void LogTabController::setWindowedFallbackIndicator(bool active) {
    if (m_windowedFallback == active) {
        return;
    }
    m_windowedFallback = active;
    updateStatusTexts();
    emit statusChanged();
}

void LogTabController::setActiveTab(bool active) {
    if (m_isActiveTab == active) {
        return;
    }
    m_isActiveTab = active;
    if (m_cache && active) {
        m_cache->setActiveTab(m_tabId);
    }
    emit activeChanged(active);
}

void LogTabController::jumpToLine(qint64 oneBasedLine) {
    if (m_totalLines <= 0) {
        return;
    }
    const qint64 zeroBased = std::clamp<qint64>(oneBasedLine - 1, 0, m_totalLines - 1);
    setCursorLine(zeroBased);
    emit jumpRequested(zeroBased);
}

QVariantList LogTabController::bookmarks() const {
    QVariantList list;
    if (!m_res || !m_res->marks) {
        return list;
    }
    const auto all = m_res->marks->all();
    list.reserve(static_cast<qsizetype>(all.size()));
    for (const auto line : all) {
        list.append(static_cast<double>(line));
    }
    return list;
}

void LogTabController::toggleBookmark(qint64 zeroBasedLine) {
    if (!m_res || !m_res->marks || zeroBasedLine < 0) {
        return;
    }
    m_res->marks->toggle(zeroBasedLine);
    emit bookmarksChanged();
}

void LogTabController::nextBookmark() {
    if (!m_res || !m_res->marks) {
        return;
    }
    auto target = m_res->marks->nextAfter(m_cursorLine);
    if (!target.has_value()) {
        target = m_res->marks->nextAfter(-1);
    }
    if (target.has_value()) {
        setCursorLine(*target);
        emit jumpRequested(*target);
    }
}

void LogTabController::prevBookmark() {
    if (!m_res || !m_res->marks) {
        return;
    }
    auto target = m_res->marks->prevBefore(m_cursorLine);
    if (!target.has_value()) {
        const auto all = m_res->marks->all();
        if (!all.empty()) {
            target = all.back();
        }
    }
    if (target.has_value()) {
        setCursorLine(*target);
        emit jumpRequested(*target);
    }
}

void LogTabController::removeBookmark(qint64 zeroBasedLine) {
    if (!m_res || !m_res->marks) {
        return;
    }
    if (m_res->marks->contains(zeroBasedLine)) {
        m_res->marks->toggle(zeroBasedLine);
        emit bookmarksChanged();
    }
}

void LogTabController::clearBookmarks() {
    if (!m_res || !m_res->marks) {
        return;
    }
    m_res->marks->clear();
    emit bookmarksChanged();
}

void LogTabController::setCursorLine(qint64 line) {
    const qint64 clamped = std::max<qint64>(0, line);
    if (m_cursorLine == clamped) {
        return;
    }
    m_cursorLine = clamped;
    emit cursorLineChanged();
}

void LogTabController::setTopLine(qint64 line) {
    const qint64 clamped = std::max<qint64>(0, line);
    if (m_topLine == clamped) {
        return;
    }
    m_topLine = clamped;
    emit topLineChanged();
}

void LogTabController::setLeftColumn(int col) {
    const int clamped = std::max(0, col);
    if (m_leftColumn == clamped) {
        return;
    }
    m_leftColumn = clamped;
    emit leftColumnChanged();
}

void LogTabController::setWrapLines(bool wrap) {
    if (m_wrapLines == wrap) {
        return;
    }
    m_wrapLines = wrap;
    emit wrapLinesChanged();
}

void LogTabController::setShowGutter(bool show) {
    if (m_showGutter == show) {
        return;
    }
    m_showGutter = show;
    emit showGutterChanged();
}

void LogTabController::setSplitRatio(double ratio) {
    const double clamped = std::clamp(ratio, 0.15, 0.85);
    if (qFuzzyCompare(m_splitRatio, clamped)) {
        return;
    }
    m_splitRatio = clamped;
    emit splitRatioChanged();
}

void LogTabController::dismissBanner() {
    m_bannerMessage.clear();
    m_bannerActionText.clear();
    m_bannerIsPortalAction = false;
    emit bannerChanged();
}

void LogTabController::handleBannerAction() {
    if (m_bannerIsPortalAction) {
        emit folderPortalDialogRequested();
    }
}

void LogTabController::requestParentFolderPortalAccess(const QUrl& folderUrl) {
    const QString folderPath =
        folderUrl.isLocalFile() ? folderUrl.toLocalFile() : folderUrl.toString();
    if (folderPath.isEmpty()) {
        return;
    }
    const std::string basename = QFileInfo(m_filePath).fileName().toStdString();
    if (basename.empty()) {
        setBanner(QStringLiteral("warn"), tr("Could not determine file name for folder watch."), {},
                  true);
        return;
    }

    const int rawDirFd =
        ::open(folderPath.toLocal8Bit().constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (rawDirFd < 0) {
        setBanner(QStringLiteral("error"), tr("Failed to open selected folder."), {}, true);
        return;
    }
    qlogg::core::UniqueFd dirFd(rawDirFd);

    struct stat st = {};
    if (::fstatat(dirFd.get(), basename.c_str(), &st, 0) != 0 || !S_ISREG(st.st_mode)) {
        setBanner(QStringLiteral("warn"),
                  tr("Selected folder does not contain regular file '%1'.")
                      .arg(QString::fromStdString(basename)),
                  {}, true);
        return;
    }

    m_pendingPortalDirFd = std::move(dirFd);
    m_pendingPortalBasename = basename;
    m_pendingPortalDisplayPath = folderPath + QLatin1Char('/') + QString::fromStdString(basename);
    emit portalConfirmDialogRequested(m_pendingPortalDisplayPath);
}

void LogTabController::confirmParentFolderPortalAccess() {
    if (!m_pendingPortalDirFd.isValid() || !m_res || !m_res->watcher) {
        return;
    }
    m_res->folderPortalDirFd = std::move(m_pendingPortalDirFd);
    m_res->folderPortalBasename = std::move(m_pendingPortalBasename);
    m_res->watcher->switchToDirectoryPortal(m_res->folderPortalDirFd.get(),
                                            m_res->folderPortalBasename);
    m_pendingPortalDisplayPath.clear();
    dismissBanner();
}

void LogTabController::cancelParentFolderPortalAccess() {
    m_pendingPortalDirFd.reset();
    m_pendingPortalBasename.clear();
    m_pendingPortalDisplayPath.clear();
}

void LogTabController::runSearch() {
    if (!m_res || !m_res->searchCoordinator) {
        return;
    }
    if (m_search.pattern().isEmpty()) {
        m_hasActiveSearchQuery = false;
        m_publishedSearchRevision = ++m_searchRevision;
        m_search.setErrorMessage({});
        {
            std::lock_guard<std::mutex> lock(m_snapshotMutex);
            m_latestMatchSet.reset();
        }
        m_search.updateResults(0, 0, 0, 0.0);
        emit matchSetUpdated();
        updateStatusTexts();
        emit statusChanged();
        return;
    }

    const auto snap = latestSnapshot();
    if (!snap) {
        m_hasActiveSearchQuery = true;
        return;
    }

    m_hasActiveSearchQuery = true;
    const std::uint64_t searchRev = ++m_searchRevision;
    m_search.setErrorMessage({});
    m_search.setSearching(true);

    std::stop_source stopSource;
    {
        std::lock_guard<std::mutex> lock(m_res->stopMutex);
        m_res->searchStop.request_stop();
        m_res->searchStop = stopSource;
    }
    m_res->searchCoordinator->cancel();

    const auto query = m_search.buildQuery(m_preferVectorscan);
    const auto lineEnding = m_lineEnding;
    const auto gen = m_generation;
    auto res = m_res;
    QPointer<LogTabController> guard(this);

    std::thread([guard, res, snap, query, lineEnding, gen, searchRev,
                 stopToken = stopSource.get_token()]() {
        auto progressFn = [guard, gen,
                           searchRev](const std::shared_ptr<const qlogg::core::MatchSet>& ms) {
            if (!guard || !ms || ms->generation != gen) {
                return;
            }
            QMetaObject::invokeMethod(
                guard,
                [guard, ms, gen, searchRev]() {
                    if (!guard || guard->m_generation != gen ||
                        searchRev != guard->m_searchRevision) {
                        return;
                    }
                    {
                        std::lock_guard<std::mutex> lock(guard->m_snapshotMutex);
                        guard->m_latestMatchSet = ms;
                    }
                    guard->m_publishedSearchRevision = searchRev;
                    const bool inv = guard->m_search.invertMatch();
                    guard->m_search.updateResults(ms->totalMatches(inv), ms->indeterminateCount,
                                                  ms->oversizedSkippedCount,
                                                  static_cast<double>(ms->elapsedMs));
                    guard->m_search.updateEngineState(ms->activeEngine, ms->fallback);
                    emit guard->matchSetUpdated();
                    guard->updateStatusTexts();
                    emit guard->statusChanged();
                },
                Qt::QueuedConnection);
        };

        auto planRes =
            res->searchCoordinator->startSearch(*snap, query, lineEnding, progressFn, stopToken);
        const auto finalMs = res->searchCoordinator->latestMatchSet();
        if (!guard || res->closed.load()) {
            return;
        }
        QMetaObject::invokeMethod(
            guard,
            [guard, planRes, finalMs, gen, searchRev]() {
                if (!guard || guard->m_generation != gen || searchRev != guard->m_searchRevision) {
                    return;
                }
                guard->m_search.setSearching(false);
                if (!qlogg::core::isOk(planRes)) {
                    const auto& err = qlogg::core::getError(planRes);
                    if (err.code != qlogg::core::ErrorCode::Cancelled) {
                        guard->m_search.setErrorMessage(QString::fromStdString(err.message));
                    }
                    return;
                }
                const auto& plan = std::get<qlogg::core::CompiledSearchPlan>(planRes);
                guard->m_search.updateEngineState(plan.activeEngine, plan.fallback);
                if (finalMs) {
                    {
                        std::lock_guard<std::mutex> lock(guard->m_snapshotMutex);
                        guard->m_latestMatchSet = finalMs;
                    }
                    guard->m_publishedSearchRevision = searchRev;
                    const bool inv = guard->m_search.invertMatch();
                    guard->m_search.updateResults(
                        finalMs->totalMatches(inv), finalMs->indeterminateCount,
                        finalMs->oversizedSkippedCount, static_cast<double>(finalMs->elapsedMs));
                    emit guard->matchSetUpdated();
                }
                guard->checkDecoderFallbackBanner();
                guard->updateStatusTexts();
                emit guard->statusChanged();
            },
            Qt::QueuedConnection);
    }).detach();
}

void LogTabController::cancelSearch() {
    if (!m_res) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_res->stopMutex);
        m_res->searchStop.request_stop();
    }
    if (m_res->searchCoordinator) {
        m_res->searchCoordinator->cancel();
    }
    m_search.setSearching(false);
}

void LogTabController::jumpToNextMatch() {
    const auto ms = latestMatchSet();
    if (!ms) {
        return;
    }
    const bool inv = m_search.invertMatch();
    const auto total = ms->totalMatches(inv);
    if (total <= 0) {
        return;
    }
    const auto currentRow = ms->displayRowForLine(m_cursorLine, inv);
    qlogg::core::LineNumber targetRow = 0;
    if (currentRow.has_value()) {
        targetRow = (*currentRow + 1) % total;
    } else {
        // Binary search first match strictly after cursorLine
        qlogg::core::LineNumber lo = 0;
        qlogg::core::LineNumber hi = total;
        while (lo < hi) {
            const qlogg::core::LineNumber mid = lo + (hi - lo) / 2;
            const auto line = ms->lineAtDisplayRow(mid, inv);
            if (line.has_value() && *line <= m_cursorLine) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        targetRow = (lo < total) ? lo : 0;
    }
    if (const auto line = ms->lineAtDisplayRow(targetRow, inv)) {
        setCursorLine(*line);
        emit jumpRequested(*line);
    }
}

void LogTabController::jumpToPrevMatch() {
    const auto ms = latestMatchSet();
    if (!ms) {
        return;
    }
    const bool inv = m_search.invertMatch();
    const auto total = ms->totalMatches(inv);
    if (total <= 0) {
        return;
    }
    const auto currentRow = ms->displayRowForLine(m_cursorLine, inv);
    qlogg::core::LineNumber targetRow = total - 1;
    if (currentRow.has_value()) {
        targetRow = (*currentRow == 0) ? (total - 1) : (*currentRow - 1);
    } else {
        qlogg::core::LineNumber lo = 0;
        qlogg::core::LineNumber hi = total;
        while (lo < hi) {
            const qlogg::core::LineNumber mid = lo + (hi - lo) / 2;
            const auto line = ms->lineAtDisplayRow(mid, inv);
            if (line.has_value() && *line < m_cursorLine) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        targetRow = (lo == 0) ? (total - 1) : (lo - 1);
    }
    if (const auto line = ms->lineAtDisplayRow(targetRow, inv)) {
        setCursorLine(*line);
        emit jumpRequested(*line);
    }
}

void LogTabController::exportMatchesToPath(const QString& destPath) {
    if (!m_res || !m_res->searchCoordinator) {
        return;
    }
    auto res = m_res;
    const bool inv = m_search.invertMatch();
    QPointer<LogTabController> guard(this);
    std::thread([guard, res, destPath, inv]() {
        std::stop_source ss;
        auto exportRes = res->searchCoordinator->exportMatches(
            std::filesystem::path(destPath.toStdString()), inv, ss.get_token());
        if (!guard) {
            return;
        }
        if (!qlogg::core::isOk(exportRes)) {
            const QString msg = QString::fromStdString(qlogg::core::getError(exportRes).message);
            QMetaObject::invokeMethod(
                guard,
                [guard, msg]() {
                    if (guard) {
                        guard->m_search.setErrorMessage(tr("Export failed: %1").arg(msg));
                    }
                },
                Qt::QueuedConnection);
        }
    }).detach();
}

void LogTabController::onInvertMatchToggled() {
    const auto ms = latestMatchSet();
    if (!ms) {
        return;
    }
    const bool inv = m_search.invertMatch();
    m_search.updateResults(ms->totalMatches(inv), ms->indeterminateCount, ms->oversizedSkippedCount,
                           static_cast<double>(ms->elapsedMs));
    if (inv && ms->indeterminateCount > 0) {
        setBanner(
            QStringLiteral("warn"),
            tr("%1 indeterminate lines excluded from NOT results.").arg(ms->indeterminateCount), {},
            true);
    }
    emit matchSetUpdated();
    updateStatusTexts();
    emit statusChanged();
}

std::shared_ptr<const qlogg::core::DocumentSnapshot> LogTabController::latestSnapshot() const {
    std::lock_guard<std::mutex> lock(m_snapshotMutex);
    return m_latestSnapshot;
}

std::shared_ptr<const qlogg::core::MatchSet> LogTabController::latestMatchSet() const {
    std::lock_guard<std::mutex> lock(m_snapshotMutex);
    return m_latestMatchSet;
}

std::shared_ptr<const qlogg::core::ISearchBackend> LogTabController::activeSearchBackend() const {
    if (!m_hasActiveSearchQuery || !m_res || !m_res->searchCoordinator) {
        return nullptr;
    }
    return m_res->searchCoordinator->activeBackend();
}

std::shared_ptr<qlogg::core::IByteSource> LogTabController::byteSource() const {
    return m_res ? m_res->byteSource : nullptr;
}

std::shared_ptr<qlogg::core::LineIndexer> LogTabController::lineIndexer() const {
    return m_res ? m_res->indexer : nullptr;
}

std::shared_ptr<qlogg::core::LineMarks> LogTabController::lineMarks() const {
    return m_res ? m_res->marks : nullptr;
}

std::shared_ptr<const qlogg::core::ITextDecoder> LogTabController::textDecoder() const {
    return m_res ? m_res->decoder : nullptr;
}

void LogTabController::setBanner(const QString& severity, const QString& message,
                                 const QString& actionText, bool dismissible, bool isPortalAction) {
    m_bannerSeverity = severity;
    m_bannerMessage = message;
    m_bannerActionText = actionText;
    m_bannerDismissible = dismissible;
    m_bannerIsPortalAction = isPortalAction;
    emit bannerChanged();
}

void LogTabController::updateStatusTexts() {
    QStringList warnings;
    if (m_windowedFallback) {
        warnings.append(QStringLiteral("Win"));
    }
    if (m_search.limitExceededCount() > 0) {
        warnings.append(QStringLiteral("Lim:%1").arg(m_search.limitExceededCount()));
    }
    if (m_search.oversizedLinesSkipped() > 0) {
        warnings.append(QStringLiteral("Skip:%1").arg(m_search.oversizedLinesSkipped()));
    }
    m_warningStatusText = warnings.join(QLatin1Char(' '));

    if (m_followTail) {
        m_tailCacheStatusText = tr("LIVE");
    } else if (m_isIndexing) {
        m_tailCacheStatusText = tr("Idx…");
    } else {
        m_tailCacheStatusText = QStringLiteral("%1 MiB").arg(m_perTabCacheMiB);
    }
}

QString LogTabController::encodingToString(qlogg::core::EncodingId encoding) {
    using qlogg::core::EncodingId;
    switch (encoding) {
    case EncodingId::Utf8:
        return QStringLiteral("UTF-8");
    case EncodingId::Utf16Le:
        return QStringLiteral("UTF-16LE");
    case EncodingId::Utf16Be:
        return QStringLiteral("UTF-16BE");
    case EncodingId::Utf32Le:
        return QStringLiteral("UTF-32LE");
    case EncodingId::Utf32Be:
        return QStringLiteral("UTF-32BE");
    case EncodingId::Iso8859_1:
        return QStringLiteral("ISO-8859-1");
    case EncodingId::Windows1252:
        return QStringLiteral("windows-1252");
    case EncodingId::ShiftJis:
        return QStringLiteral("Shift_JIS");
    case EncodingId::Gb18030:
        return QStringLiteral("GB18030");
    case EncodingId::EucKr:
        return QStringLiteral("EUC-KR");
    }
    return QStringLiteral("UTF-8");
}

qlogg::core::EncodingId LogTabController::encodingFromString(const QString& name) {
    using qlogg::core::EncodingId;
    const QString lower = name.trimmed().toLower();
    if (lower == QLatin1String("utf-16le")) {
        return EncodingId::Utf16Le;
    }
    if (lower == QLatin1String("utf-16be")) {
        return EncodingId::Utf16Be;
    }
    if (lower == QLatin1String("utf-32le")) {
        return EncodingId::Utf32Le;
    }
    if (lower == QLatin1String("utf-32be")) {
        return EncodingId::Utf32Be;
    }
    if (lower == QLatin1String("iso-8859-1")) {
        return EncodingId::Iso8859_1;
    }
    if (lower == QLatin1String("windows-1252")) {
        return EncodingId::Windows1252;
    }
    if (lower == QLatin1String("shift_jis")) {
        return EncodingId::ShiftJis;
    }
    if (lower == QLatin1String("gb18030")) {
        return EncodingId::Gb18030;
    }
    if (lower == QLatin1String("euc-kr")) {
        return EncodingId::EucKr;
    }
    return EncodingId::Utf8;
}

QString LogTabController::formatFileSize(std::uint64_t bytes) {
    constexpr double kKiB = 1024.0;
    constexpr double kMiB = kKiB * 1024.0;
    constexpr double kGiB = kMiB * 1024.0;
    const auto d = static_cast<double>(bytes);
    if (d >= kGiB) {
        return QStringLiteral("%1 GiB").arg(d / kGiB, 0, 'f', 2);
    }
    if (d >= kMiB) {
        return QStringLiteral("%1 MiB").arg(d / kMiB, 0, 'f', 1);
    }
    if (d >= kKiB) {
        return QStringLiteral("%1 KiB").arg(d / kKiB, 0, 'f', 1);
    }
    return QStringLiteral("%1 B").arg(bytes);
}

} // namespace qlogg::app
