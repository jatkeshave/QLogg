// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/ChunkCacheCoordinator.h"

#include <algorithm>
#include <utility>

namespace qlogg::core {

ChunkCacheCoordinator::TabState& ChunkCacheCoordinator::ensureTabStateLocked(TabId tabId) {
    return tabs_[tabId];
}

void ChunkCacheCoordinator::eraseEntryLocked(
    std::unordered_map<CacheKey, CacheEntry, CacheKeyHash>::iterator it) {
    const TabId tabId = it->first.tabId;
    const std::size_t bytes = it->second.accountedBytes;
    if (residentBytes_ >= bytes) {
        residentBytes_ -= bytes;
    } else {
        residentBytes_ = 0;
    }

    auto tabIt = tabs_.find(tabId);
    if (tabIt != tabs_.end()) {
        if (tabIt->second.residentBytes >= bytes) {
            tabIt->second.residentBytes -= bytes;
        } else {
            tabIt->second.residentBytes = 0;
        }
        tabIt->second.lru.erase(it->second.tabLruIt);
    }

    lru_.erase(it->second.lruIt);
    entries_.erase(it);
    ++evictionCount_;
}

void ChunkCacheCoordinator::evictIfNeededLocked(TabId requestTabId) {
    auto evictFromTabIfOverQuota = [&](TabId tabId) {
        auto tabIt = tabs_.find(tabId);
        if (tabIt == tabs_.end()) {
            return;
        }
        auto tabLruIt = tabIt->second.lru.end();
        while (tabIt->second.residentBytes > tabIt->second.quotaBytes &&
               tabLruIt != tabIt->second.lru.begin()) {
            --tabLruIt;
            const CacheKey key{tabId, *tabLruIt};
            auto entryIt = entries_.find(key);
            if (entryIt == entries_.end() || entryIt->second.buffer.use_count() != 1) {
                continue;
            }
            const std::size_t bytes = entryIt->second.accountedBytes;
            residentBytes_ = (residentBytes_ >= bytes) ? (residentBytes_ - bytes) : 0;
            tabIt->second.residentBytes =
                (tabIt->second.residentBytes >= bytes) ? (tabIt->second.residentBytes - bytes) : 0;
            lru_.erase(entryIt->second.lruIt);
            tabLruIt = tabIt->second.lru.erase(tabLruIt);
            entries_.erase(entryIt);
            ++evictionCount_;
        }
    };

    evictFromTabIfOverQuota(requestTabId);

    // Pass 1: evict coldest unpinned chunks from background tabs first.
    auto lruIt = lru_.end();
    while (residentBytes_ > globalCeilingBytes_ && lruIt != lru_.begin()) {
        --lruIt;
        if (lruIt->tabId == activeTabId_) {
            continue;
        }
        auto entryIt = entries_.find(*lruIt);
        if (entryIt == entries_.end() || entryIt->second.buffer.use_count() != 1) {
            continue;
        }
        const TabId tabId = lruIt->tabId;
        const std::size_t bytes = entryIt->second.accountedBytes;
        residentBytes_ = (residentBytes_ >= bytes) ? (residentBytes_ - bytes) : 0;
        auto tabIt = tabs_.find(tabId);
        if (tabIt != tabs_.end()) {
            tabIt->second.residentBytes =
                (tabIt->second.residentBytes >= bytes) ? (tabIt->second.residentBytes - bytes) : 0;
            tabIt->second.lru.erase(entryIt->second.tabLruIt);
        }
        lruIt = lru_.erase(lruIt);
        entries_.erase(entryIt);
        ++evictionCount_;
    }

    // Pass 2: if still over the global ceiling, evict coldest unpinned chunks from active tab.
    // Remaining pinned chunks leave the ceiling as a soft cap until pins release.
    lruIt = lru_.end();
    while (residentBytes_ > globalCeilingBytes_ && lruIt != lru_.begin()) {
        --lruIt;
        auto entryIt = entries_.find(*lruIt);
        if (entryIt == entries_.end() || entryIt->second.buffer.use_count() != 1) {
            continue;
        }
        const TabId tabId = lruIt->tabId;
        const std::size_t bytes = entryIt->second.accountedBytes;
        residentBytes_ = (residentBytes_ >= bytes) ? (residentBytes_ - bytes) : 0;
        auto tabIt = tabs_.find(tabId);
        if (tabIt != tabs_.end()) {
            tabIt->second.residentBytes =
                (tabIt->second.residentBytes >= bytes) ? (tabIt->second.residentBytes - bytes) : 0;
            tabIt->second.lru.erase(entryIt->second.tabLruIt);
        }
        lruIt = lru_.erase(lruIt);
        entries_.erase(entryIt);
        ++evictionCount_;
    }
}

Result<std::shared_ptr<const ChunkBuffer>>
ChunkCacheCoordinator::acquireOrLoad(TabId tabId, ByteOffset alignedOffset, LoaderFn loader) {
    const CacheKey key{tabId, alignedOffset};
    std::shared_ptr<InFlightLoad> flight;
    std::uint64_t startEpoch = 0;

    {
        std::unique_lock<std::mutex> lock(mutex_);
        auto entryIt = entries_.find(key);
        if (entryIt != entries_.end()) {
            lru_.splice(lru_.begin(), lru_, entryIt->second.lruIt);
            auto tabIt = tabs_.find(tabId);
            if (tabIt != tabs_.end()) {
                tabIt->second.lru.splice(tabIt->second.lru.begin(), tabIt->second.lru,
                                         entryIt->second.tabLruIt);
            }
            ++hitCount_;
            return entryIt->second.buffer;
        }

        auto flightIt = inFlight_.find(key);
        if (flightIt != inFlight_.end()) {
            std::shared_ptr<InFlightLoad> existing = flightIt->second;
            existing->cv.wait(lock, [&]() { return existing->finished; });
            return existing->result;
        }

        startEpoch = ensureTabStateLocked(tabId).epoch;
        flight = std::make_shared<InFlightLoad>();
        inFlight_.emplace(key, flight);
    }

    Result<std::shared_ptr<ChunkBuffer>> loadResult =
        makeError(ErrorCode::IoError, "Chunk loader is empty.");
    try {
        if (loader) {
            loadResult = loader(alignedOffset);
        }
    } catch (...) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto flightIt = inFlight_.find(key);
            if (flightIt != inFlight_.end() && flightIt->second == flight) {
                inFlight_.erase(flightIt);
            }
            flight->result =
                makeError(ErrorCode::IoError, "Chunk loader threw an unexpected exception.");
            flight->finished = true;
        }
        flight->cv.notify_all();
        throw;
    }

    Result<std::shared_ptr<const ChunkBuffer>> finalResult;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (isOk(loadResult)) {
            std::shared_ptr<ChunkBuffer> mutableBuf =
                std::get<std::shared_ptr<ChunkBuffer>>(std::move(loadResult));
            if (mutableBuf == nullptr) {
                finalResult = makeError(ErrorCode::IoError, "Chunk loader returned null buffer.");
            } else {
                std::shared_ptr<const ChunkBuffer> constBuf = std::move(mutableBuf);
                finalResult = constBuf;

                auto tabIt = tabs_.find(tabId);
                if (tabIt != tabs_.end() && tabIt->second.epoch == startEpoch) {
                    const std::size_t bytes =
                        constBuf->data.empty() ? constBuf->validBytes : constBuf->data.size();
                    auto existingIt = entries_.find(key);
                    if (existingIt != entries_.end()) {
                        eraseEntryLocked(existingIt);
                    }
                    lru_.push_front(key);
                    tabIt->second.lru.push_front(alignedOffset);
                    entries_.emplace(
                        key, CacheEntry{constBuf, bytes, lru_.begin(), tabIt->second.lru.begin()});
                    residentBytes_ += bytes;
                    tabIt->second.residentBytes += bytes;
                    evictIfNeededLocked(tabId);
                }
            }
        } else {
            finalResult = getError(loadResult);
        }

        auto flightIt = inFlight_.find(key);
        if (flightIt != inFlight_.end() && flightIt->second == flight) {
            inFlight_.erase(flightIt);
        }
        if (isOk(finalResult)) {
            flight->result.emplace<0>(std::get<std::shared_ptr<const ChunkBuffer>>(finalResult));
        } else {
            flight->result.emplace<1>(getError(finalResult));
        }
        flight->finished = true;
    }

    flight->cv.notify_all();
    return finalResult;
}

void ChunkCacheCoordinator::setActiveTab(TabId tabId) {
    std::lock_guard<std::mutex> lock(mutex_);
    activeTabId_ = tabId;
    ensureTabStateLocked(tabId);
}

void ChunkCacheCoordinator::setPerTabQuotaBytes(TabId tabId, std::size_t quotaBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    TabState& state = ensureTabStateLocked(tabId);
    state.quotaBytes = quotaBytes;
    evictIfNeededLocked(tabId);
}

void ChunkCacheCoordinator::setGlobalCeilingBytes(std::size_t ceilingBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    globalCeilingBytes_ = ceilingBytes;
    evictIfNeededLocked(activeTabId_);
}

void ChunkCacheCoordinator::invalidateTabFromOffset(TabId tabId, ByteOffset offset) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto tabIt = tabs_.find(tabId);
    if (tabIt == tabs_.end()) {
        return;
    }
    ++tabIt->second.epoch;

    auto tabLruIt = tabIt->second.lru.begin();
    while (tabLruIt != tabIt->second.lru.end()) {
        const ByteOffset chunkStart = *tabLruIt;
        const bool overlapsOrAfter =
            (chunkStart >= offset) || ((offset - chunkStart) < kChunkBytes);
        if (overlapsOrAfter) {
            auto entryIt = entries_.find(CacheKey{tabId, chunkStart});
            if (entryIt != entries_.end()) {
                const std::size_t bytes = entryIt->second.accountedBytes;
                residentBytes_ = (residentBytes_ >= bytes) ? (residentBytes_ - bytes) : 0;
                tabIt->second.residentBytes = (tabIt->second.residentBytes >= bytes)
                                                  ? (tabIt->second.residentBytes - bytes)
                                                  : 0;
                lru_.erase(entryIt->second.lruIt);
                entries_.erase(entryIt);
            }
            tabLruIt = tabIt->second.lru.erase(tabLruIt);
        } else {
            ++tabLruIt;
        }
    }
}

void ChunkCacheCoordinator::clearTab(TabId tabId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto tabIt = tabs_.find(tabId);
    if (tabIt == tabs_.end()) {
        return;
    }
    ++tabIt->second.epoch;

    for (const ByteOffset chunkStart : tabIt->second.lru) {
        auto entryIt = entries_.find(CacheKey{tabId, chunkStart});
        if (entryIt != entries_.end()) {
            const std::size_t bytes = entryIt->second.accountedBytes;
            residentBytes_ = (residentBytes_ >= bytes) ? (residentBytes_ - bytes) : 0;
            lru_.erase(entryIt->second.lruIt);
            entries_.erase(entryIt);
        }
    }
    tabIt->second.lru.clear();
    tabIt->second.residentBytes = 0;
}

void ChunkCacheCoordinator::releaseTab(TabId tabId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto tabIt = tabs_.find(tabId);
    if (tabIt != tabs_.end()) {
        for (const ByteOffset chunkStart : tabIt->second.lru) {
            auto entryIt = entries_.find(CacheKey{tabId, chunkStart});
            if (entryIt != entries_.end()) {
                const std::size_t bytes = entryIt->second.accountedBytes;
                residentBytes_ = (residentBytes_ >= bytes) ? (residentBytes_ - bytes) : 0;
                lru_.erase(entryIt->second.lruIt);
                entries_.erase(entryIt);
            }
        }
        tabs_.erase(tabIt);
    }
    if (activeTabId_ == tabId) {
        activeTabId_ = 0;
    }
}

std::size_t ChunkCacheCoordinator::residentBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return residentBytes_;
}

std::uint64_t ChunkCacheCoordinator::hitCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return hitCount_;
}

std::uint64_t ChunkCacheCoordinator::evictionCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return evictionCount_;
}

} // namespace qlogg::core
