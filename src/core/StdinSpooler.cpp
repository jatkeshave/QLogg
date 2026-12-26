// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/StdinSpooler.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <unistd.h>
#include <vector>

namespace qlogg::core {
namespace {

constexpr std::size_t kSpoolBufferBytes = 256ULL * 1024ULL;
constexpr const char* kTruncationWarning = "Output truncated at 4 GiB / free-space cap";

bool writeAllBytes(int fd, const std::byte* data, std::size_t len) {
    std::size_t written = 0;
    while (written < len) {
        const ssize_t n = ::write(fd, data + written, len - written);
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

std::uint64_t updateLastNewlineEnd(std::uint64_t baseOffset, const std::byte* data, std::size_t len,
                                   std::uint64_t currentBest) noexcept {
    for (std::size_t i = len; i > 0; --i) {
        if (data[i - 1] == std::byte{0x0A}) {
            return baseOffset + i;
        }
    }
    return currentBest;
}

} // namespace

bool StdinSpooler::isInteractiveTty(int fd) noexcept {
    return fd >= 0 && ::isatty(fd) == 1;
}

Result<StagedHandle> StdinSpooler::spool(int fd, const StagingOptions& options,
                                         ProgressFn onProgress, std::stop_token stopToken,
                                         IsTtyFn isTtyFn, ReadyFn onReady) {
    if (fd < 0) {
        return makeError(ErrorCode::InvalidInput, "Invalid stdin file descriptor.");
    }

    const bool isTty = isTtyFn ? isTtyFn(fd) : isInteractiveTty(fd);
    if (isTty) {
        return makeError(ErrorCode::InvalidInput,
                         "Refusing to read stdin from an interactive TTY.");
    }

    if (stopToken.stop_requested()) {
        return makeError(ErrorCode::Cancelled, "Stdin spooling cancelled.");
    }

    Result<StagingDir> stagingRes = StagingDir::create(options, "stdin", "-");
    if (!isOk(stagingRes)) {
        return getError(stagingRes);
    }
    StagingDir staging = std::get<StagingDir>(std::move(stagingRes));

    if (onReady) {
        onReady(staging.contentPath());
    }

    std::vector<std::byte> buffer(kSpoolBufferBytes);
    std::uint64_t bytesWritten = 0;
    std::uint64_t lastCompleteLineEnd = 0;
    bool hitCapOrLowSpace = false;

    while (true) {
        if (stopToken.stop_requested()) {
            staging.discard();
            return makeError(ErrorCode::Cancelled, "Stdin spooling cancelled.");
        }

        const ssize_t nRead = ::read(fd, buffer.data(), buffer.size());
        if (nRead < 0) {
            if (errno == EINTR) {
                continue;
            }
            const std::string err = std::strerror(errno);
            staging.discard();
            return makeError(ErrorCode::IoError, "read(stdin) failed: " + err);
        }
        if (nRead == 0) {
            break;
        }

        std::size_t chunkLen = static_cast<std::size_t>(nRead);

        // Enforce free disk space reserve before each write batch.
        Result<std::uint64_t> freeRes = options.statVfsFn
                                            ? options.statVfsFn(staging.dirPath())
                                            : StagingDir::queryFreeSpaceBytes(staging.dirPath());
        if (!isOk(freeRes)) {
            hitCapOrLowSpace = true;
            break;
        }
        const std::uint64_t freeBytes = std::get<std::uint64_t>(freeRes);
        if (freeBytes < options.freeReserveBytes) {
            hitCapOrLowSpace = true;
            break;
        }
        const std::uint64_t writableBySpace = freeBytes - options.freeReserveBytes;
        if (static_cast<std::uint64_t>(chunkLen) > writableBySpace) {
            chunkLen = static_cast<std::size_t>(writableBySpace);
            hitCapOrLowSpace = true;
        }

        // Enforce 4 GiB (or configured maxUncompressedBytes) cap.
        if (bytesWritten >= options.maxUncompressedBytes) {
            hitCapOrLowSpace = true;
            break;
        }
        const std::uint64_t remainingCap = options.maxUncompressedBytes - bytesWritten;
        if (static_cast<std::uint64_t>(chunkLen) > remainingCap) {
            chunkLen = static_cast<std::size_t>(remainingCap);
            hitCapOrLowSpace = true;
        }

        if (chunkLen > 0) {
            if (!writeAllBytes(staging.contentFd(), buffer.data(), chunkLen)) {
                const std::string err = std::strerror(errno);
                staging.discard();
                return makeError(ErrorCode::IoError, "write(content.log) failed: " + err);
            }
            lastCompleteLineEnd =
                updateLastNewlineEnd(bytesWritten, buffer.data(), chunkLen, lastCompleteLineEnd);
            bytesWritten += chunkLen;

            if (onProgress) {
                onProgress(bytesWritten, false);
            }
        }

        if (hitCapOrLowSpace) {
            break;
        }
    }

    if (hitCapOrLowSpace) {
        if (lastCompleteLineEnd == 0) {
            staging.discard();
            return makeError(ErrorCode::OutOfSpace,
                             "Stdin cap or free-space reserve reached before any complete line.");
        }
        (void)staging.writeMetaJson("stdin", "-", lastCompleteLineEnd, true, true);
        Result<StagedHandle> handleRes = staging.finalize(
            lastCompleteLineEnd, true, true, std::vector<std::string>{kTruncationWarning});
        if (isOk(handleRes) && onProgress) {
            onProgress(lastCompleteLineEnd, true);
        }
        return handleRes;
    }

    (void)staging.writeMetaJson("stdin", "-", bytesWritten, true, false);
    Result<StagedHandle> handleRes = staging.finalize(bytesWritten, true, false, {});
    if (isOk(handleRes) && onProgress) {
        onProgress(bytesWritten, true);
    }
    return handleRes;
}

} // namespace qlogg::core
