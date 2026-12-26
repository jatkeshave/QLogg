// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/ArchiveExtractor.h"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <optional>
#include <string>
#include <unistd.h>
#include <vector>

namespace qlogg::core {
namespace {

constexpr std::size_t kLibarchiveBlockBytes = 64ULL * 1024ULL;

struct ArchiveReadDeleter {
    void operator()(struct archive* a) const noexcept {
        if (a != nullptr) {
            archive_read_free(a);
        }
    }
};

using ArchivePtr = std::unique_ptr<struct archive, ArchiveReadDeleter>;

[[nodiscard]] std::string toLowerAscii(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](char ch) {
        return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
    });
    return out;
}

[[nodiscard]] bool endsWith(std::string_view str, std::string_view suffix) noexcept {
    return str.size() >= suffix.size() &&
           str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

[[nodiscard]] bool startsWith(std::string_view str, std::string_view prefix) noexcept {
    return str.size() >= prefix.size() && str.compare(0, prefix.size(), prefix) == 0;
}

constexpr std::array<std::string_view, 6> kStreamSuffixes = {".gz",  ".bz2",  ".xz",
                                                             ".zst", ".zstd", ".lzma"};
constexpr std::array<std::string_view, 7> kContainerSuffixes = {".zip", ".tar", ".tgz", ".tbz2",
                                                                ".tbz", ".txz", ".tzst"};

// True when the file name denotes a container (.zip, .tar, .tar.<filter>, or tar shorthand).
[[nodiscard]] bool hasContainerExtension(const std::filesystem::path& path) {
    const std::string name = toLowerAscii(path.filename().string());
    if (std::any_of(kContainerSuffixes.begin(), kContainerSuffixes.end(),
                    [&name](std::string_view suffix) { return endsWith(name, suffix); })) {
        return true;
    }
    return std::any_of(kStreamSuffixes.begin(), kStreamSuffixes.end(),
                       [&name](std::string_view suffix) {
                           if (!endsWith(name, suffix)) {
                               return false;
                           }
                           const std::string_view stem(name.data(), name.size() - suffix.size());
                           return endsWith(stem, ".tar");
                       });
}

[[nodiscard]] bool isUnsafeEntryPath(std::string_view entryPath) noexcept {
    if (entryPath.empty()) {
        return false;
    }
    if (entryPath.front() == '/' || entryPath.front() == '\\') {
        return true;
    }
    if (entryPath.size() >= 2U && entryPath[1] == ':' &&
        ((entryPath[0] >= 'A' && entryPath[0] <= 'Z') ||
         (entryPath[0] >= 'a' && entryPath[0] <= 'z'))) {
        return true;
    }
    std::size_t start = 0;
    while (start <= entryPath.size()) {
        std::size_t end = entryPath.find_first_of("/\\", start);
        if (end == std::string_view::npos) {
            end = entryPath.size();
        }
        if (entryPath.substr(start, end - start) == "..") {
            return true;
        }
        start = end + 1U;
    }
    return false;
}

[[nodiscard]] std::string archiveErrorText(struct archive* a) {
    const char* text = archive_error_string(a);
    return (text != nullptr) ? std::string(text) : std::string("unknown libarchive error");
}

void registerFilters(struct archive* a) {
    // ARCHIVE_WARN means an external helper program will be used; both are acceptable.
    (void)archive_read_support_filter_gzip(a);
    (void)archive_read_support_filter_bzip2(a);
    (void)archive_read_support_filter_xz(a);
    (void)archive_read_support_filter_zstd(a);
}

[[nodiscard]] Error mapOpenError(struct archive* a, const std::filesystem::path& path,
                                 bool containerExt, bool isCorruptStream = false) {
    const int err = archive_errno(a);
    if (err == ENOENT) {
        return makeError(ErrorCode::NotFound, "Archive not found: " + path.string());
    }
    if (err == EACCES || err == EPERM) {
        return makeError(ErrorCode::PermissionDenied,
                         "Permission denied opening archive: " + path.string());
    }
    if (err == EIO || err == ENOMEM || err == EMFILE || err == ENFILE || err == ENAMETOOLONG ||
        err == ELOOP || err == EISDIR || err == ENOTDIR) {
        return makeError(ErrorCode::IoError, "Failed to open archive: " + archiveErrorText(a));
    }
    if (containerExt || isCorruptStream) {
        return makeError(ErrorCode::ArchiveCorrupt,
                         "Corrupt or unreadable archive: " + archiveErrorText(a));
    }
    return makeError(ErrorCode::UnsupportedFormat,
                     "Unsupported archive format: " + archiveErrorText(a));
}

struct FilterProbe {
    int outerFilterCode = ARCHIVE_FILTER_NONE;
    int filterCount = 1;
};

// Opens a throwaway handle with format_raw + format_empty so libarchive's filter bidding always
// runs without failing on non-container streams, letting us verify the exact filter chain before
// deciding whether archive_read_support_format_raw() may be enabled on the real reader.
[[nodiscard]] Result<FilterProbe> probeFilters(const std::filesystem::path& path,
                                               bool containerExt) {
    ArchivePtr probe(archive_read_new());
    if (!probe) {
        return makeError(ErrorCode::IoError, "archive_read_new() failed.");
    }
    registerFilters(probe.get());
    (void)archive_read_support_format_raw(probe.get());
    (void)archive_read_support_format_empty(probe.get());
    if (archive_read_open_filename(probe.get(), path.c_str(), kLibarchiveBlockBytes) !=
        ARCHIVE_OK) {
        return mapOpenError(probe.get(), path, containerExt, true);
    }
    FilterProbe result;
    result.filterCount = archive_filter_count(probe.get());
    result.outerFilterCode = archive_filter_code(probe.get(), 0);
    return result;
}

bool writeAllBytes(int fd, const char* data, std::size_t len) {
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

[[nodiscard]] std::uint64_t lastNewlineEnd(std::uint64_t baseOffset, const char* data,
                                           std::size_t len, std::uint64_t currentBest) noexcept {
    for (std::size_t i = len; i > 0; --i) {
        if (data[i - 1U] == '\n') {
            return baseOffset + i;
        }
    }
    return currentBest;
}

[[nodiscard]] bool isZipFormat(struct archive* a) noexcept {
    return (archive_format(a) & ARCHIVE_FORMAT_BASE_MASK) == ARCHIVE_FORMAT_ZIP;
}

enum class StopReason : std::uint8_t {
    None,
    CapReached,
    LowDisk,
    StreamError,
};

} // namespace

bool ArchiveExtractor::isSupportedArchivePath(const std::filesystem::path& path) {
    const std::string name = toLowerAscii(path.filename().string());
    return std::any_of(kContainerSuffixes.begin(), kContainerSuffixes.end(),
                       [&name](std::string_view suffix) {
                           return endsWith(name, suffix) && name.size() > suffix.size();
                       }) ||
           std::any_of(kStreamSuffixes.begin(), kStreamSuffixes.end(),
                       [&name](std::string_view suffix) {
                           return endsWith(name, suffix) && name.size() > suffix.size();
                       });
}

ArchiveNoticeSeverity ArchiveExtractor::noticeSeverity(std::string_view notice) noexcept {
    if (startsWith(notice, kArchiveMultiEntryInfoPrefix) ||
        startsWith(notice, kArchiveHighRatioInfoPrefix)) {
        return ArchiveNoticeSeverity::Info;
    }
    return ArchiveNoticeSeverity::Warning;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): linear libarchive state machine.
Result<StagedHandle> ArchiveExtractor::extract(const std::filesystem::path& path,
                                               const StagingOptions& options, ProgressFn onProgress,
                                               std::stop_token stopToken, ReadyFn onReady) {
    if (stopToken.stop_requested()) {
        return makeError(ErrorCode::Cancelled, "Archive extraction cancelled.");
    }

    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::exists(status)) {
        return makeError(ErrorCode::NotFound, "Archive not found: " + path.string());
    }
    if (std::filesystem::is_directory(status)) {
        return makeError(ErrorCode::InvalidInput, "Archive path is a directory: " + path.string());
    }

    const bool containerExt = hasContainerExtension(path);
    Result<FilterProbe> probeRes = probeFilters(path, containerExt);
    if (!isOk(probeRes)) {
        return getError(probeRes);
    }
    const FilterProbe probe = std::get<FilterProbe>(probeRes);
    // Raw format is gated to single-layer non-container compressed streams only, so corrupt
    // .tar/.zip files and unsupported formats never surface as a synthetic "data" entry.
    const bool allowRaw =
        !containerExt && probe.outerFilterCode != ARCHIVE_FILTER_NONE && probe.filterCount == 2;

    ArchivePtr archive(archive_read_new());
    if (!archive) {
        return makeError(ErrorCode::IoError, "archive_read_new() failed.");
    }
    struct archive* a = archive.get();
    registerFilters(a);
    (void)archive_read_support_format_tar(a);
    (void)archive_read_support_format_zip(a);
    if (allowRaw) {
        (void)archive_read_support_format_raw(a);
    }
    if (archive_read_open_filename(a, path.c_str(), kLibarchiveBlockBytes) != ARCHIVE_OK) {
        return mapOpenError(a, path, containerExt, allowRaw);
    }

    // ---- Header scan: skip leading directory/symlink entries, find first regular file. ----
    std::size_t headersInspected = 0;
    struct archive_entry* entry = nullptr;
    std::string entryName;
    while (true) {
        if (stopToken.stop_requested()) {
            return makeError(ErrorCode::Cancelled, "Archive extraction cancelled.");
        }
        const int rc = archive_read_next_header(a, &entry);
        if (rc == ARCHIVE_EOF) {
            return makeError(ErrorCode::UnsupportedFormat,
                             "Archive contains no regular file entries.");
        }
        if (rc != ARCHIVE_OK && rc != ARCHIVE_WARN) {
            if (headersInspected == 0U && !containerExt && !allowRaw) {
                return makeError(ErrorCode::UnsupportedFormat,
                                 "Unsupported archive format: " + archiveErrorText(a));
            }
            return makeError(ErrorCode::ArchiveCorrupt,
                             "Corrupt or unreadable archive: " + archiveErrorText(a));
        }
        ++headersInspected;
        if (headersInspected > kMaxHeaderEntries) {
            return makeError(ErrorCode::ArchiveCapExceeded,
                             "Archive exceeds the 1,024 header-entry inspection cap.");
        }

        const char* rawName = archive_entry_pathname(entry);
        if (rawName == nullptr) {
            rawName = archive_entry_pathname_utf8(entry);
        }
        const std::string_view name = (rawName != nullptr) ? rawName : "";
        if (isUnsafeEntryPath(name)) {
            return makeError(ErrorCode::InvalidInput,
                             "Archive entry path traversal rejected: '" + std::string(name) + "'.");
        }

        const auto fileType = archive_entry_filetype(entry);
        const bool isRegular = fileType == AE_IFREG && archive_entry_hardlink(entry) == nullptr;
        if (isRegular) {
            if (archive_entry_is_encrypted(entry) != 0 ||
                archive_entry_is_data_encrypted(entry) != 0 ||
                archive_entry_is_metadata_encrypted(entry) != 0) {
                return makeError(ErrorCode::UnsupportedFormat,
                                 "Encrypted archive entries are not supported: '" +
                                     std::string(name) + "'.");
            }
            entryName = std::string(name);
            break;
        }
        // Directory, symlink, hardlink, or special entry: skip its data (if any).
        (void)archive_read_data_skip(a);
    }

    const bool zipFormat = isZipFormat(a);
    const la_int64_t entryStartFilterBytes = archive_filter_bytes(a, -1);

    // ---- Create staging directory (checks quota, locked tabs, and free-space reserve). ----
    const std::string originalName = path.filename().string();
    std::filesystem::path absSource = std::filesystem::absolute(path, ec);
    if (ec) {
        absSource = path;
    }
    const std::string sourcePath = absSource.string();

    Result<StagingDir> stagingRes = StagingDir::create(options, originalName, sourcePath);
    if (!isOk(stagingRes)) {
        return getError(stagingRes);
    }
    StagingDir staging = std::get<StagingDir>(std::move(stagingRes));
    if (onReady) {
        onReady(staging.contentPath());
    }

    // ---- Stream the selected entry into content.log via archive_read_data_block(). ----
    // Using archive_read_data_block() avoids archive_read_data()'s multi-block fill loop so any
    // decompressed prefix blocks preceding a truncated-stream EOF are preserved cleanly.
    std::vector<std::string> warnings;
    std::uint64_t bytesWritten = 0;
    std::uint64_t lastCompleteLineEnd = 0;
    bool ratioWarned = false;
    StopReason stopReason = StopReason::None;
    std::string streamErrorText;

    while (true) {
        if (stopToken.stop_requested()) {
            staging.discard();
            return makeError(ErrorCode::Cancelled, "Archive extraction cancelled.");
        }
        const void* blockPtr = nullptr;
        std::size_t blockSize = 0U;
        la_int64_t blockOffset = 0;
        const int drc = archive_read_data_block(a, &blockPtr, &blockSize, &blockOffset);
        if (drc == ARCHIVE_EOF) {
            break;
        }
        if (drc == ARCHIVE_RETRY) {
            continue;
        }
        if (drc != ARCHIVE_OK && drc != ARCHIVE_WARN) {
            stopReason = StopReason::StreamError;
            streamErrorText = archiveErrorText(a);
            break;
        }
        if (blockSize == 0U || blockPtr == nullptr) {
            continue;
        }
        const auto* blockData = static_cast<const char*>(blockPtr);
        std::size_t chunkLen = blockSize;

        const Result<std::uint64_t> freeRes =
            options.statVfsFn ? options.statVfsFn(staging.dirPath())
                              : StagingDir::queryFreeSpaceBytes(staging.dirPath());
        if (!isOk(freeRes) || std::get<std::uint64_t>(freeRes) < options.freeReserveBytes) {
            stopReason = StopReason::LowDisk;
            break;
        }
        const std::uint64_t writableBySpace =
            std::get<std::uint64_t>(freeRes) - options.freeReserveBytes;
        if (static_cast<std::uint64_t>(chunkLen) > writableBySpace) {
            chunkLen = static_cast<std::size_t>(writableBySpace);
            stopReason = StopReason::LowDisk;
        }

        if (bytesWritten >= options.maxUncompressedBytes) {
            stopReason = StopReason::CapReached;
            break;
        }
        const std::uint64_t remainingCap = options.maxUncompressedBytes - bytesWritten;
        if (static_cast<std::uint64_t>(chunkLen) > remainingCap) {
            chunkLen = static_cast<std::size_t>(remainingCap);
            stopReason = StopReason::CapReached;
        }

        if (chunkLen > 0U) {
            if (!writeAllBytes(staging.contentFd(), blockData, chunkLen)) {
                const std::string err = std::strerror(errno);
                staging.discard();
                return makeError(ErrorCode::IoError, "write(content.log) failed: " + err);
            }
            lastCompleteLineEnd =
                lastNewlineEnd(bytesWritten, blockData, chunkLen, lastCompleteLineEnd);
            bytesWritten += chunkLen;
            if (onProgress) {
                onProgress(bytesWritten, false);
            }
        }

        if (!ratioWarned && bytesWritten >= kRatioCheckThresholdBytes) {
            const la_int64_t filterBytes = archive_filter_bytes(a, -1);
            const la_int64_t compressed =
                zipFormat ? (filterBytes - entryStartFilterBytes) : filterBytes;
            if (compressed > 0) {
                const double ratio =
                    static_cast<double>(bytesWritten) / static_cast<double>(compressed);
                if (ratio > kHighRatioWarningThreshold) {
                    ratioWarned = true;
                    warnings.push_back(std::string(kArchiveHighRatioInfoPrefix) +
                                       " (over 200:1); extraction continues within the 4 GiB "
                                       "and free-space limits.");
                }
            }
        }

        if (stopReason != StopReason::None) {
            break;
        }
    }

    if (stopReason != StopReason::None) {
        if (lastCompleteLineEnd == 0U) {
            staging.discard();
            switch (stopReason) {
            case StopReason::LowDisk:
                return makeError(ErrorCode::OutOfSpace,
                                 "Free-space reserve reached before any complete line.");
            case StopReason::CapReached:
                return makeError(ErrorCode::ArchiveCapExceeded,
                                 "Uncompressed size cap reached before any complete line.");
            case StopReason::StreamError:
            case StopReason::None:
                break;
            }
            return makeError(ErrorCode::ArchiveCorrupt,
                             "Truncated or damaged archive stream: " + streamErrorText);
        }
        warnings.emplace_back(stopReason == StopReason::StreamError
                                  ? kArchiveStreamTruncationWarning
                                  : kArchiveCapTruncationWarning);
        (void)staging.writeMetaJson(originalName, sourcePath, lastCompleteLineEnd, true, true);
        Result<StagedHandle> handleRes =
            staging.finalize(lastCompleteLineEnd, true, true, std::move(warnings));
        if (isOk(handleRes) && onProgress) {
            onProgress(lastCompleteLineEnd, true);
        }
        return handleRes;
    }

    // ---- Peek for additional members (info banner on multi-entry bundles). ----
    while (headersInspected < kMaxHeaderEntries && !stopToken.stop_requested()) {
        struct archive_entry* next = nullptr;
        const int rc = archive_read_next_header(a, &next);
        if (rc != ARCHIVE_OK && rc != ARCHIVE_WARN) {
            break;
        }
        ++headersInspected;
        if (archive_entry_filetype(next) == AE_IFDIR) {
            continue;
        }
        warnings.push_back(std::string(kArchiveMultiEntryInfoPrefix) + " ('" + entryName +
                           "'); additional members are deferred.");
        break;
    }

    (void)staging.writeMetaJson(originalName, sourcePath, bytesWritten, true, false);
    Result<StagedHandle> handleRes =
        staging.finalize(bytesWritten, true, false, std::move(warnings));
    if (isOk(handleRes) && onProgress) {
        onProgress(bytesWritten, true);
    }
    return handleRes;
}

} // namespace qlogg::core
