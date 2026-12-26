// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/MatchSet.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

namespace qlogg::core {

namespace {

[[nodiscard]] std::size_t bucketCountForLines(LineNumber lineCount) noexcept {
    if (lineCount <= 0) {
        return 0;
    }
    const std::uint64_t total = static_cast<std::uint64_t>(lineCount);
    return static_cast<std::size_t>((total + kBucketLines - 1ULL) / kBucketLines);
}

// Computes floor((a * b) / denom) without __int128 extensions.
[[nodiscard]] std::uint64_t mulDivFloor(std::uint64_t a, std::uint64_t b,
                                        std::uint64_t denom) noexcept {
    if (denom == 0ULL) {
        return 0ULL;
    }
    const std::uint64_t q1 = a / denom;
    const std::uint64_t r1 = a % denom;
    const std::uint64_t q2 = b / denom;
    const std::uint64_t r2 = b % denom;
    std::uint64_t result = (q1 * b) + (r1 * q2);
    if (r1 != 0ULL && r2 > (std::numeric_limits<std::uint64_t>::max() / r1)) {
        const double approx =
            (static_cast<double>(r1) * static_cast<double>(r2)) / static_cast<double>(denom);
        result += static_cast<std::uint64_t>(approx);
    } else {
        result += (r1 * r2) / denom;
    }
    return result;
}

[[nodiscard]] std::uint64_t countRangeInBuckets(const std::vector<RoaringBitmapPtr>& bucketVec,
                                                const std::vector<LineNumber>& prefixCounts,
                                                std::uint64_t startLine,
                                                std::uint64_t endLine) noexcept {
    if (endLine <= startLine || bucketVec.empty()) {
        return 0ULL;
    }
    const std::size_t firstBucket = static_cast<std::size_t>(startLine / kBucketLines);
    const std::size_t lastBucket = static_cast<std::size_t>((endLine - 1ULL) / kBucketLines);
    if (firstBucket >= bucketVec.size()) {
        return 0ULL;
    }
    const std::size_t clampedLast = std::min(lastBucket, bucketVec.size() - 1U);

    auto bucketRangeCount = [&](std::size_t b, std::uint32_t lo,
                                std::uint32_t hi) -> std::uint64_t {
        const roaring_bitmap_t* bmp = bucketVec[b].get();
        if (bmp == nullptr) {
            return 0ULL;
        }
        const std::uint64_t rankHi = roaring_bitmap_rank(bmp, hi);
        const std::uint64_t rankBeforeLo = (lo > 0U) ? roaring_bitmap_rank(bmp, lo - 1U) : 0ULL;
        return (rankHi >= rankBeforeLo) ? (rankHi - rankBeforeLo) : 0ULL;
    };

    const std::uint32_t firstOffset = static_cast<std::uint32_t>(startLine % kBucketLines);
    const std::uint32_t lastOffset =
        (lastBucket == clampedLast) ? static_cast<std::uint32_t>((endLine - 1ULL) % kBucketLines)
                                    : static_cast<std::uint32_t>(kBucketLines - 1ULL);

    if (firstBucket == clampedLast) {
        return bucketRangeCount(firstBucket, firstOffset, lastOffset);
    }

    std::uint64_t total =
        bucketRangeCount(firstBucket, firstOffset, static_cast<std::uint32_t>(kBucketLines - 1ULL));
    if (firstBucket + 1U < clampedLast && clampedLast < prefixCounts.size()) {
        const LineNumber midDiff = prefixCounts[clampedLast] - prefixCounts[firstBucket + 1U];
        if (midDiff > 0) {
            total += static_cast<std::uint64_t>(midDiff);
        }
    }
    total += bucketRangeCount(clampedLast, 0U, lastOffset);
    return total;
}

} // namespace

RoaringBitmapPtr wrapRoaringBitmap(roaring_bitmap_t* bitmap) {
    if (bitmap == nullptr) {
        return {};
    }
    return RoaringBitmapPtr(bitmap, [](const roaring_bitmap_t* ptr) noexcept {
        if (ptr != nullptr) {
            roaring_bitmap_free(const_cast<roaring_bitmap_t*>(ptr));
        }
    });
}

LineNumber MatchSet::nonMatchPrefix(std::size_t bucketIndex) const noexcept {
    const LineNumber matched =
        (bucketIndex < matchPrefixCounts.size()) ? matchPrefixCounts[bucketIndex] : 0;
    const LineNumber excluded =
        (bucketIndex < excludedPrefixCounts.size()) ? excludedPrefixCounts[bucketIndex] : 0;
    const LineNumber linesBefore =
        static_cast<LineNumber>(static_cast<std::uint64_t>(bucketIndex) * kBucketLines);
    const LineNumber nonMatch = linesBefore - matched - excluded;
    return nonMatch > 0 ? nonMatch : 0;
}

LineNumber MatchSet::totalMatches(bool inverted) const noexcept {
    if (scannedLineCount <= 0) {
        return 0;
    }
    const LineNumber matched = matchPrefixCounts.empty() ? 0 : matchPrefixCounts.back();
    if (!inverted) {
        return matched;
    }
    const LineNumber excluded = excludedPrefixCounts.empty() ? 0 : excludedPrefixCounts.back();
    const LineNumber nonMatch = scannedLineCount - matched - excluded;
    return nonMatch > 0 ? nonMatch : 0;
}

bool MatchSet::isMatched(LineNumber line) const noexcept {
    if (line < 0 || line >= scannedLineCount) {
        return false;
    }
    const std::size_t b = static_cast<std::size_t>(static_cast<std::uint64_t>(line) / kBucketLines);
    if (b >= buckets.size() || buckets[b] == nullptr) {
        return false;
    }
    const std::uint32_t offset =
        static_cast<std::uint32_t>(static_cast<std::uint64_t>(line) % kBucketLines);
    return roaring_bitmap_contains(buckets[b].get(), offset);
}

bool MatchSet::isExcluded(LineNumber line) const noexcept {
    if (line < 0 || line >= scannedLineCount) {
        return false;
    }
    const std::size_t b = static_cast<std::size_t>(static_cast<std::uint64_t>(line) / kBucketLines);
    if (b >= excludedBuckets.size() || excludedBuckets[b] == nullptr) {
        return false;
    }
    const std::uint32_t offset =
        static_cast<std::uint32_t>(static_cast<std::uint64_t>(line) % kBucketLines);
    return roaring_bitmap_contains(excludedBuckets[b].get(), offset);
}

std::optional<LineNumber> MatchSet::lineAtDisplayRow(LineNumber row, bool inverted) const noexcept {
    if (row < 0 || scannedLineCount <= 0) {
        return std::nullopt;
    }
    const LineNumber total = totalMatches(inverted);
    if (row >= total) {
        return std::nullopt;
    }
    const std::size_t numBuckets = buckets.size();
    if (numBuckets == 0) {
        return std::nullopt;
    }

    if (!inverted) {
        // Binary search matchPrefixCounts for the largest b with matchPrefixCounts[b] <= row.
        std::size_t lo = 0;
        std::size_t hi = numBuckets;
        while (lo + 1U < hi) {
            const std::size_t mid = lo + ((hi - lo) / 2U);
            if (matchPrefixCounts[mid] <= row) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        const roaring_bitmap_t* bmp = buckets[lo].get();
        if (bmp == nullptr) {
            return std::nullopt;
        }
        const std::uint32_t rankInBucket = static_cast<std::uint32_t>(row - matchPrefixCounts[lo]);
        std::uint32_t selectedOffset = 0;
        if (!roaring_bitmap_select(bmp, rankInBucket, &selectedOffset)) {
            return std::nullopt;
        }
        const LineNumber line = static_cast<LineNumber>(
            (static_cast<std::uint64_t>(lo) * kBucketLines) + selectedOffset);
        return (line < scannedLineCount) ? std::optional<LineNumber>(line) : std::nullopt;
    }

    // Inverted (NOT) lookup: binary search nonMatchPrefix(b) = (b * 65536) - matchPrefix - excl.
    std::size_t lo = 0;
    std::size_t hi = numBuckets;
    while (lo + 1U < hi) {
        const std::size_t mid = lo + ((hi - lo) / 2U);
        if (nonMatchPrefix(mid) <= row) {
            lo = mid;
        } else {
            hi = mid;
        }
    }

    const std::uint64_t bucketStart = static_cast<std::uint64_t>(lo) * kBucketLines;
    const std::uint64_t remaining = static_cast<std::uint64_t>(scannedLineCount) - bucketStart;
    const std::uint64_t bucketLen = std::min<std::uint64_t>(kBucketLines, remaining);
    if (bucketLen == 0ULL) {
        return std::nullopt;
    }

    const roaring_bitmap_t* matchBmp = buckets[lo].get();
    const roaring_bitmap_t* exclBmp =
        (lo < excludedBuckets.size()) ? excludedBuckets[lo].get() : nullptr;
    const std::uint64_t targetInBucket =
        static_cast<std::uint64_t>(row - nonMatchPrefix(lo)) + 1ULL;

    // 16-step binary search over (offset + 1) - rank(buckets[b]) - rank(excludedBuckets[b]).
    std::uint32_t offLo = 0U;
    std::uint32_t offHi = static_cast<std::uint32_t>(bucketLen - 1ULL);
    while (offLo < offHi) {
        const std::uint32_t mid = offLo + ((offHi - offLo) / 2U);
        const std::uint64_t matchRank =
            (matchBmp != nullptr) ? roaring_bitmap_rank(matchBmp, mid) : 0ULL;
        const std::uint64_t exclRank =
            (exclBmp != nullptr) ? roaring_bitmap_rank(exclBmp, mid) : 0ULL;
        const std::uint64_t nonMatchCount =
            (static_cast<std::uint64_t>(mid) + 1ULL) - matchRank - exclRank;
        if (nonMatchCount >= targetInBucket) {
            offHi = mid;
        } else {
            offLo = mid + 1U;
        }
    }
    return static_cast<LineNumber>(bucketStart + offLo);
}

std::optional<LineNumber> MatchSet::displayRowForLine(LineNumber line,
                                                      bool inverted) const noexcept {
    if (line < 0 || line >= scannedLineCount) {
        return std::nullopt;
    }
    const std::size_t b = static_cast<std::size_t>(static_cast<std::uint64_t>(line) / kBucketLines);
    const std::uint32_t offset =
        static_cast<std::uint32_t>(static_cast<std::uint64_t>(line) % kBucketLines);
    if (b >= buckets.size()) {
        return std::nullopt;
    }
    const roaring_bitmap_t* matchBmp = buckets[b].get();
    const roaring_bitmap_t* exclBmp =
        (b < excludedBuckets.size()) ? excludedBuckets[b].get() : nullptr;

    if (!inverted) {
        if (matchBmp == nullptr || !roaring_bitmap_contains(matchBmp, offset)) {
            return std::nullopt;
        }
        const std::uint64_t rank = roaring_bitmap_rank(matchBmp, offset);
        if (rank == 0ULL) {
            return std::nullopt;
        }
        return matchPrefixCounts[b] + static_cast<LineNumber>(rank - 1ULL);
    }

    if ((matchBmp != nullptr && roaring_bitmap_contains(matchBmp, offset)) ||
        (exclBmp != nullptr && roaring_bitmap_contains(exclBmp, offset))) {
        return std::nullopt;
    }
    const std::uint64_t matchRank =
        (matchBmp != nullptr) ? roaring_bitmap_rank(matchBmp, offset) : 0ULL;
    const std::uint64_t exclRank =
        (exclBmp != nullptr) ? roaring_bitmap_rank(exclBmp, offset) : 0ULL;
    const std::uint64_t nonMatchRank =
        (static_cast<std::uint64_t>(offset) + 1ULL) - matchRank - exclRank;
    if (nonMatchRank == 0ULL) {
        return std::nullopt;
    }
    return nonMatchPrefix(b) + static_cast<LineNumber>(nonMatchRank - 1ULL);
}

std::uint64_t MatchSet::countRangePositive(std::uint64_t startLine,
                                           std::uint64_t endLine) const noexcept {
    return countRangeInBuckets(buckets, matchPrefixCounts, startLine, endLine);
}

std::uint64_t MatchSet::countRangeExcluded(std::uint64_t startLine,
                                           std::uint64_t endLine) const noexcept {
    return countRangeInBuckets(excludedBuckets, excludedPrefixCounts, startLine, endLine);
}

std::uint64_t MatchSet::countRange(std::uint64_t startLine, std::uint64_t endLine,
                                   bool inverted) const noexcept {
    if (endLine <= startLine) {
        return 0ULL;
    }
    if (!inverted) {
        return countRangePositive(startLine, endLine);
    }
    const std::uint64_t spanLen = endLine - startLine;
    const std::uint64_t matched = countRangePositive(startLine, endLine);
    const std::uint64_t excluded = countRangeExcluded(startLine, endLine);
    const std::uint64_t subtracted = matched + excluded;
    return (spanLen > subtracted) ? (spanLen - subtracted) : 0ULL;
}

void MatchSet::populateOverviewBins(std::size_t bins, bool inverted,
                                    std::span<float> outHeights) const noexcept {
    std::fill(outHeights.begin(), outHeights.end(), 0.0F);
    if (bins == 0 || outHeights.empty() || scannedLineCount <= 0) {
        return;
    }

    const std::size_t count = std::min(bins, outHeights.size());
    const std::uint64_t totalLines = static_cast<std::uint64_t>(scannedLineCount);

    std::vector<std::uint64_t> binHits(count, 0ULL);
    std::uint64_t maxHits = 0ULL;
    if (totalLines >= count) {
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint64_t start = mulDivFloor(i, totalLines, count);
            const std::uint64_t end = mulDivFloor(i + 1U, totalLines, count);
            const std::uint64_t hits = countRange(start, end, inverted);
            binHits[i] = hits;
            maxHits = std::max(maxHits, hits);
        }
    } else {
        for (std::uint64_t line = 0; line < totalLines; ++line) {
            const LineNumber ln = static_cast<LineNumber>(line);
            const bool hit = inverted ? (!isMatched(ln) && !isExcluded(ln)) : isMatched(ln);
            if (!hit) {
                continue;
            }
            const std::size_t binIdx = std::min(
                static_cast<std::size_t>(mulDivFloor(line, count, totalLines)), count - 1U);
            binHits[binIdx] += 1ULL;
            maxHits = std::max(maxHits, binHits[binIdx]);
        }
    }

    if (maxHits == 0ULL) {
        return;
    }

    const double denom = std::log1p(static_cast<double>(maxHits));
    for (std::size_t i = 0; i < count; ++i) {
        if (binHits[i] > 0ULL) {
            outHeights[i] = static_cast<float>(std::log1p(static_cast<double>(binHits[i])) / denom);
        }
    }
}

MatchSetBuilder::MatchSetBuilder(ContentGeneration generation, SnapshotEpoch epoch,
                                 std::size_t maxBufferedSlices, SearchEngineKind activeEngine,
                                 FallbackReason fallback)
    : generation_(generation), epoch_(epoch), activeEngine_(activeEngine), fallback_(fallback),
      maxBufferedSlices_(std::max<std::size_t>(1U, maxBufferedSlices)) {}

MatchSetBuilder::MatchSetBuilder(const MatchSet& base, SnapshotEpoch newEpoch,
                                 std::size_t maxBufferedSlices)
    : generation_(base.generation), epoch_(newEpoch), activeEngine_(base.activeEngine),
      fallback_(base.fallback), maxBufferedSlices_(std::max<std::size_t>(1U, maxBufferedSlices)),
      watermarkLine_(std::max<LineNumber>(0, base.scannedLineCount)),
      indeterminateCount_(base.indeterminateCount),
      oversizedSkippedCount_(base.oversizedSkippedCount), immutableMatchBuckets_(base.buckets),
      immutableExcludedBuckets_(base.excludedBuckets) {
    const std::size_t numBuckets = std::max(base.buckets.size(), base.excludedBuckets.size());
    immutableMatchBuckets_.resize(numBuckets);
    immutableExcludedBuckets_.resize(numBuckets);
    mutableMatchBuckets_.resize(numBuckets);
    mutableExcludedBuckets_.resize(numBuckets);
    matchBucketDirty_.assign(numBuckets, false);
    excludedBucketDirty_.assign(numBuckets, false);
    matchBucketCounts_.assign(numBuckets, 0);
    excludedBucketCounts_.assign(numBuckets, 0);
    for (std::size_t b = 0; b < numBuckets; ++b) {
        if (b + 1U < base.matchPrefixCounts.size()) {
            matchBucketCounts_[b] = base.matchPrefixCounts[b + 1U] - base.matchPrefixCounts[b];
        }
        if (b + 1U < base.excludedPrefixCounts.size()) {
            excludedBucketCounts_[b] =
                base.excludedPrefixCounts[b + 1U] - base.excludedPrefixCounts[b];
        }
    }
}

void MatchSetBuilder::setPlan(SearchEngineKind activeEngine, FallbackReason fallback) noexcept {
    activeEngine_ = activeEngine;
    fallback_ = fallback;
}

bool MatchSetBuilder::canBufferSlice(std::size_t sliceIndex) const noexcept {
    if (sliceIndex == nextSliceIndex_) {
        return true;
    }
    return pendingSlices_.size() < maxBufferedSlices_;
}

void MatchSetBuilder::ensureBucketCapacity(std::size_t bucketIndex) {
    if (bucketIndex < immutableMatchBuckets_.size()) {
        return;
    }
    const std::size_t newSize = bucketIndex + 1U;
    immutableMatchBuckets_.resize(newSize);
    immutableExcludedBuckets_.resize(newSize);
    mutableMatchBuckets_.resize(newSize);
    mutableExcludedBuckets_.resize(newSize);
    matchBucketDirty_.resize(newSize, false);
    excludedBucketDirty_.resize(newSize, false);
    matchBucketCounts_.resize(newSize, 0);
    excludedBucketCounts_.resize(newSize, 0);
}

roaring_bitmap_t* MatchSetBuilder::ensureMutableMatchBucket(std::size_t bucketIndex) {
    ensureBucketCapacity(bucketIndex);
    if (mutableMatchBuckets_[bucketIndex] == nullptr) {
        if (immutableMatchBuckets_[bucketIndex] != nullptr) {
            mutableMatchBuckets_[bucketIndex].reset(
                roaring_bitmap_copy(immutableMatchBuckets_[bucketIndex].get()));
        } else {
            mutableMatchBuckets_[bucketIndex].reset(roaring_bitmap_create());
        }
    }
    matchBucketDirty_[bucketIndex] = true;
    return mutableMatchBuckets_[bucketIndex].get();
}

roaring_bitmap_t* MatchSetBuilder::ensureMutableExcludedBucket(std::size_t bucketIndex) {
    ensureBucketCapacity(bucketIndex);
    if (mutableExcludedBuckets_[bucketIndex] == nullptr) {
        if (immutableExcludedBuckets_[bucketIndex] != nullptr) {
            mutableExcludedBuckets_[bucketIndex].reset(
                roaring_bitmap_copy(immutableExcludedBuckets_[bucketIndex].get()));
        } else {
            mutableExcludedBuckets_[bucketIndex].reset(roaring_bitmap_create());
        }
    }
    excludedBucketDirty_[bucketIndex] = true;
    return mutableExcludedBuckets_[bucketIndex].get();
}

void MatchSetBuilder::applySlice(const SliceResult& slice) {
    const LineNumber sliceStart = std::max(slice.startLine, watermarkLine_);
    const LineNumber sliceEnd = slice.endLine;

    auto inRange = [sliceStart, sliceEnd](LineNumber line) noexcept -> bool {
        return line >= 0 && line >= sliceStart && line < sliceEnd;
    };

    auto addExcluded = [&](LineNumber line, bool isOversized) {
        if (!inRange(line)) {
            return;
        }
        const std::size_t b =
            static_cast<std::size_t>(static_cast<std::uint64_t>(line) / kBucketLines);
        const std::uint32_t off =
            static_cast<std::uint32_t>(static_cast<std::uint64_t>(line) % kBucketLines);
        roaring_bitmap_t* excl = ensureMutableExcludedBucket(b);
        const bool added = roaring_bitmap_add_checked(excl, off);
        if (added) {
            excludedBucketCounts_[b] += 1;
            if (isOversized) {
                oversizedSkippedCount_ += 1;
            } else {
                indeterminateCount_ += 1;
            }
        }
        // Keep buckets and excludedBuckets strictly disjoint.
        if (b < mutableMatchBuckets_.size() && mutableMatchBuckets_[b] != nullptr) {
            if (roaring_bitmap_remove_checked(mutableMatchBuckets_[b].get(), off)) {
                matchBucketCounts_[b] -= 1;
                matchBucketDirty_[b] = true;
            }
        } else if (b < immutableMatchBuckets_.size() && immutableMatchBuckets_[b] != nullptr &&
                   roaring_bitmap_contains(immutableMatchBuckets_[b].get(), off)) {
            roaring_bitmap_t* match = ensureMutableMatchBucket(b);
            if (roaring_bitmap_remove_checked(match, off)) {
                matchBucketCounts_[b] -= 1;
            }
        }
    };

    for (LineNumber line : slice.indeterminateLines) {
        addExcluded(line, false);
    }
    for (LineNumber line : slice.oversizedLines) {
        addExcluded(line, true);
    }
    for (LineNumber line : slice.matchedLines) {
        if (!inRange(line)) {
            continue;
        }
        const std::size_t b =
            static_cast<std::size_t>(static_cast<std::uint64_t>(line) / kBucketLines);
        const std::uint32_t off =
            static_cast<std::uint32_t>(static_cast<std::uint64_t>(line) % kBucketLines);
        // Never insert an excluded line into positive buckets.
        if (b < mutableExcludedBuckets_.size() && mutableExcludedBuckets_[b] != nullptr &&
            roaring_bitmap_contains(mutableExcludedBuckets_[b].get(), off)) {
            continue;
        }
        if (b < immutableExcludedBuckets_.size() && immutableExcludedBuckets_[b] != nullptr &&
            roaring_bitmap_contains(immutableExcludedBuckets_[b].get(), off)) {
            continue;
        }
        roaring_bitmap_t* match = ensureMutableMatchBucket(b);
        if (roaring_bitmap_add_checked(match, off)) {
            matchBucketCounts_[b] += 1;
        }
    }

    if (sliceEnd > watermarkLine_) {
        watermarkLine_ = sliceEnd;
        const std::size_t neededBuckets = bucketCountForLines(watermarkLine_);
        if (neededBuckets > 0) {
            ensureBucketCapacity(neededBuckets - 1U);
        }
    }
}

void MatchSetBuilder::drainContiguous() {
    while (true) {
        auto it = pendingSlices_.find(nextSliceIndex_);
        if (it == pendingSlices_.end()) {
            break;
        }
        SliceResult ready = std::move(it->second);
        pendingSlices_.erase(it);
        applySlice(ready);
        ++nextSliceIndex_;
    }
}

bool MatchSetBuilder::submitSlice(SliceResult slice) {
    if (slice.startLine < 0 || slice.endLine < slice.startLine) {
        return false;
    }
    if (slice.sliceIndex < nextSliceIndex_) {
        return false;
    }
    if (slice.sliceIndex == nextSliceIndex_) {
        applySlice(slice);
        ++nextSliceIndex_;
        drainContiguous();
        return true;
    }
    auto [it, inserted] = pendingSlices_.emplace(slice.sliceIndex, std::move(slice));
    (void)it;
    return inserted;
}

std::shared_ptr<const MatchSet> MatchSetBuilder::buildSnapshot(std::uint64_t elapsedMs) const {
    auto snap = std::make_shared<MatchSet>();
    snap->generation = generation_;
    snap->epoch = epoch_;
    snap->scannedLineCount = watermarkLine_;
    snap->indeterminateCount = indeterminateCount_;
    snap->oversizedSkippedCount = oversizedSkippedCount_;
    snap->activeEngine = activeEngine_;
    snap->fallback = fallback_;
    snap->elapsedMs = elapsedMs;

    const std::size_t numBuckets = bucketCountForLines(watermarkLine_);
    snap->buckets.resize(numBuckets);
    snap->excludedBuckets.resize(numBuckets);
    snap->matchPrefixCounts.assign(numBuckets + 1U, 0);
    snap->excludedPrefixCounts.assign(numBuckets + 1U, 0);

    for (std::size_t b = 0; b < numBuckets; ++b) {
        if (b < mutableMatchBuckets_.size() && mutableMatchBuckets_[b] != nullptr) {
            if (matchBucketDirty_[b] || immutableMatchBuckets_[b] == nullptr) {
                roaring_bitmap_t* cloned = roaring_bitmap_copy(mutableMatchBuckets_[b].get());
                immutableMatchBuckets_[b] = wrapRoaringBitmap(cloned);
                matchBucketDirty_[b] = false;
            }
            snap->buckets[b] = immutableMatchBuckets_[b];
        } else if (b < immutableMatchBuckets_.size()) {
            snap->buckets[b] = immutableMatchBuckets_[b];
        }

        if (b < mutableExcludedBuckets_.size() && mutableExcludedBuckets_[b] != nullptr) {
            if (excludedBucketDirty_[b] || immutableExcludedBuckets_[b] == nullptr) {
                roaring_bitmap_t* cloned = roaring_bitmap_copy(mutableExcludedBuckets_[b].get());
                immutableExcludedBuckets_[b] = wrapRoaringBitmap(cloned);
                excludedBucketDirty_[b] = false;
            }
            snap->excludedBuckets[b] = immutableExcludedBuckets_[b];
        } else if (b < immutableExcludedBuckets_.size()) {
            snap->excludedBuckets[b] = immutableExcludedBuckets_[b];
        }

        const LineNumber matchCnt = (b < matchBucketCounts_.size()) ? matchBucketCounts_[b] : 0;
        const LineNumber exclCnt =
            (b < excludedBucketCounts_.size()) ? excludedBucketCounts_[b] : 0;
        snap->matchPrefixCounts[b + 1U] = snap->matchPrefixCounts[b] + matchCnt;
        snap->excludedPrefixCounts[b + 1U] = snap->excludedPrefixCounts[b] + exclCnt;
    }

    return snap;
}

} // namespace qlogg::core
