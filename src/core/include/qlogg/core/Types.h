// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unistd.h>
#include <utility>
#include <variant>

namespace qlogg::core {

using LineNumber = std::int64_t;
using ByteOffset = std::uint64_t;
using TabId = std::uint64_t;
using ContentGeneration = std::uint64_t;
using SnapshotEpoch = std::uint64_t;

inline constexpr std::size_t kChunkBytes = 262144;
inline constexpr std::size_t kCheckpointStride = 64;
inline constexpr std::size_t kCheckpointPageSize = 4096;
inline constexpr std::size_t kBucketLines = 65536;

inline constexpr std::uint64_t kSoftWrapMaxLineBytes = 16ULL * 1024ULL;
inline constexpr std::uint64_t kGiantLineStrideBytes = 64ULL * 1024ULL;
inline constexpr std::uint64_t kGiantLineThresholdBytes = 256ULL * 1024ULL;
inline constexpr std::uint64_t kStage2FullLineMaxBytes = 256ULL * 1024ULL;
inline constexpr std::uint64_t kMaxSearchableLineBytes = 16ULL * 1024ULL * 1024ULL;

inline constexpr std::size_t kDefaultPerTabCacheBytes = 64ULL * 1024ULL * 1024ULL;
inline constexpr std::size_t kDefaultGlobalCacheCeilingBytes = 512ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kDefaultStagingQuotaBytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kDefaultFreeReserveBytes = 512ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kDefaultMaxUncompressedBytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;

enum class EncodingId : std::uint8_t {
    Utf8,
    Utf16Le,
    Utf16Be,
    Utf32Le,
    Utf32Be,
    Iso8859_1,
    Windows1252,
    ShiftJis,
    Gb18030,
    EucKr,
};

enum class FramingClass : std::uint8_t {
    AsciiSuperset,
    Utf16Le,
    Utf16Be,
    Utf32Le,
    Utf32Be,
};

enum class LineEndingMode : std::uint8_t {
    Lf,
    CrLf,
    Mixed,
};

struct EncodingDetectionResult {
    EncodingId encoding = EncodingId::Utf8;
    LineEndingMode lineEnding = LineEndingMode::Lf;
};

enum class SearchEngineKind : std::uint8_t {
    VectorscanSimd,
    Pcre2Jit,
    Pcre2Interpreter,
};

enum class FallbackReason : std::uint8_t {
    None,
    DisabledByUser,
    UnsupportedVectorscanSyntax,
    JitBlockedByPolicy,
};

enum class MatchOutcome : std::uint8_t {
    Matched,
    LimitExceeded,
};

enum class WatchBackendKind : std::uint8_t {
    HostInotify,
    PortalFstatPoll,
};

enum class WatchEventKind : std::uint8_t {
    Appended,
    Truncated,
    Rotated,
    Deleted,
    WatchFallbackActivated,
};

enum class SpanSource : std::uint8_t {
    WholeLineRule,
    MatchSpanRule,
    SearchMatch,
};

enum class ErrorCode : std::uint8_t {
    Ok,
    NotFound,
    PermissionDenied,
    IoError,
    Cancelled,
    InvalidRegex,
    OutOfSpace,
    ArchiveCapExceeded,
    ArchiveCorrupt,
    UnsupportedFormat,
    DecodeError,
    StageCapExceeded,
    DepthLimitExceeded,
    InvalidInput,
};

struct Error {
    ErrorCode code = ErrorCode::Ok;
    std::string message;
};

template <typename T = std::monostate> using Result = std::variant<T, Error>;

template <typename T> [[nodiscard]] inline bool isOk(const Result<T>& result) noexcept {
    return std::holds_alternative<T>(result);
}

template <typename T> [[nodiscard]] inline const Error& getError(const Result<T>& result) {
    return std::get<Error>(result);
}

[[nodiscard]] inline Error makeError(ErrorCode code, std::string message) {
    return Error{code, std::move(message)};
}

struct FileIdentity {
    std::uint64_t dev = 0;
    std::uint64_t ino = 0;
    std::uint64_t size = 0;
    std::int64_t mtimeNs = 0;

    bool operator==(const FileIdentity&) const = default;
};

class UniqueFd {
public:
    explicit UniqueFd(int fd = -1) noexcept : fd_(fd) {}

    ~UniqueFd() {
        reset();
    }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(other.release()) {}

    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    [[nodiscard]] int get() const noexcept {
        return fd_;
    }

    [[nodiscard]] bool isValid() const noexcept {
        return fd_ >= 0;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return isValid();
    }

    int release() noexcept {
        return std::exchange(fd_, -1);
    }

    void reset(int newFd = -1) noexcept {
        if (fd_ == newFd) {
            return;
        }
        if (fd_ >= 0) {
            ::close(fd_);
        }
        fd_ = newFd;
    }

private:
    int fd_ = -1;
};

// 0xAARRGGBB (QRgb-compatible). 0x00000000 denotes an unset channel.
struct HighlightSpan {
    std::uint32_t startByte = 0;
    std::uint32_t lengthBytes = 0;
    SpanSource source = SpanSource::SearchMatch;
    std::uint32_t fgRgba = 0;
    std::uint32_t bgRgba = 0;

    bool operator==(const HighlightSpan&) const = default;
};

[[nodiscard]] inline constexpr FramingClass framingClassForEncoding(EncodingId encoding) noexcept {
    switch (encoding) {
    case EncodingId::Utf16Le:
        return FramingClass::Utf16Le;
    case EncodingId::Utf16Be:
        return FramingClass::Utf16Be;
    case EncodingId::Utf32Le:
        return FramingClass::Utf32Le;
    case EncodingId::Utf32Be:
        return FramingClass::Utf32Be;
    case EncodingId::Utf8:
    case EncodingId::Iso8859_1:
    case EncodingId::Windows1252:
    case EncodingId::ShiftJis:
    case EncodingId::Gb18030:
    case EncodingId::EucKr:
        return FramingClass::AsciiSuperset;
    }
    return FramingClass::AsciiSuperset;
}

[[nodiscard]] inline constexpr bool isStatefulCjkEncoding(EncodingId encoding) noexcept {
    return encoding == EncodingId::ShiftJis || encoding == EncodingId::Gb18030 ||
           encoding == EncodingId::EucKr;
}

[[nodiscard]] inline std::size_t matchingBomLength(EncodingId encoding,
                                                   std::span<const std::byte> prefix) noexcept {
    auto byteAt = [&](std::size_t idx) noexcept -> std::uint8_t {
        return static_cast<std::uint8_t>(prefix[idx]);
    };

    switch (encoding) {
    case EncodingId::Utf8:
        if (prefix.size() >= 3 && byteAt(0) == 0xEF && byteAt(1) == 0xBB && byteAt(2) == 0xBF) {
            return 3;
        }
        return 0;
    case EncodingId::Utf32Le:
        if (prefix.size() >= 4 && byteAt(0) == 0xFF && byteAt(1) == 0xFE && byteAt(2) == 0x00 &&
            byteAt(3) == 0x00) {
            return 4;
        }
        return 0;
    case EncodingId::Utf32Be:
        if (prefix.size() >= 4 && byteAt(0) == 0x00 && byteAt(1) == 0x00 && byteAt(2) == 0xFE &&
            byteAt(3) == 0xFF) {
            return 4;
        }
        return 0;
    case EncodingId::Utf16Le:
        if (prefix.size() >= 2 && byteAt(0) == 0xFF && byteAt(1) == 0xFE) {
            return 2;
        }
        return 0;
    case EncodingId::Utf16Be:
        if (prefix.size() >= 2 && byteAt(0) == 0xFE && byteAt(1) == 0xFF) {
            return 2;
        }
        return 0;
    case EncodingId::Iso8859_1:
    case EncodingId::Windows1252:
    case EncodingId::ShiftJis:
    case EncodingId::Gb18030:
    case EncodingId::EucKr:
        return 0;
    }
    return 0;
}

} // namespace qlogg::core
