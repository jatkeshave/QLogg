// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/StagingDir.h"
#include "qlogg/core/Types.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string_view>

namespace qlogg::core {

enum class ArchiveNoticeSeverity : std::uint8_t {
    Info,
    Warning,
};

// Persistent warning: output stopped at the 4 GiB (or configured) cap or the free-space reserve.
inline constexpr std::string_view kArchiveCapTruncationWarning =
    "Output truncated at 4 GiB / free-space cap";
// Persistent warning: the compressed stream ended early or was damaged mid-entry.
inline constexpr std::string_view kArchiveStreamTruncationWarning =
    "Compressed stream is truncated or damaged; showing recovered complete lines only";
// Info notice prefix: the bundle has more members than the first regular file that was opened.
inline constexpr std::string_view kArchiveMultiEntryInfoPrefix =
    "Archive contains additional members; only the first regular file is shown";
// Info notice prefix: compression ratio exceeded 200:1 after the first 16 MiB of output.
inline constexpr std::string_view kArchiveHighRatioInfoPrefix = "High compression ratio detected";

// Streams single-layer .gz, .bz2, .xz, .zst, .zip, and .tar.* archives into a StagingDir-managed
// content.log via libarchive.
//
// Security and resource limits enforced on every extraction:
// - archive_read_support_format_raw() enabled ONLY for single-layer non-container compressed
//   streams (verifying archive_filter_code(a, 0) != ARCHIVE_FILTER_NONE and path not .tar.*/.zip).
// - Skips leading directory/symlink entries to extract the first regular file (returning
//   ErrorCode::UnsupportedFormat if zero regular files exist; info banner on multi-entry bundles).
// - Rejects encrypted entries and path-traversal entries (".." segment or leading "/").
// - Enforces statvfs >= 512 MiB free reserve, 4 GiB per-entry and total uncompressed cap,
//   and 1,024 header-entry inspection cap.
// - Emits an informational warning banner without aborting when compression ratio exceeds 200:1
//   after the first 16 MiB uncompressed output.
// - On cap/low-disk breach or truncated .gz/raw EOF with >= 1 complete line, stops at the last
//   complete newline boundary and preserves prefix lines (truncated = true + warning banner);
//   unlinks staging files only when zero complete lines were written or on user cancellation.
class ArchiveExtractor {
public:
    using ProgressFn = StagingProgressFn;
    using ReadyFn = std::function<void(const std::filesystem::path& contentPath)>;

    static constexpr std::size_t kMaxHeaderEntries = 1024U;
    static constexpr std::uint64_t kRatioCheckThresholdBytes = 16ULL * 1024ULL * 1024ULL;
    static constexpr double kHighRatioWarningThreshold = 200.0;

    // Returns true when path has a supported compressed archive or stream extension
    // (.gz, .bz2, .xz, .zst, .zip, .tar, .tar.gz/.tgz, .tar.bz2/.tbz2/.tbz,
    //  .tar.xz/.txz, .tar.zst/.tzst).
    [[nodiscard]] static bool isSupportedArchivePath(const std::filesystem::path& path);

    // Classifies a StagedHandle::warnings entry produced by extract(): Info for multi-entry and
    // high-ratio notices, Warning for truncation notices (and any unknown text).
    [[nodiscard]] static ArchiveNoticeSeverity noticeSeverity(std::string_view notice) noexcept;

    // Errors: NotFound, PermissionDenied, IoError, Cancelled, OutOfSpace (low disk / locked quota
    // with zero complete lines), ArchiveCapExceeded (1,024 header cap, or byte cap with zero
    // complete lines), ArchiveCorrupt (corrupt .tar/.zip/container, or damaged stream with zero
    // complete lines), UnsupportedFormat (unknown format, no regular file, encrypted entry),
    // InvalidInput (path-traversal entry or directory path).
    [[nodiscard]] static Result<StagedHandle>
    extract(const std::filesystem::path& path, const StagingOptions& options, ProgressFn onProgress,
            std::stop_token stopToken, ReadyFn onReady = {});
};

} // namespace qlogg::core
