// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/DocumentSnapshot.h"
#include "qlogg/core/IByteSource.h"
#include "qlogg/core/ISearchBackend.h"
#include "qlogg/core/ITextDecoder.h"
#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/MatchSet.h"
#include "qlogg/core/Types.h"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>

namespace qlogg::core {

struct SearchCoordinatorOptions {
    // 0 selects auto-sized worker count: clamp(hw > 2 ? hw - 2 : 1, 1, 12).
    std::size_t workerThreads = 0;
    // Defaults to AsciiUtf8Utf16Decoder when null.
    std::shared_ptr<const ITextDecoder> decoder;
    // Checkpoint-aligned Stage 1 slice target (4 MiB).
    std::size_t sliceTargetBytes = 4ULL * 1024ULL * 1024ULL;
    // Coalesced snapshot publishing cadence (40 ms = 25 Hz, within 15-30 Hz target).
    std::chrono::milliseconds progressInterval{40};
};

// Parallel Stage 1 search planner over checkpoint-aligned 4 MiB slices using the tab's shared
// sequential read fd.
// - Lines sized 4 MiB < len <= 16 MiB are read into a transient per-line buffer (freed after scan)
//   and evaluated via Pcre2SearchBackend.
// - Lines > 16 MiB are skipped directly from offsets without copying and recorded into
//   excludedBuckets (oversizedSkippedCount).
// - Valid native UTF-8 blocks scan zero-copy; invalid UTF-8 blocks are sanitized to U+FFFD.
// - Non-UTF-8 slices decode via ITextDecoder::decodeChunkToUtf8(..., nullptr) (no offset maps).
// - Publishes contiguous-watermark MatchSet snapshots at 15-30 Hz.
class SearchCoordinator {
public:
    using ProgressFn = std::function<void(const std::shared_ptr<const MatchSet>&)>;

    SearchCoordinator(IByteSource& source, const LineIndexer& indexer,
                      SearchCoordinatorOptions options = {});
    ~SearchCoordinator();

    SearchCoordinator(const SearchCoordinator&) = delete;
    SearchCoordinator& operator=(const SearchCoordinator&) = delete;
    SearchCoordinator(SearchCoordinator&&) = delete;
    SearchCoordinator& operator=(SearchCoordinator&&) = delete;

    [[nodiscard]] static std::size_t defaultWorkerThreadCount() noexcept;
    [[nodiscard]] std::size_t workerThreadCount() const noexcept;
    void setWorkerThreadCount(std::size_t count) noexcept;
    void setDecoder(std::shared_ptr<const ITextDecoder> decoder);

    // Executes a full Stage 1 search synchronously across workerThreads threads, invoking
    // onProgress at progressInterval and returning the compiled plan (or ErrorCode::InvalidRegex
    // / ErrorCode::Cancelled / I/O error).
    Result<CompiledSearchPlan> startSearch(const DocumentSnapshot& snapshot,
                                           const SearchQuery& query, LineEndingMode lineEnding,
                                           ProgressFn onProgress, std::stop_token stopToken);

    // Runs a serialized incremental scan of newly completed trailing lines [fromLine, totalLines)
    // under the same ContentGeneration.
    Result<> appendTailScan(const DocumentSnapshot& snapshot, LineNumber fromLine,
                            std::stop_token stopToken);

    // Requests cooperative cancellation of any active search or tail scan.
    void cancel() noexcept;

    [[nodiscard]] std::shared_ptr<const MatchSet> latestMatchSet() const;
    [[nodiscard]] std::shared_ptr<const ISearchBackend> activeBackend() const;

    // Exports matching (or non-matching, non-excluded when invertMatch == true) lines atomically
    // via a temp file + rename in destPath's parent directory.
    Result<> exportMatches(const std::filesystem::path& destPath, bool invertMatch,
                           std::stop_token stopToken) const;

private:
    struct WorkSlice {
        std::size_t sliceIndex = 0;
        LineNumber startLine = 0;
        LineNumber endLine = 0;
        ByteOffset startByte = 0;
        ByteOffset endByte = 0;
        bool singleCheckpointOversized = false;
    };

    std::vector<WorkSlice> buildSlices(const DocumentSnapshot& snapshot) const;

    Result<MatchSetBuilder::SliceResult>
    scanSlice(const DocumentSnapshot& snapshot, const WorkSlice& slice,
              const ISearchBackend& backend, const ITextDecoder& decoder,
              std::vector<std::byte>& rawBuffer, std::string& decodedUtf8,
              std::vector<std::uint32_t>& lineStarts, std::stop_token stopToken) const;

    Result<MatchSetBuilder::SliceResult> scanOversizedCheckpointSlice(
        const DocumentSnapshot& snapshot, const WorkSlice& slice, const ISearchBackend& backend,
        const ITextDecoder& decoder, std::vector<std::byte>& rawBuffer, std::string& decodedUtf8,
        std::vector<std::uint32_t>& lineStarts, std::stop_token stopToken) const;

    IByteSource& source_;
    const LineIndexer& indexer_;
    std::size_t workerThreads_ = 1;
    std::size_t sliceTargetBytes_ = 4ULL * 1024ULL * 1024ULL;
    std::chrono::milliseconds progressInterval_{40};

    mutable std::mutex configMutex_;
    std::shared_ptr<const ITextDecoder> decoder_;

    // Serializes startSearch() and appendTailScan() execution.
    std::mutex scanMutex_;
    std::mutex cancelMutex_;
    std::stop_source activeCancelSource_{std::nostopstate};

    mutable std::mutex stateMutex_;
    std::shared_ptr<const MatchSet> latestMatchSet_;
    std::shared_ptr<const ISearchBackend> activeBackend_;
    std::shared_ptr<const DocumentSnapshot> latestSnapshot_;
    ProgressFn latestProgressFn_;
};

} // namespace qlogg::core
