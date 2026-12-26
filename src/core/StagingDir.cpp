// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/StagingDir.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sstream>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <utility>

namespace qlogg::core {
namespace {

std::atomic<std::uint64_t> gStagingCounter{1};

std::string jsonEscape(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (char raw : value) {
        const auto ch = static_cast<unsigned char>(raw);
        switch (ch) {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (ch < 0x20U) {
                char buf[7];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(ch));
                out += buf;
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    return out;
}

std::int64_t epochMillisecondsNow() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

UniqueFd tryAcquireExclusiveLock(const std::filesystem::path& lockPath, bool createIfMissing) {
    const int flags = O_RDWR | O_CLOEXEC | (createIfMissing ? O_CREAT : 0);
    const int rawFd = ::open(lockPath.c_str(), flags, 0600);
    if (rawFd < 0) {
        return UniqueFd{};
    }
    UniqueFd fd(rawFd);
    if (::flock(fd.get(), LOCK_EX | LOCK_NB) < 0) {
        return UniqueFd{};
    }
    return fd;
}

bool writeAllFd(int fd, std::string_view data) {
    std::size_t written = 0;
    while (written < data.size()) {
        const ssize_t n = ::write(fd, data.data() + written, data.size() - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        written += static_cast<std::size_t>(n);
    }
    return true;
}

bool endsWith(std::string_view str, std::string_view suffix) noexcept {
    return str.size() >= suffix.size() &&
           str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

StagingDir::~StagingDir() {
    if (active_) {
        discard();
    }
}

StagingDir::StagingDir(StagingDir&& other) noexcept
    : dirPath_(std::move(other.dirPath_)), contentPath_(std::move(other.contentPath_)),
      metaPath_(std::move(other.metaPath_)), lockFd_(std::move(other.lockFd_)),
      contentFd_(std::move(other.contentFd_)), active_(std::exchange(other.active_, false)) {}

StagingDir& StagingDir::operator=(StagingDir&& other) noexcept {
    if (this != &other) {
        if (active_) {
            discard();
        }
        dirPath_ = std::move(other.dirPath_);
        contentPath_ = std::move(other.contentPath_);
        metaPath_ = std::move(other.metaPath_);
        lockFd_ = std::move(other.lockFd_);
        contentFd_ = std::move(other.contentFd_);
        active_ = std::exchange(other.active_, false);
    }
    return *this;
}

std::filesystem::path StagingDir::defaultBaseDir() {
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg != nullptr && xdg[0] != '\0') {
        return std::filesystem::path(xdg) / "qlogg" / "extracted";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        return std::filesystem::path(home) / ".cache" / "qlogg" / "extracted";
    }
    return std::filesystem::temp_directory_path() / "qlogg" / "extracted";
}

Result<std::uint64_t> StagingDir::queryFreeSpaceBytes(const std::filesystem::path& path) {
    struct statvfs vfs = {};
    std::filesystem::path probe = path;
    std::error_code ec;
    while (!probe.empty() && !std::filesystem::exists(probe, ec)) {
        const auto parent = probe.parent_path();
        if (parent == probe) {
            break;
        }
        probe = parent;
    }
    if (probe.empty()) {
        probe = "/";
    }
    if (::statvfs(probe.c_str(), &vfs) < 0) {
        return makeError(ErrorCode::IoError,
                         std::string("statvfs failed: ") + std::strerror(errno));
    }
    const std::uint64_t blockSize = (vfs.f_frsize > 0) ? static_cast<std::uint64_t>(vfs.f_frsize)
                                                       : static_cast<std::uint64_t>(vfs.f_bsize);
    return static_cast<std::uint64_t>(vfs.f_bavail) * blockSize;
}

Result<std::string> StagingDir::generateHexUuid() {
    std::array<unsigned char, 16> bytes{};
    std::size_t filled = 0;
    while (filled < bytes.size()) {
        const ssize_t n = ::getrandom(bytes.data() + filled, bytes.size() - filled, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            // Fallback to /dev/urandom if getrandom() is unavailable.
            UniqueFd urandom(::open("/dev/urandom", O_RDONLY | O_CLOEXEC));
            if (!urandom.isValid()) {
                return makeError(ErrorCode::IoError,
                                 std::string("Failed to read randomness: ") + std::strerror(errno));
            }
            while (filled < bytes.size()) {
                const ssize_t r =
                    ::read(urandom.get(), bytes.data() + filled, bytes.size() - filled);
                if (r < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    return makeError(ErrorCode::IoError, "Failed to read /dev/urandom.");
                }
                if (r == 0) {
                    return makeError(ErrorCode::IoError, "Unexpected EOF from /dev/urandom.");
                }
                filled += static_cast<std::size_t>(r);
            }
            break;
        }
        filled += static_cast<std::size_t>(n);
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(bytes.size() * 2);
    for (unsigned char b : bytes) {
        hex.push_back(kHex[(b >> 4U) & 0x0FU]);
        hex.push_back(kHex[b & 0x0FU]);
    }
    return hex;
}

std::uint64_t StagingDir::directorySizeBytes(const std::filesystem::path& dir) {
    std::uint64_t total = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (ec) {
            break;
        }
        if (entry.is_regular_file(ec) && !ec) {
            total += entry.file_size(ec);
        }
    }
    return total;
}

Result<std::size_t> StagingDir::cleanupOrphans(const std::filesystem::path& baseDir,
                                               std::chrono::seconds tmpGracePeriod) {
    std::error_code ec;
    if (!std::filesystem::exists(baseDir, ec)) {
        return std::size_t{0};
    }

    std::size_t removed = 0;
    const auto now = std::filesystem::file_time_type::clock::now();

    for (const auto& entry : std::filesystem::directory_iterator(baseDir, ec)) {
        if (ec) {
            break;
        }
        if (!entry.is_directory(ec) || ec) {
            continue;
        }

        const std::filesystem::path dir = entry.path();
        const std::string name = dir.filename().string();
        const bool isTmp = endsWith(name, ".tmp");

        if (isTmp) {
            const auto mtime = std::filesystem::last_write_time(dir, ec);
            if (!ec && (now - mtime) < tmpGracePeriod) {
                continue;
            }
        }

        const std::filesystem::path lockPath = dir / ".lock";
        UniqueFd lockFd;
        if (std::filesystem::exists(lockPath, ec)) {
            lockFd = tryAcquireExclusiveLock(lockPath, false);
            if (!lockFd.isValid()) {
                // Active lock held by a live tab (or inaccessible).
                continue;
            }
        }

        std::filesystem::remove_all(dir, ec);
        if (!ec) {
            ++removed;
        }
    }
    return removed;
}

Result<std::uint64_t> StagingDir::evictToQuota(std::uint64_t targetQuotaBytes,
                                               const std::filesystem::path& baseDir) {
    std::error_code ec;
    if (!std::filesystem::exists(baseDir, ec)) {
        return std::uint64_t{0};
    }

    struct Candidate {
        std::filesystem::path dir;
        std::uint64_t sizeBytes = 0;
        std::filesystem::file_time_type mtime{};
    };

    std::vector<Candidate> candidates;
    std::uint64_t totalBytes = 0;

    for (const auto& entry : std::filesystem::directory_iterator(baseDir, ec)) {
        if (ec) {
            break;
        }
        if (!entry.is_directory(ec) || ec) {
            continue;
        }
        const std::filesystem::path dir = entry.path();
        const std::string name = dir.filename().string();
        if (endsWith(name, ".tmp")) {
            continue;
        }
        const std::uint64_t size = directorySizeBytes(dir);
        const auto mtime = std::filesystem::last_write_time(dir, ec);
        totalBytes += size;
        candidates.push_back(Candidate{dir, size, mtime});
    }

    if (totalBytes <= targetQuotaBytes) {
        return totalBytes;
    }

    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) { return a.mtime < b.mtime; });

    for (const Candidate& cand : candidates) {
        if (totalBytes <= targetQuotaBytes) {
            break;
        }
        const std::filesystem::path lockPath = cand.dir / ".lock";
        UniqueFd lockFd;
        if (std::filesystem::exists(lockPath, ec)) {
            lockFd = tryAcquireExclusiveLock(lockPath, false);
            if (!lockFd.isValid()) {
                continue;
            }
        }
        std::filesystem::remove_all(cand.dir, ec);
        if (!ec) {
            totalBytes = (totalBytes >= cand.sizeBytes) ? (totalBytes - cand.sizeBytes) : 0;
        }
    }
    return totalBytes;
}

Result<StagingDir> StagingDir::create(const StagingOptions& options, std::string_view originalName,
                                      std::string_view sourcePath) {
    const std::filesystem::path baseDir =
        options.baseDir.empty() ? defaultBaseDir() : options.baseDir;

    std::error_code ec;
    std::filesystem::create_directories(baseDir, ec);
    if (ec) {
        return makeError(ErrorCode::IoError,
                         "Failed to create staging base directory: " + ec.message());
    }

    (void)cleanupOrphans(baseDir);

    Result<std::uint64_t> evictRes = evictToQuota(options.cacheQuotaBytes, baseDir);
    if (isOk(evictRes)) {
        const std::uint64_t resident = std::get<std::uint64_t>(evictRes);
        if (options.cacheQuotaBytes > 0 && resident >= options.cacheQuotaBytes) {
            return makeError(ErrorCode::OutOfSpace,
                             "Locked open tabs already fill the staging cache quota.");
        }
    }

    Result<std::uint64_t> freeRes =
        options.statVfsFn ? options.statVfsFn(baseDir) : queryFreeSpaceBytes(baseDir);
    if (!isOk(freeRes)) {
        return getError(freeRes);
    }
    const std::uint64_t freeBytes = std::get<std::uint64_t>(freeRes);
    if (freeBytes < options.freeReserveBytes) {
        return makeError(ErrorCode::OutOfSpace,
                         "Insufficient free disk space below staging reserve.");
    }

    Result<std::string> uuidRes = generateHexUuid();
    if (!isOk(uuidRes)) {
        return getError(uuidRes);
    }

    const std::uint64_t counter = gStagingCounter.fetch_add(1, std::memory_order_relaxed);
    const std::string finalName = std::to_string(::getpid()) + "-" + std::to_string(counter) + "-" +
                                  std::get<std::string>(uuidRes);
    const std::filesystem::path tmpDir = baseDir / (finalName + ".tmp");
    const std::filesystem::path finalDir = baseDir / finalName;

    if (::mkdir(tmpDir.c_str(), 0700) < 0) {
        return makeError(ErrorCode::IoError,
                         std::string("mkdir staging .tmp failed: ") + std::strerror(errno));
    }

    StagingDir staging;
    staging.dirPath_ = tmpDir;
    staging.contentPath_ = tmpDir / "content.log";
    staging.metaPath_ = tmpDir / "meta.json";
    staging.active_ = true;

    const std::filesystem::path tmpLockPath = tmpDir / ".lock";
    staging.lockFd_ = tryAcquireExclusiveLock(tmpLockPath, true);
    if (!staging.lockFd_.isValid()) {
        staging.discard();
        return makeError(ErrorCode::IoError, "Failed to acquire staging directory flock.");
    }

    const int rawContentFd =
        ::open(staging.contentPath_.c_str(), O_CREAT | O_RDWR | O_TRUNC | O_CLOEXEC, 0600);
    if (rawContentFd < 0) {
        const std::string err = std::strerror(errno);
        staging.discard();
        return makeError(ErrorCode::IoError, "Failed to create content.log: " + err);
    }
    staging.contentFd_.reset(rawContentFd);

    Result<> metaRes = staging.writeMetaJson(originalName, sourcePath, 0, false, false);
    if (!isOk(metaRes)) {
        staging.discard();
        return getError(metaRes);
    }

    // Atomically publish the directory while holding flock() on .lock (lock follows inode).
    std::filesystem::rename(tmpDir, finalDir, ec);
    if (ec) {
        const std::string err = ec.message();
        staging.discard();
        return makeError(ErrorCode::IoError, "Failed to rename staging directory: " + err);
    }

    staging.dirPath_ = finalDir;
    staging.contentPath_ = finalDir / "content.log";
    staging.metaPath_ = finalDir / "meta.json";
    return staging;
}

Result<> StagingDir::writeMetaJson(std::string_view originalName, std::string_view sourcePath,
                                   std::uint64_t bytesWritten, bool isComplete, bool truncated) {
    if (!active_) {
        return makeError(ErrorCode::InvalidInput, "StagingDir is not active.");
    }

    std::ostringstream oss;
    oss << "{\n"
        << "  \"originalName\": \"" << jsonEscape(originalName) << "\",\n"
        << "  \"sourcePath\": \"" << jsonEscape(sourcePath) << "\",\n"
        << "  \"createdEpochMs\": " << epochMillisecondsNow() << ",\n"
        << "  \"bytesWritten\": " << bytesWritten << ",\n"
        << "  \"isComplete\": " << (isComplete ? "true" : "false") << ",\n"
        << "  \"truncated\": " << (truncated ? "true" : "false") << "\n"
        << "}\n";
    const std::string json = oss.str();

    const std::filesystem::path tmpMeta = dirPath_ / "meta.json.tmp";
    const int rawFd = ::open(tmpMeta.c_str(), O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
    if (rawFd < 0) {
        return makeError(ErrorCode::IoError,
                         std::string("Failed to open meta.json.tmp: ") + std::strerror(errno));
    }
    UniqueFd fd(rawFd);
    if (!writeAllFd(fd.get(), json)) {
        std::error_code ec;
        std::filesystem::remove(tmpMeta, ec);
        return makeError(ErrorCode::IoError, "Failed to write meta.json.tmp.");
    }
    fd.reset();

    std::error_code ec;
    std::filesystem::rename(tmpMeta, metaPath_, ec);
    if (ec) {
        std::filesystem::remove(tmpMeta, ec);
        return makeError(ErrorCode::IoError, "Failed to rename meta.json: " + ec.message());
    }
    return std::monostate{};
}

Result<StagedHandle> StagingDir::finalize(std::uint64_t validBytes, bool isComplete, bool truncated,
                                          std::vector<std::string> warnings) {
    if (!active_) {
        return makeError(ErrorCode::InvalidInput, "StagingDir is not active.");
    }

    if (contentFd_.isValid()) {
        if (::ftruncate(contentFd_.get(), static_cast<off_t>(validBytes)) < 0) {
            return makeError(ErrorCode::IoError,
                             std::string("ftruncate content.log failed: ") + std::strerror(errno));
        }
        contentFd_.reset();
    }

    StagedHandle handle;
    handle.contentPath = contentPath_;
    handle.dirPath = dirPath_;
    handle.lockFd = std::move(lockFd_);
    handle.isComplete = isComplete;
    handle.truncated = truncated;
    handle.warnings = std::move(warnings);
    active_ = false;
    return handle;
}

void StagingDir::discard() noexcept {
    contentFd_.reset();
    if (!dirPath_.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(dirPath_, ec);
    }
    lockFd_.reset();
    dirPath_.clear();
    contentPath_.clear();
    metaPath_.clear();
    active_ = false;
}

} // namespace qlogg::core
