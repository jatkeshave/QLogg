// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace qlogg::core {

inline constexpr std::uint64_t kFuseSuperMagic = 0x65735546ULL;

using StatFsFn = std::function<Result<std::uint64_t>(const std::string&)>;
using WatchEventCallback = std::function<void(WatchEventKind, const FileIdentity&)>;

struct WatchOptions {
    int pollIntervalMs = 250;
    StatFsFn statFsFn = {};
};

// Dual-backend file watcher:
// - HostInotify: attaches inotify watches to both target file and parent directory, tracks
//   (st_dev, st_ino) across appends, copytruncate, rename rotation (50 ms retry across 500 ms
//   ENOENT window), and deletion, falling back to 250 ms polling on EMFILE/ENOSPC.
// - PortalFstatPoll: used for /run/user/*/doc/* and /run/flatpak/doc/* verified via statfs()
//   FUSE_SUPER_MAGIC (0x65735546); supports folder-portal escalation via
//   switchToDirectoryPortal(dirFd, basename) using fstatat().
class FileWatchService {
public:
    FileWatchService();
    ~FileWatchService();

    FileWatchService(const FileWatchService&) = delete;
    FileWatchService& operator=(const FileWatchService&) = delete;
    FileWatchService(FileWatchService&&) = delete;
    FileWatchService& operator=(FileWatchService&&) = delete;

    Result<> start(const std::string& path, WatchOptions options, WatchEventCallback callback);
    void stop();

    // Switches metadata watching to fstatat(dirFd, basename, &st, 0) and re-anchors baseline
    // identity without emitting a spurious rotation event. Duplicates dirFd with F_DUPFD_CLOEXEC
    // so caller retains ownership of its UniqueFd.
    void switchToDirectoryPortal(int dirFd, std::string basename);

    void setPollIntervalMs(int intervalMs);
    void setWindowFocused(bool focused);
    void setFollowTail(bool followTail);

    [[nodiscard]] WatchBackendKind backendKind() const noexcept;
    [[nodiscard]] bool isFallbackActive() const noexcept;
    [[nodiscard]] FileIdentity lastIdentity() const noexcept;

    [[nodiscard]] static bool isPortalPathPrefix(std::string_view path) noexcept;
    [[nodiscard]] static Result<std::uint64_t> queryFsMagic(const std::string& path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

namespace detail {
void setForceInotifyFallbackForTesting(bool enabled) noexcept;
} // namespace detail

} // namespace qlogg::core
