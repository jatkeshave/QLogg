// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace qlogg::core {

inline constexpr std::size_t kMaxScratchpadStageBytes = 16ULL * 1024ULL * 1024ULL;
inline constexpr std::size_t kMaxScratchpadStages = 16U;

enum class DecoderStepKind : std::uint8_t {
    JsonFormat,
    XmlFormat,
    Base64Decode,
    UrlDecode,
    HexToUtf8,
    JwtSplit,
    HtmlEntityDecode,
    UnixTimestampFormat,
    GzipZlibInflate,
};

// Returns a short human-readable label for the decoder step kind.
[[nodiscard]] std::string_view decoderStepName(DecoderStepKind kind) noexcept;

// Returns true for the 7 Qt-free transforms implemented in qlogg_core (false for JsonFormat
// and XmlFormat, which are handled by qlogg_app).
[[nodiscard]] bool isCoreDecoderStep(DecoderStepKind kind) noexcept;

// Applies one Qt-free binary-safe Scratchpad decoder transform, enforcing the uniform
// kMaxScratchpadStageBytes (16 MiB) cap during streaming writes and cooperative cancellation
// via stopToken. Returns ErrorCode::UnsupportedFormat for JsonFormat / XmlFormat.
[[nodiscard]] Result<std::string> applyTransform(DecoderStepKind kind, std::string_view input,
                                                 std::stop_token stopToken = {});

// Heuristic format detector checked in strict precedence order:
//   JWT -> JSON -> XML -> Gzip/Zlib -> UnixTimestamp -> Hex -> Base64 -> URL -> HTML
[[nodiscard]] std::optional<DecoderStepKind> detectLikelyFormat(std::string_view input) noexcept;

} // namespace qlogg::core
