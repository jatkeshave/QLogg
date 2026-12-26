// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace qlogg::core {

using StatVfsFn = std::function<Result<std::uint64_t>(const std::filesystem::path&)>;
using StagingProgressFn = std::function<void(std::uint64_t bytesWritten, bool isComplete)>;

struct StagingOptions {
    std::uint64_t cacheQuotaBytes = kDefaultStagingQuotaBytes;
    std::uint64_t freeReserveBytes = kDefaultFreeReserveBytes;
    std::uint64_t maxUncompressedBytes = kDefaultMaxUncompressedBytes;
    StatVfsFn statVfsFn = {};
    std::filesystem::path baseDir = {};
};

struct StagedHandle {
    std::filesystem::path contentPath;
    std::filesystem::path dirPath;
    UniqueFd lockFd;
    bool isComplete = false;
    bool truncated = false;
    std::vector<std::string> warnings;
};

// Shared disk-staging helper for ArchiveExtractor and StdinSpooler.
// Creates per-extraction directories <pid>-<counter>-<hex-uuid>/ under
// $XDG_CACHE_HOME/qlogg/extracted/ (falling back to $HOME/.cache/qlogg/extracted/).
// Writes into a .tmp sibling, acquires kernel-released flock(LOCK_EX | LOCK_NB) on .lock,
// creates content.log and meta.json, and atomically renames into place.
class StagingDir {
public:
    StagingDir() = default;
    ~StagingDir();

    StagingDir(const StagingDir&) = delete;
    StagingDir& operator=(const StagingDir&) = delete;
    StagingDir(StagingDir&& other) noexcept;
    StagingDir& operator=(StagingDir&& other) noexcept;

    [[nodiscard]] static std::filesystem::path defaultBaseDir();
    [[nodiscard]] static Result<std::uint64_t>
    queryFreeSpaceBytes(const std::filesystem::path& path);
    [[nodiscard]] static Result<std::string> generateHexUuid();

    // Removes unlocked dead staging directories. Skips .tmp directories younger than
    // tmpGracePeriod (default 60 s).
    static Result<std::size_t>
    cleanupOrphans(const std::filesystem::path& baseDir = defaultBaseDir(),
                   std::chrono::seconds tmpGracePeriod = std::chrono::seconds{60});

    // Evicts oldest-mtime unlocked staging directories until total size <= targetQuotaBytes.
    // Returns total remaining resident bytes across all staging directories.
    static Result<std::uint64_t>
    evictToQuota(std::uint64_t targetQuotaBytes,
                 const std::filesystem::path& baseDir = defaultBaseDir());

    // Creates, locks, writes meta.json, and atomically renames a new staging directory into place.
    static Result<StagingDir> create(const StagingOptions& options, std::string_view originalName,
                                     std::string_view sourcePath);

    [[nodiscard]] const std::filesystem::path& dirPath() const noexcept {
        return dirPath_;
    }

    [[nodiscard]] const std::filesystem::path& contentPath() const noexcept {
        return contentPath_;
    }

    [[nodiscard]] int contentFd() const noexcept {
        return contentFd_.get();
    }

    [[nodiscard]] int lockFd() const noexcept {
        return lockFd_.get();
    }

    Result<> writeMetaJson(std::string_view originalName, std::string_view sourcePath,
                           std::uint64_t bytesWritten, bool isComplete, bool truncated);

    // Truncates content.log to validBytes and fsync/closes contentFd_, transferring lock ownership
    // into the returned StagedHandle.
    Result<StagedHandle> finalize(std::uint64_t validBytes, bool isComplete, bool truncated,
                                  std::vector<std::string> warnings);

    // Unlinks the staging directory and releases descriptors (used on zero lines or cancel).
    void discard() noexcept;

private:
    static std::uint64_t directorySizeBytes(const std::filesystem::path& dir);

    std::filesystem::path dirPath_;
    std::filesystem::path contentPath_;
    std::filesystem::path metaPath_;
    UniqueFd lockFd_;
    UniqueFd contentFd_;
    bool active_ = false;
};

} // namespace qlogg::core
