// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace qlogg::core {

inline constexpr std::size_t kEncodingSampleBytes = 64ULL * 1024ULL;

// Detects text encoding and line-ending mode from an initial sample (up to 64 KiB).
// Detection precedence:
// 1. BOM prefixes (4-byte UTF-32LE FF FE 00 00 checked before 2-byte UTF-16LE FF FE,
//    UTF-32BE 00 00 FE FF, UTF-8 EF BB BF, UTF-16BE FE FF).
// 2. Even/odd NUL-byte lane parity (>= 30% NUL on one lane and < 2% on the other)
//    for BOM-less UTF-16LE/BE and UTF-32LE/BE.
// 3. uchardet statistical detection, normalizing "ASCII", empty, or unsupported
//    charset names to fallbackEncoding.
// Line endings are classified using the detected encoding's FramingClass (Lf default
// for zero-newline or lone-CR inputs, CrLf, or Mixed).
[[nodiscard]] EncodingDetectionResult
detectEncoding(std::span<const std::byte> sample64KiB,
               EncodingId fallbackEncoding = EncodingId::Utf8);

// Maps a charset name (case-insensitive, e.g. uchardet or ICU name) to a supported
// EncodingId, returning std::nullopt when unknown or unsupported.
[[nodiscard]] std::optional<EncodingId>
encodingFromCharsetName(std::string_view charsetName) noexcept;

// Classifies line-ending style across sample using the specified FramingClass.
// Returns LineEndingMode::Lf when no LF delimiters are present (including lone-CR
// inputs), LineEndingMode::CrLf when every LF is immediately preceded by CR, and
// LineEndingMode::Mixed when both LF and CRLF endings occur.
[[nodiscard]] LineEndingMode classifyLineEndingMode(std::span<const std::byte> sample,
                                                    FramingClass framing) noexcept;

} // namespace qlogg::core
