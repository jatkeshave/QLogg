// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/FileWatchService.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <mutex>
#include <optional>
#include <poll.h>
#include <stop_token>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <thread>
#include <unistd.h>

namespace qlogg::core {
namespace {

std::atomic<bool> gForceInotifyFallbackForTesting{false};

constexpr auto kEnoentRetryInterval = std::chrono::milliseconds(50);
constexpr auto kEnoentRetryWindow = std::chrono::milliseconds(500);
constexpr int kFallbackPollIntervalMs = 250;
constexpr int kUnfocusedPollIntervalMs = 2000;

FileIdentity statToIdentity(const struct stat& st) noexcept {
    const std::int64_t mtimeNs = (static_cast<std::int64_t>(st.st_mtim.tv_sec) * 1000000000LL) +
                                 static_cast<std::int64_t>(st.st_mtim.tv_nsec);
    return FileIdentity{
        static_cast<std::uint64_t>(st.st_dev),
        static_cast<std::uint64_t>(st.st_ino),
        st.st_size >= 0 ? static_cast<std::uint64_t>(st.st_size) : 0ULL,
        mtimeNs,
    };
}

} // namespace

namespace detail {
void setForceInotifyFallbackForTesting(bool enabled) noexcept {
    gForceInotifyFallbackForTesting.store(enabled, std::memory_order_release);
}
} // namespace detail

struct FileWatchService::Impl {
    mutable std::mutex mutex;
    std::string path;
    std::string parentDir;
    std::string basename;
    WatchEventCallback callback;
    WatchOptions options{};

    std::atomic<WatchBackendKind> backendKind{WatchBackendKind::HostInotify};
    std::atomic<bool> fallbackActive{false};
    std::atomic<int> pollIntervalMs{250};
    std::atomic<bool> windowFocused{true};
    std::atomic<bool> followTail{true};
    std::atomic<bool> portalSwitchPending{false};

    UniqueFd dirPortalFd;
    std::string dirPortalBasename;

    FileIdentity baselineIdentity{};
    bool baselineValid = false;
    bool deletedEmitted = false;

    UniqueFd wakeEventFd;
    std::jthread thread;
    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool watchReady = false;

    void signalWatchReady() noexcept {
        {
            std::lock_guard<std::mutex> lock(readyMutex);
            watchReady = true;
        }
        readyCv.notify_all();
    }

    void waitWatchReady() {
        std::unique_lock<std::mutex> lock(readyMutex);
        readyCv.wait(lock, [this]() { return watchReady; });
    }

    void notifyWake() noexcept {
        if (!wakeEventFd.isValid()) {
            return;
        }
        const std::uint64_t one = 1;
        const ssize_t ignored = ::write(wakeEventFd.get(), &one, sizeof(one));
        (void)ignored;
    }

    void drainWake() noexcept {
        if (!wakeEventFd.isValid()) {
            return;
        }
        std::uint64_t val = 0;
        while (::read(wakeEventFd.get(), &val, sizeof(val)) > 0) {
        }
    }

    int effectivePollIntervalMs() const noexcept {
        if (fallbackActive.load(std::memory_order_acquire)) {
            return kFallbackPollIntervalMs;
        }
        if (!windowFocused.load(std::memory_order_acquire) &&
            !followTail.load(std::memory_order_acquire)) {
            return kUnfocusedPollIntervalMs;
        }
        return std::max(10, pollIntervalMs.load(std::memory_order_acquire));
    }

    int statCurrentTarget(struct stat& st) {
        int dirFd = -1;
        std::string base;
        std::string hostPath;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (dirPortalFd.isValid() && !dirPortalBasename.empty()) {
                dirFd = dirPortalFd.get();
                base = dirPortalBasename;
            } else {
                hostPath = path;
            }
        }
        if (dirFd >= 0) {
            return ::fstatat(dirFd, base.c_str(), &st, 0);
        }
        return ::stat(hostPath.c_str(), &st);
    }

    void emit(WatchEventKind kind, const FileIdentity& id) {
        WatchEventCallback cb;
        {
            std::lock_guard<std::mutex> lock(mutex);
            cb = callback;
        }
        if (cb) {
            cb(kind, id);
        }
    }

    void evaluateStatResult(int statRc, int statErr, const struct stat& st,
                            std::stop_token stopToken, bool* outRotated,
                            bool forceRotated = false) {
        if (outRotated != nullptr) {
            *outRotated = false;
        }

        if (statRc == 0) {
            const FileIdentity current = statToIdentity(st);
            std::optional<WatchEventKind> event;
            {
                std::lock_guard<std::mutex> lock(mutex);
                deletedEmitted = false;
                if (!baselineValid) {
                    baselineIdentity_locked(current);
                } else if (forceRotated || current.dev != baselineIdentity.dev ||
                           current.ino != baselineIdentity.ino) {
                    baselineIdentity = current;
                    event = WatchEventKind::Rotated;
                    if (outRotated != nullptr) {
                        *outRotated = true;
                    }
                } else if (current.size < baselineIdentity.size) {
                    baselineIdentity = current;
                    event = WatchEventKind::Truncated;
                } else if (current.size > baselineIdentity.size) {
                    baselineIdentity = current;
                    event = WatchEventKind::Appended;
                }
            }
            if (event.has_value()) {
                emit(*event, current);
            }
            return;
        }

        if (statErr != ENOENT) {
            return;
        }

        // Handle transient ENOENT during atomic rename rotation (50 ms cadence, 500 ms window).
        const auto deadline = std::chrono::steady_clock::now() + kEnoentRetryWindow;
        while (!stopToken.stop_requested() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(kEnoentRetryInterval);
            if (stopToken.stop_requested()) {
                return;
            }
            struct stat retrySt = {};
            if (statCurrentTarget(retrySt) == 0) {
                evaluateStatResult(0, 0, retrySt, stopToken, outRotated, true);
                return;
            }
        }

        bool shouldEmitDeleted = false;
        FileIdentity last{};
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!deletedEmitted) {
                deletedEmitted = true;
                shouldEmitDeleted = true;
            }
            last = baselineIdentity;
        }
        if (shouldEmitDeleted) {
            emit(WatchEventKind::Deleted, last);
        }
    }

    void baselineIdentity_locked(const FileIdentity& id) noexcept {
        baselineIdentity = id;
        baselineValid = true;
    }

    void runPollLoop(std::stop_token stopToken) {
        while (!stopToken.stop_requested()) {
            const int waitMs = effectivePollIntervalMs();
            struct pollfd pfd = {};
            pfd.fd = wakeEventFd.get();
            pfd.events = POLLIN;
            const int rc = ::poll(&pfd, 1, waitMs);
            if (rc > 0 && (pfd.revents & POLLIN) != 0) {
                drainWake();
            }
            if (stopToken.stop_requested()) {
                break;
            }
            if (portalSwitchPending.exchange(false, std::memory_order_acq_rel)) {
                continue;
            }

            struct stat st = {};
            const int statRc = statCurrentTarget(st);
            const int statErr = (statRc < 0) ? errno : 0;
            evaluateStatResult(statRc, statErr, st, stopToken, nullptr);
        }
    }

    void runHostInotify(std::stop_token stopToken, bool forceFallback) {
        if (forceFallback || gForceInotifyFallbackForTesting.load(std::memory_order_acquire)) {
            fallbackActive.store(true, std::memory_order_release);
            backendKind.store(WatchBackendKind::PortalFstatPoll, std::memory_order_release);
            signalWatchReady();
            emit(WatchEventKind::WatchFallbackActivated, lastIdentityCopy());
            runPollLoop(stopToken);
            return;
        }

        UniqueFd inotifyFd(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
        if (!inotifyFd.isValid()) {
            if (errno == EMFILE || errno == ENOSPC) {
                fallbackActive.store(true, std::memory_order_release);
                backendKind.store(WatchBackendKind::PortalFstatPoll, std::memory_order_release);
                signalWatchReady();
                emit(WatchEventKind::WatchFallbackActivated, lastIdentityCopy());
            } else {
                signalWatchReady();
            }
            runPollLoop(stopToken);
            return;
        }

        std::string hostPath;
        std::string parent;
        std::string targetBase;
        {
            std::lock_guard<std::mutex> lock(mutex);
            hostPath = path;
            parent = parentDir;
            targetBase = basename;
        }

        constexpr std::uint32_t kDirMask =
            IN_CREATE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE | IN_DELETE_SELF | IN_MOVE_SELF;
        constexpr std::uint32_t kFileMask =
            IN_MODIFY | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF | IN_CLOSE_WRITE;

        int dirWd = ::inotify_add_watch(inotifyFd.get(), parent.c_str(), kDirMask);
        if (dirWd < 0 && (errno == EMFILE || errno == ENOSPC)) {
            fallbackActive.store(true, std::memory_order_release);
            backendKind.store(WatchBackendKind::PortalFstatPoll, std::memory_order_release);
            signalWatchReady();
            emit(WatchEventKind::WatchFallbackActivated, lastIdentityCopy());
            runPollLoop(stopToken);
            return;
        }

        int fileWd = ::inotify_add_watch(inotifyFd.get(), hostPath.c_str(), kFileMask);
        if (fileWd < 0 && (errno == EMFILE || errno == ENOSPC)) {
            fallbackActive.store(true, std::memory_order_release);
            backendKind.store(WatchBackendKind::PortalFstatPoll, std::memory_order_release);
            signalWatchReady();
            emit(WatchEventKind::WatchFallbackActivated, lastIdentityCopy());
            runPollLoop(stopToken);
            return;
        }

        signalWatchReady();

        auto reregisterFileWatch = [&]() {
            if (fileWd >= 0) {
                (void)::inotify_rm_watch(inotifyFd.get(), fileWd);
                fileWd = -1;
            }
            const int newWd = ::inotify_add_watch(inotifyFd.get(), hostPath.c_str(), kFileMask);
            if (newWd >= 0) {
                fileWd = newWd;
            }
        };

        std::array<char, 16384> eventBuf{};
        while (!stopToken.stop_requested()) {
            if (portalSwitchPending.exchange(false, std::memory_order_acq_rel)) {
                runPollLoop(stopToken);
                return;
            }

            std::array<struct pollfd, 2> pfds{};
            pfds[0].fd = wakeEventFd.get();
            pfds[0].events = POLLIN;
            pfds[1].fd = inotifyFd.get();
            pfds[1].events = POLLIN;

            const int rc = ::poll(pfds.data(), pfds.size(), 250);
            if (stopToken.stop_requested()) {
                break;
            }
            if (rc < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }

            if ((pfds[0].revents & POLLIN) != 0) {
                drainWake();
                if (portalSwitchPending.exchange(false, std::memory_order_acq_rel)) {
                    runPollLoop(stopToken);
                    return;
                }
                continue;
            }

            bool needCheck = false;
            bool needReregister = false;
            bool sawUnlinkOrMove = false;
            if ((pfds[1].revents & POLLIN) != 0) {
                while (true) {
                    const ssize_t n = ::read(inotifyFd.get(), eventBuf.data(), eventBuf.size());
                    if (n <= 0) {
                        break;
                    }
                    std::size_t offset = 0;
                    const std::size_t bytes = static_cast<std::size_t>(n);
                    while (offset + sizeof(struct inotify_event) <= bytes) {
                        struct inotify_event ev = {};
                        std::memcpy(&ev, eventBuf.data() + offset, sizeof(ev));
                        if (ev.wd == fileWd) {
                            needCheck = true;
                            if ((ev.mask & (IN_DELETE_SELF | IN_MOVE_SELF)) != 0) {
                                needReregister = true;
                                sawUnlinkOrMove = true;
                            } else if ((ev.mask & IN_IGNORED) != 0) {
                                needReregister = true;
                            }
                        } else if (ev.wd == dirWd && ev.len > 0) {
                            const char* namePtr =
                                eventBuf.data() + offset + sizeof(struct inotify_event);
                            if (targetBase == namePtr) {
                                needCheck = true;
                                needReregister = true;
                                if ((ev.mask & (IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO)) != 0) {
                                    sawUnlinkOrMove = true;
                                }
                            }
                        }
                        offset += sizeof(struct inotify_event) + ev.len;
                    }
                }
            }

            if (needCheck || rc == 0) {
                struct stat st = {};
                const int statRc = statCurrentTarget(st);
                const int statErr = (statRc < 0) ? errno : 0;
                bool rotated = false;
                evaluateStatResult(statRc, statErr, st, stopToken, &rotated, sawUnlinkOrMove);
                if ((rotated || needReregister) && statRc == 0) {
                    reregisterFileWatch();
                } else if (needReregister && statRc != 0) {
                    struct stat checkAfter = {};
                    if (statCurrentTarget(checkAfter) == 0) {
                        reregisterFileWatch();
                    }
                }
            }
        }
    }

    FileIdentity lastIdentityCopy() const noexcept {
        std::lock_guard<std::mutex> lock(mutex);
        return baselineIdentity;
    }
};

FileWatchService::FileWatchService() : impl_(std::make_unique<Impl>()) {}

FileWatchService::~FileWatchService() {
    stop();
}

bool FileWatchService::isPortalPathPrefix(std::string_view path) noexcept {
    constexpr std::string_view kFlatpakPrefix = "/run/flatpak/doc/";
    if (path.starts_with(kFlatpakPrefix)) {
        return true;
    }
    constexpr std::string_view kRunUserPrefix = "/run/user/";
    if (!path.starts_with(kRunUserPrefix)) {
        return false;
    }
    std::size_t pos = kRunUserPrefix.size();
    const std::size_t uidStart = pos;
    while (pos < path.size() && std::isdigit(static_cast<unsigned char>(path[pos])) != 0) {
        ++pos;
    }
    if (pos == uidStart) {
        return false;
    }
    return path.substr(pos).starts_with("/doc/");
}

Result<std::uint64_t> FileWatchService::queryFsMagic(const std::string& path) {
    struct statfs sfs = {};
    if (::statfs(path.c_str(), &sfs) < 0) {
        return makeError(ErrorCode::IoError, std::string("statfs failed: ") + std::strerror(errno));
    }
    return static_cast<std::uint64_t>(sfs.f_type);
}

Result<> FileWatchService::start(const std::string& path, WatchOptions options,
                                 WatchEventCallback callback) {
    stop();

    if (path.empty()) {
        return makeError(ErrorCode::InvalidInput, "Watch path must not be empty.");
    }

    const int efd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (efd < 0) {
        return makeError(ErrorCode::IoError,
                         std::string("eventfd failed: ") + std::strerror(errno));
    }

    bool usePortal = false;
    if (isPortalPathPrefix(path)) {
        Result<std::uint64_t> magicRes =
            options.statFsFn ? options.statFsFn(path) : queryFsMagic(path);
        if (isOk(magicRes) && std::get<std::uint64_t>(magicRes) == kFuseSuperMagic) {
            usePortal = true;
        }
    }

    struct stat initialSt = {};
    const bool haveInitial = (::stat(path.c_str(), &initialSt) == 0);
    const std::filesystem::path fsPath(path);

    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->path = path;
        impl_->parentDir = fsPath.parent_path().empty() ? "." : fsPath.parent_path().string();
        impl_->basename = fsPath.filename().string();
        impl_->callback = std::move(callback);
        impl_->options = std::move(options);
        impl_->dirPortalFd.reset();
        impl_->dirPortalBasename.clear();
        impl_->deletedEmitted = false;
        impl_->baselineValid = haveInitial;
        impl_->baselineIdentity = haveInitial ? statToIdentity(initialSt) : FileIdentity{};
        impl_->wakeEventFd.reset(efd);
    }

    impl_->pollIntervalMs.store(impl_->options.pollIntervalMs, std::memory_order_release);
    impl_->fallbackActive.store(false, std::memory_order_release);
    impl_->portalSwitchPending.store(false, std::memory_order_release);
    impl_->backendKind.store(usePortal ? WatchBackendKind::PortalFstatPoll
                                       : WatchBackendKind::HostInotify,
                             std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(impl_->readyMutex);
        impl_->watchReady = false;
    }

    const bool forceFallback = gForceInotifyFallbackForTesting.load(std::memory_order_acquire);
    if (usePortal) {
        impl_->thread = std::jthread([this](std::stop_token st) {
            impl_->signalWatchReady();
            impl_->runPollLoop(st);
        });
    } else {
        impl_->thread = std::jthread([this, forceFallback](std::stop_token st) {
            impl_->runHostInotify(st, forceFallback);
        });
    }
    impl_->waitWatchReady();
    return std::monostate{};
}

void FileWatchService::stop() {
    if (impl_ == nullptr) {
        return;
    }
    if (impl_->thread.joinable()) {
        impl_->thread.request_stop();
        impl_->notifyWake();
        impl_->thread.join();
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->wakeEventFd.reset();
    impl_->dirPortalFd.reset();
    impl_->dirPortalBasename.clear();
}

void FileWatchService::switchToDirectoryPortal(int dirFd, std::string basename) {
    if (impl_ == nullptr || dirFd < 0 || basename.empty()) {
        return;
    }
    const int dupFd = ::fcntl(dirFd, F_DUPFD_CLOEXEC, 0);
    if (dupFd < 0) {
        return;
    }

    struct stat st = {};
    const bool haveStat = (::fstatat(dupFd, basename.c_str(), &st, 0) == 0);
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->dirPortalFd.reset(dupFd);
        impl_->dirPortalBasename = std::move(basename);
        if (haveStat) {
            // Re-anchor baseline identity so synthetic FUSE inode changes do not trigger a
            // spurious Rotated event.
            impl_->baselineIdentity = statToIdentity(st);
            impl_->baselineValid = true;
            impl_->deletedEmitted = false;
        }
    }

    impl_->backendKind.store(WatchBackendKind::PortalFstatPoll, std::memory_order_release);
    impl_->portalSwitchPending.store(true, std::memory_order_release);
    impl_->notifyWake();
}

void FileWatchService::setPollIntervalMs(int intervalMs) {
    if (impl_ == nullptr) {
        return;
    }
    impl_->pollIntervalMs.store(std::max(10, intervalMs), std::memory_order_release);
    impl_->notifyWake();
}

void FileWatchService::setWindowFocused(bool focused) {
    if (impl_ == nullptr) {
        return;
    }
    impl_->windowFocused.store(focused, std::memory_order_release);
    impl_->notifyWake();
}

void FileWatchService::setFollowTail(bool followTail) {
    if (impl_ == nullptr) {
        return;
    }
    impl_->followTail.store(followTail, std::memory_order_release);
    impl_->notifyWake();
}

WatchBackendKind FileWatchService::backendKind() const noexcept {
    return impl_->backendKind.load(std::memory_order_acquire);
}

bool FileWatchService::isFallbackActive() const noexcept {
    return impl_->fallbackActive.load(std::memory_order_acquire);
}

FileIdentity FileWatchService::lastIdentity() const noexcept {
    return impl_->lastIdentityCopy();
}

} // namespace qlogg::core
