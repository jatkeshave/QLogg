// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <roaring/roaring.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace qlogg::core {

using RoaringBitmapPtr = std::shared_ptr<const roaring_bitmap_t>;

struct RoaringBitmapDeleter {
    void operator()(roaring_bitmap_t* bitmap) const noexcept {
        if (bitmap != nullptr) {
            roaring_bitmap_free(bitmap);
        }
    }
};

using RoaringUniquePtr = std::unique_ptr<roaring_bitmap_t, RoaringBitmapDeleter>;

// Wraps a newly allocated CRoaring bitmap with an RAII deleter calling roaring_bitmap_free().
[[nodiscard]] RoaringBitmapPtr wrapRoaringBitmap(roaring_bitmap_t* bitmap);

// Immutable copy-on-write segmented CRoaring match set.
// - Each bucket covers kBucketLines (65,536) lines; empty buckets are nullptr.
// - buckets holds positive matches; excludedBuckets holds the disjoint union of PCRE2
//   limit-exceeded lines and > 16 MiB oversized skipped lines.
// - Both positive and inverted (NOT) queries are clamped to [0, scannedLineCount),
//   where scannedLineCount is the contiguous completed watermark.
class MatchSet {
public:
    ContentGeneration generation = 0;
    SnapshotEpoch epoch = 0;
    LineNumber scannedLineCount = 0;
    LineNumber indeterminateCount = 0;
    LineNumber oversizedSkippedCount = 0;
    SearchEngineKind activeEngine = SearchEngineKind::Pcre2Jit;
    FallbackReason fallback = FallbackReason::None;
    std::uint64_t elapsedMs = 0;

    std::vector<RoaringBitmapPtr> buckets;
    std::vector<RoaringBitmapPtr> excludedBuckets;

    // Exclusive cumulative prefix counts of length (B + 1), B = ceil(scannedLineCount / 65536).
    std::vector<LineNumber> matchPrefixCounts;
    std::vector<LineNumber> excludedPrefixCounts;

    [[nodiscard]] LineNumber totalMatches(bool inverted) const noexcept;
    [[nodiscard]] std::optional<LineNumber> lineAtDisplayRow(LineNumber row,
                                                             bool inverted) const noexcept;
    [[nodiscard]] std::optional<LineNumber> displayRowForLine(LineNumber line,
                                                              bool inverted) const noexcept;
    [[nodiscard]] bool isMatched(LineNumber line) const noexcept;
    [[nodiscard]] bool isExcluded(LineNumber line) const noexcept;

    // Writes normalized [0.0f, 1.0f] density heights using log1p(hits) / log1p(maxHits).
    // Zero-fills outHeights when maxHits == 0 or scannedLineCount <= 0.
    void populateOverviewBins(std::size_t bins, bool inverted,
                              std::span<float> outHeights) const noexcept;

private:
    [[nodiscard]] LineNumber nonMatchPrefix(std::size_t bucketIndex) const noexcept;
    [[nodiscard]] std::uint64_t countRangePositive(std::uint64_t startLine,
                                                   std::uint64_t endLine) const noexcept;
    [[nodiscard]] std::uint64_t countRangeExcluded(std::uint64_t startLine,
                                                   std::uint64_t endLine) const noexcept;
    [[nodiscard]] std::uint64_t countRange(std::uint64_t startLine, std::uint64_t endLine,
                                           bool inverted) const noexcept;
};

// Buffers out-of-order finished worker slices (bounded by maxBufferedSlices = workerThreads)
// and advances scannedLineCount strictly to the contiguous completed watermark.
// Clones only modified buckets during 15-30 Hz copy-on-write snapshot publication.
class MatchSetBuilder {
public:
    struct SliceResult {
        std::size_t sliceIndex = 0;
        LineNumber startLine = 0;
        LineNumber endLine = 0;
        std::vector<LineNumber> matchedLines;
        std::vector<LineNumber> indeterminateLines;
        std::vector<LineNumber> oversizedLines;
    };

    MatchSetBuilder(ContentGeneration generation, SnapshotEpoch epoch,
                    std::size_t maxBufferedSlices,
                    SearchEngineKind activeEngine = SearchEngineKind::Pcre2Jit,
                    FallbackReason fallback = FallbackReason::None);

    // Initializes a copy-on-write tail-scan builder starting from base.scannedLineCount.
    MatchSetBuilder(const MatchSet& base, SnapshotEpoch newEpoch, std::size_t maxBufferedSlices);

    void setPlan(SearchEngineKind activeEngine, FallbackReason fallback) noexcept;

    // Returns true if the builder can accept more out-of-order slices without exceeding
    // maxBufferedSlices, or if sliceIndex is the next contiguous slice.
    [[nodiscard]] bool canBufferSlice(std::size_t sliceIndex) const noexcept;

    // Submits a completed slice. Returns false if the slice is duplicate, already committed,
    // or invalid (endLine < startLine or startLine < 0).
    bool submitSlice(SliceResult slice);

    [[nodiscard]] LineNumber scannedLineCount() const noexcept {
        return watermarkLine_;
    }

    [[nodiscard]] std::size_t bufferedSliceCount() const noexcept {
        return pendingSlices_.size();
    }

    [[nodiscard]] std::size_t maxBufferedSlices() const noexcept {
        return maxBufferedSlices_;
    }

    [[nodiscard]] std::shared_ptr<const MatchSet> buildSnapshot(std::uint64_t elapsedMs = 0) const;

private:
    void ensureBucketCapacity(std::size_t bucketIndex);
    roaring_bitmap_t* ensureMutableMatchBucket(std::size_t bucketIndex);
    roaring_bitmap_t* ensureMutableExcludedBucket(std::size_t bucketIndex);
    void applySlice(const SliceResult& slice);
    void drainContiguous();

    ContentGeneration generation_ = 0;
    SnapshotEpoch epoch_ = 0;
    SearchEngineKind activeEngine_ = SearchEngineKind::Pcre2Jit;
    FallbackReason fallback_ = FallbackReason::None;
    std::size_t maxBufferedSlices_ = 1;

    std::size_t nextSliceIndex_ = 0;
    LineNumber watermarkLine_ = 0;
    LineNumber indeterminateCount_ = 0;
    LineNumber oversizedSkippedCount_ = 0;

    // Mutable working bitmaps for buckets modified by this builder; immutableSnapshots_ caches
    // shared_ptr<const roaring_bitmap_t> for unmodified buckets.
    mutable std::vector<RoaringBitmapPtr> immutableMatchBuckets_;
    mutable std::vector<RoaringBitmapPtr> immutableExcludedBuckets_;
    std::vector<RoaringUniquePtr> mutableMatchBuckets_;
    std::vector<RoaringUniquePtr> mutableExcludedBuckets_;
    mutable std::vector<bool> matchBucketDirty_;
    mutable std::vector<bool> excludedBucketDirty_;
    std::vector<LineNumber> matchBucketCounts_;
    std::vector<LineNumber> excludedBucketCounts_;

    std::map<std::size_t, SliceResult> pendingSlices_;
};

} // namespace qlogg::core
