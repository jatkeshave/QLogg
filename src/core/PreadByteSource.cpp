// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/PreadByteSource.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <unistd.h>

namespace qlogg::core {
namespace {

ErrorCode errnoToErrorCode(int err) noexcept {
    switch (err) {
    case ENOENT:
    case ENOTDIR:
        return ErrorCode::NotFound;
    case EACCES:
    case EPERM:
        return ErrorCode::PermissionDenied;
    default:
        return ErrorCode::IoError;
    }
}

Error makeErrnoError(const std::string& context, int err) {
    return makeError(errnoToErrorCode(err), context + ": " + std::strerror(err));
}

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

Result<std::size_t> preadExactOrEof(int fd, std::span<std::byte> out, ByteOffset offset) {
    std::size_t totalRead = 0;
    while (totalRead < out.size()) {
        const std::uint64_t currentOffset = offset + totalRead;
        if (currentOffset > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) {
            return makeError(ErrorCode::IoError, "pread offset exceeds off_t range.");
        }
        const ssize_t n = ::pread(fd, out.data() + totalRead, out.size() - totalRead,
                                  static_cast<off_t>(currentOffset));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return makeErrnoError("pread failed", errno);
        }
        if (n == 0) {
            break;
        }
        totalRead += static_cast<std::size_t>(n);
    }
    return totalRead;
}

Result<UniqueFd> openRegularHost(const char* path) {
    int rawFd = -1;
    do {
        rawFd = ::open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    } while (rawFd < 0 && errno == EINTR);

    if (rawFd < 0) {
        return makeErrnoError("open failed", errno);
    }

    UniqueFd fd(rawFd);
    struct stat st = {};
    if (::fstat(fd.get(), &st) < 0) {
        return makeErrnoError("fstat failed", errno);
    }
    if (!S_ISREG(st.st_mode)) {
        return makeError(ErrorCode::UnsupportedFormat, "Target path is not a regular file.");
    }
    return fd;
}

Result<UniqueFd> openRegularAt(int dirFd, const char* basename) {
    if (dirFd < 0 || basename == nullptr || basename[0] == '\0') {
        return makeError(ErrorCode::InvalidInput, "Invalid directory fd or basename.");
    }

    int rawFd = -1;
    do {
        rawFd = ::openat(dirFd, basename, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    } while (rawFd < 0 && errno == EINTR);

    if (rawFd < 0) {
        return makeErrnoError("openat failed", errno);
    }

    UniqueFd fd(rawFd);
    struct stat st = {};
    if (::fstat(fd.get(), &st) < 0) {
        return makeErrnoError("fstat failed", errno);
    }
    if (!S_ISREG(st.st_mode)) {
        return makeError(ErrorCode::UnsupportedFormat, "Target entry is not a regular file.");
    }
    return fd;
}

class PreadSequentialCursor final : public ISequentialCursor {
public:
    PreadSequentialCursor(std::shared_ptr<const UniqueFd> fd, ByteOffset startOffset)
        : fd_(std::move(fd)), pos_(startOffset) {}

    Result<std::size_t> readNext(std::span<std::byte> out) override {
        if (fd_ == nullptr || !fd_->isValid()) {
            return makeError(ErrorCode::IoError, "Sequential cursor descriptor is invalid.");
        }
        if (out.empty()) {
            return std::size_t{0};
        }
        Result<std::size_t> res = preadExactOrEof(fd_->get(), out, pos_);
        if (!isOk(res)) {
            return getError(res);
        }
        const std::size_t bytes = std::get<std::size_t>(res);
        pos_ += bytes;
        return bytes;
    }

    [[nodiscard]] ByteOffset position() const override {
        return pos_;
    }

private:
    std::shared_ptr<const UniqueFd> fd_;
    ByteOffset pos_ = 0;
};

} // namespace

PreadByteSource::PreadByteSource(std::string path, TabId tabId, ChunkCacheCoordinator& cache)
    : path_(std::move(path)), tabId_(tabId), cache_(cache) {
    (void)reopenHostPath();
}

Result<std::unique_ptr<PreadByteSource>> PreadByteSource::open(std::string path, TabId tabId,
                                                               ChunkCacheCoordinator& cache) {
    auto source = std::make_unique<PreadByteSource>(std::move(path), tabId, cache);
    if (!source->isOpen()) {
        return source->lastOpenError();
    }
    return source;
}

std::uint64_t PreadByteSource::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return identity_.size;
}

Result<std::uint64_t> PreadByteSource::refreshSize() {
    Result<std::shared_ptr<const UniqueFd>> fdRes = acquirePrimaryFd();
    if (!isOk(fdRes)) {
        return getError(fdRes);
    }
    std::shared_ptr<const UniqueFd> fd = std::get<std::shared_ptr<const UniqueFd>>(fdRes);

    struct stat st = {};
    if (::fstat(fd->get(), &st) < 0) {
        return makeErrnoError("fstat failed", errno);
    }
    const FileIdentity updated = statToIdentity(st);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (primaryFd_ == fd) {
            identity_.size = updated.size;
            identity_.mtimeNs = updated.mtimeNs;
        }
    }
    return updated.size;
}

Result<std::size_t> PreadByteSource::readSpan(ByteOffset offset, std::span<std::byte> out) {
    if (out.empty()) {
        return std::size_t{0};
    }

    std::size_t copied = 0;
    while (copied < out.size()) {
        const ByteOffset curOffset = offset + copied;
        const ByteOffset aligned = (curOffset / kChunkBytes) * kChunkBytes;
        const std::size_t inChunkOffset = static_cast<std::size_t>(curOffset - aligned);

        Result<std::shared_ptr<const ChunkBuffer>> chunkRes = readChunk(aligned);
        if (!isOk(chunkRes)) {
            if (copied > 0) {
                return copied;
            }
            return getError(chunkRes);
        }

        const std::shared_ptr<const ChunkBuffer>& chunk =
            std::get<std::shared_ptr<const ChunkBuffer>>(chunkRes);
        if (chunk == nullptr || inChunkOffset >= chunk->validBytes) {
            break;
        }

        const std::size_t avail = chunk->validBytes - inChunkOffset;
        const std::size_t toCopy = std::min(avail, out.size() - copied);
        std::memcpy(out.data() + copied, chunk->data.data() + inChunkOffset, toCopy);
        copied += toCopy;

        if (chunk->validBytes < kChunkBytes) {
            break;
        }
    }
    return copied;
}

Result<std::shared_ptr<const ChunkBuffer>> PreadByteSource::readChunk(ByteOffset alignedOffset) {
    const ByteOffset aligned = (alignedOffset / kChunkBytes) * kChunkBytes;
    Result<std::shared_ptr<const UniqueFd>> fdRes = acquirePrimaryFd();
    if (!isOk(fdRes)) {
        return getError(fdRes);
    }
    std::shared_ptr<const UniqueFd> fd = std::get<std::shared_ptr<const UniqueFd>>(fdRes);

    return cache_.acquireOrLoad(
        tabId_, aligned, [fd](ByteOffset off) -> Result<std::shared_ptr<ChunkBuffer>> {
            auto buffer = std::make_shared<ChunkBuffer>();
            buffer->data.resize(kChunkBytes);
            Result<std::size_t> readRes =
                preadExactOrEof(fd->get(), std::span<std::byte>(buffer->data), off);
            if (!isOk(readRes)) {
                return getError(readRes);
            }
            const std::size_t bytes = std::get<std::size_t>(readRes);
            buffer->validBytes = bytes;
            if (bytes < kChunkBytes) {
                buffer->data.resize(bytes);
            }
            return buffer;
        });
}

Result<std::unique_ptr<ISequentialCursor>>
PreadByteSource::openSequentialCursor(ByteOffset startOffset) {
    std::shared_ptr<const UniqueFd> primaryCopy;
    std::shared_ptr<const UniqueFd> seqCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (primaryFd_ == nullptr || !primaryFd_->isValid()) {
            return makeError(ErrorCode::IoError, "Byte source is not open.");
        }
        seqCopy = sequentialFd_;
        primaryCopy = primaryFd_;
    }

    if (seqCopy == nullptr || !seqCopy->isValid()) {
        // Open an independent read-only description pointing to the exact same inode so
        // POSIX_FADV_SEQUENTIAL never alters the primary random-access fd and remains valid
        // even if the file is unlinked mid-scan.
        const std::string procFdPath = "/proc/self/fd/" + std::to_string(primaryCopy->get());
        Result<UniqueFd> opened = openRegularHost(procFdPath.c_str());
        if (!isOk(opened)) {
            opened = openRegularHost(path_.c_str());
        }
        if (!isOk(opened)) {
            return getError(opened);
        }

        UniqueFd newSeqFd = std::get<UniqueFd>(std::move(opened));
        (void)::posix_fadvise(newSeqFd.get(), 0, 0, POSIX_FADV_SEQUENTIAL);
        auto candidate = std::make_shared<const UniqueFd>(std::move(newSeqFd));

        std::lock_guard<std::mutex> lock(mutex_);
        // mutex_ was released above, so reopenHostPath() may replace primaryFd_ concurrently.
        // cppcheck-suppress knownConditionTrueFalse
        if (primaryFd_ == primaryCopy) {
            if (sequentialFd_ == nullptr || !sequentialFd_->isValid()) {
                sequentialFd_ = candidate;
            }
            seqCopy = sequentialFd_;
        } else {
            seqCopy = candidate;
        }
    }

    return std::unique_ptr<ISequentialCursor>(
        std::make_unique<PreadSequentialCursor>(std::move(seqCopy), startOffset));
}

Result<> PreadByteSource::reopenHostPath() {
    Result<UniqueFd> fdRes = openRegularHost(path_.c_str());
    if (!isOk(fdRes)) {
        std::lock_guard<std::mutex> lock(mutex_);
        lastOpenError_ = getError(fdRes);
        return lastOpenError_;
    }

    UniqueFd fd = std::get<UniqueFd>(std::move(fdRes));
    Result<> installRes;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        installRes = installOpenedFdLocked(std::move(fd));
    }
    if (isOk(installRes)) {
        cache_.clearTab(tabId_);
    }
    return installRes;
}

Result<> PreadByteSource::reopenFromDirectory(int dirFd, const char* basename) {
    Result<UniqueFd> fdRes = openRegularAt(dirFd, basename);
    if (!isOk(fdRes)) {
        std::lock_guard<std::mutex> lock(mutex_);
        lastOpenError_ = getError(fdRes);
        return lastOpenError_;
    }

    UniqueFd fd = std::get<UniqueFd>(std::move(fdRes));
    Result<> installRes;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        installRes = installOpenedFdLocked(std::move(fd));
    }
    if (isOk(installRes)) {
        cache_.clearTab(tabId_);
    }
    return installRes;
}

FileIdentity PreadByteSource::fileIdentity() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return identity_;
}

std::string_view PreadByteSource::path() const noexcept {
    return path_;
}

bool PreadByteSource::isOpen() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return primaryFd_ != nullptr && primaryFd_->isValid();
}

Error PreadByteSource::lastOpenError() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastOpenError_;
}

std::weak_ptr<const UniqueFd> PreadByteSource::sequentialFdWeakForTesting() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sequentialFd_;
}

Result<> PreadByteSource::installOpenedFdLocked(UniqueFd fd) {
    struct stat st = {};
    if (::fstat(fd.get(), &st) < 0) {
        lastOpenError_ = makeErrnoError("fstat failed", errno);
        return lastOpenError_;
    }
    if (!S_ISREG(st.st_mode)) {
        lastOpenError_ = makeError(ErrorCode::UnsupportedFormat, "Target is not a regular file.");
        return lastOpenError_;
    }
    (void)::posix_fadvise(fd.get(), 0, 0, POSIX_FADV_NORMAL);

    primaryFd_ = std::make_shared<const UniqueFd>(std::move(fd));
    // Dropping our shared_ptr allows active cursors to finish reading the old inode before close.
    sequentialFd_.reset();
    identity_ = statToIdentity(st);
    lastOpenError_ = Error{};
    return std::monostate{};
}

Result<std::shared_ptr<const UniqueFd>> PreadByteSource::acquirePrimaryFd() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (primaryFd_ == nullptr || !primaryFd_->isValid()) {
        if (lastOpenError_.code != ErrorCode::Ok) {
            return lastOpenError_;
        }
        return makeError(ErrorCode::IoError, "Byte source is not open.");
    }
    return primaryFd_;
}

} // namespace qlogg::core
