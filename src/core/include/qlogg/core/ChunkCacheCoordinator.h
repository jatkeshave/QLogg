// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace qlogg::core {

struct ChunkBuffer {
    std::vector<std::byte> data;
    std::size_t validBytes = 0;
};

// Tier 1 raw-chunk LRU cache shared across open tabs.
// Callers hold immutable shared_ptr<const ChunkBuffer> pins acquired under the cache mutex.
// Eviction checks use_count() == 1 under the same mutex (no unlocked weak_ptr promotion) and
// prefers background tabs before evicting active-tab entries. Blocking loads execute outside
// the cache mutex with per-key in-flight coalescing.
class ChunkCacheCoordinator {
public:
    static constexpr std::size_t kChunkBytes = qlogg::core::kChunkBytes;

    using LoaderFn = std::function<Result<std::shared_ptr<ChunkBuffer>>(ByteOffset)>;

    ChunkCacheCoordinator() = default;
    ~ChunkCacheCoordinator() = default;

    ChunkCacheCoordinator(const ChunkCacheCoordinator&) = delete;
    ChunkCacheCoordinator& operator=(const ChunkCacheCoordinator&) = delete;
    ChunkCacheCoordinator(ChunkCacheCoordinator&&) = delete;
    ChunkCacheCoordinator& operator=(ChunkCacheCoordinator&&) = delete;

    Result<std::shared_ptr<const ChunkBuffer>> acquireOrLoad(TabId tabId, ByteOffset alignedOffset,
                                                             LoaderFn loader);

    void setActiveTab(TabId tabId);
    void setPerTabQuotaBytes(TabId tabId, std::size_t quotaBytes);
    void setGlobalCeilingBytes(std::size_t ceilingBytes);

    // Drops cached chunks overlapping or following offset (used on Appended).
    void invalidateTabFromOffset(TabId tabId, ByteOffset offset);

    // Drops all cached chunks for tabId while keeping its quota (used on Truncated/Rotated).
    void clearTab(TabId tabId);

    // Drops all cached chunks and metadata for tabId (used on tab close).
    void releaseTab(TabId tabId);

    [[nodiscard]] std::size_t residentBytes() const;
    [[nodiscard]] std::uint64_t hitCount() const;
    [[nodiscard]] std::uint64_t evictionCount() const;

private:
    struct CacheKey {
        TabId tabId = 0;
        ByteOffset alignedOffset = 0;

        bool operator==(const CacheKey&) const = default;
    };

    struct CacheKeyHash {
        std::size_t operator()(const CacheKey& key) const noexcept {
            const std::size_t h1 = std::hash<TabId>{}(key.tabId);
            const std::size_t h2 = std::hash<ByteOffset>{}(key.alignedOffset);
            return h1 ^ (h2 + 0x9E3779B97F4A7C15ULL + (h1 << 6U) + (h1 >> 2U));
        }
    };

    struct CacheEntry {
        std::shared_ptr<const ChunkBuffer> buffer;
        std::size_t accountedBytes = 0;
        std::list<CacheKey>::iterator lruIt{};
        std::list<ByteOffset>::iterator tabLruIt{};
    };

    struct TabState {
        std::size_t quotaBytes = kDefaultPerTabCacheBytes;
        std::size_t residentBytes = 0;
        std::uint64_t epoch = 0;
        std::list<ByteOffset> lru;
    };

    struct InFlightLoad {
        std::condition_variable cv;
        bool finished = false;
        Result<std::shared_ptr<const ChunkBuffer>> result;
    };

    TabState& ensureTabStateLocked(TabId tabId);
    void eraseEntryLocked(std::unordered_map<CacheKey, CacheEntry, CacheKeyHash>::iterator it);
    void evictIfNeededLocked(TabId requestTabId);

    mutable std::mutex mutex_;
    TabId activeTabId_ = 0;
    std::size_t globalCeilingBytes_ = kDefaultGlobalCacheCeilingBytes;
    std::size_t residentBytes_ = 0;
    std::uint64_t hitCount_ = 0;
    std::uint64_t evictionCount_ = 0;

    std::list<CacheKey> lru_;
    std::unordered_map<CacheKey, CacheEntry, CacheKeyHash> entries_;
    std::unordered_map<TabId, TabState> tabs_;
    std::unordered_map<CacheKey, std::shared_ptr<InFlightLoad>, CacheKeyHash> inFlight_;
};

} // namespace qlogg::core
