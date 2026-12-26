// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/EncodingDetector.h"

#include <uchardet.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace qlogg::core {

namespace {

struct UchardetGuard {
    uchardet_t handle = nullptr;

    UchardetGuard() : handle(uchardet_new()) {}

    ~UchardetGuard() {
        if (handle != nullptr) {
            uchardet_delete(handle);
        }
    }

    UchardetGuard(const UchardetGuard&) = delete;
    UchardetGuard& operator=(const UchardetGuard&) = delete;
};

[[nodiscard]] std::uint8_t byteAt(std::span<const std::byte> data, std::size_t idx) noexcept {
    return static_cast<std::uint8_t>(data[idx]);
}

[[nodiscard]] bool isAsciiWhitespace(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

[[nodiscard]] std::string_view normalizeCharsetToken(std::string_view input,
                                                     std::array<char, 32>& storage) noexcept {
    while (!input.empty() && isAsciiWhitespace(input.front())) {
        input.remove_prefix(1U);
    }
    while (!input.empty() && isAsciiWhitespace(input.back())) {
        input.remove_suffix(1U);
    }
    if (input.size() > storage.size()) {
        return {};
    }
    for (std::size_t i = 0U; i < input.size(); ++i) {
        const char ch = input[i];
        if (ch >= 'a' && ch <= 'z') {
            storage[i] = static_cast<char>(ch - ('a' - 'A'));
        } else {
            storage[i] = ch;
        }
    }
    return std::string_view(storage.data(), input.size());
}

// Step 1: BOM detection. Check 4-byte UTF-32LE (FF FE 00 00) strictly before 2-byte UTF-16LE
// (FF FE) so UTF-32LE files are never misclassified as UTF-16LE.
[[nodiscard]] std::optional<std::pair<EncodingId, std::size_t>>
detectBom(std::span<const std::byte> sample) noexcept {
    if (sample.size() >= 4U) {
        if (byteAt(sample, 0U) == 0xFFU && byteAt(sample, 1U) == 0xFEU &&
            byteAt(sample, 2U) == 0x00U && byteAt(sample, 3U) == 0x00U) {
            return std::pair<EncodingId, std::size_t>{EncodingId::Utf32Le, 4U};
        }
        if (byteAt(sample, 0U) == 0x00U && byteAt(sample, 1U) == 0x00U &&
            byteAt(sample, 2U) == 0xFEU && byteAt(sample, 3U) == 0xFFU) {
            return std::pair<EncodingId, std::size_t>{EncodingId::Utf32Be, 4U};
        }
    }
    if (sample.size() >= 3U && byteAt(sample, 0U) == 0xEFU && byteAt(sample, 1U) == 0xBBU &&
        byteAt(sample, 2U) == 0xBFU) {
        return std::pair<EncodingId, std::size_t>{EncodingId::Utf8, 3U};
    }
    if (sample.size() >= 2U) {
        if (byteAt(sample, 0U) == 0xFFU && byteAt(sample, 1U) == 0xFEU) {
            return std::pair<EncodingId, std::size_t>{EncodingId::Utf16Le, 2U};
        }
        if (byteAt(sample, 0U) == 0xFEU && byteAt(sample, 1U) == 0xFFU) {
            return std::pair<EncodingId, std::size_t>{EncodingId::Utf16Be, 2U};
        }
    }
    return std::nullopt;
}

[[nodiscard]] bool atLeast30Percent(std::size_t count, std::size_t total) noexcept {
    return total > 0U && (static_cast<std::uint64_t>(count) * 100ULL >=
                          static_cast<std::uint64_t>(total) * 30ULL);
}

[[nodiscard]] bool under2Percent(std::size_t count, std::size_t total) noexcept {
    return total > 0U &&
           (static_cast<std::uint64_t>(count) * 100ULL < static_cast<std::uint64_t>(total) * 2ULL);
}

// Step 2: NUL-byte lane parity heuristic for BOM-less UTF-32 and UTF-16.
// Requires >= 30% NUL on the expected high-zero lane(s) and < 2% NUL on the active data lane.
[[nodiscard]] std::optional<EncodingId>
detectBomlessUtfByNulParity(std::span<const std::byte> sample) noexcept {
    if (sample.size() < 2U) {
        return std::nullopt;
    }

    std::array<std::size_t, 4> laneTotal{};
    std::array<std::size_t, 4> laneNul{};
    for (std::size_t i = 0U; i < sample.size(); ++i) {
        const std::size_t lane = i & 3U;
        ++laneTotal[lane];
        if (byteAt(sample, i) == 0x00U) {
            ++laneNul[lane];
        }
    }

    // Check 4-byte UTF-32 lanes before 2-byte UTF-16 lanes:
    // - UTF-32LE has high NUL rates on lanes 2 and 3, low NUL rate on lane 0.
    // - UTF-32BE has high NUL rates on lanes 0 and 1, low NUL rate on lane 3.
    // (UTF-16LE has ~0% NUL on lane 2; UTF-16BE has ~0% NUL on lane 1.)
    if (sample.size() >= 4U) {
        if (atLeast30Percent(laneNul[2], laneTotal[2]) &&
            atLeast30Percent(laneNul[3], laneTotal[3]) && under2Percent(laneNul[0], laneTotal[0])) {
            return EncodingId::Utf32Le;
        }
        if (atLeast30Percent(laneNul[0], laneTotal[0]) &&
            atLeast30Percent(laneNul[1], laneTotal[1]) && under2Percent(laneNul[3], laneTotal[3])) {
            return EncodingId::Utf32Be;
        }
    }

    const std::size_t evenTotal = laneTotal[0] + laneTotal[2];
    const std::size_t oddTotal = laneTotal[1] + laneTotal[3];
    const std::size_t evenNul = laneNul[0] + laneNul[2];
    const std::size_t oddNul = laneNul[1] + laneNul[3];

    if (atLeast30Percent(oddNul, oddTotal) && under2Percent(evenNul, evenTotal)) {
        return EncodingId::Utf16Le;
    }
    if (atLeast30Percent(evenNul, evenTotal) && under2Percent(oddNul, oddTotal)) {
        return EncodingId::Utf16Be;
    }

    return std::nullopt;
}

[[nodiscard]] bool hasWindows1252C1Printable(std::span<const std::byte> sample) noexcept {
    return std::any_of(sample.begin(), sample.end(), [](std::byte b) {
        const std::uint8_t v = static_cast<std::uint8_t>(b);
        return v >= 0x80U && v <= 0x9FU && v != 0x81U && v != 0x8DU && v != 0x8FU && v != 0x90U &&
               v != 0x9DU;
    });
}

[[nodiscard]] std::uint32_t readCodeUnit(std::span<const std::byte> sample, std::size_t offset,
                                         FramingClass framing) noexcept {
    switch (framing) {
    case FramingClass::AsciiSuperset:
        return byteAt(sample, offset);
    case FramingClass::Utf16Le:
        return static_cast<std::uint32_t>(byteAt(sample, offset)) |
               (static_cast<std::uint32_t>(byteAt(sample, offset + 1U)) << 8U);
    case FramingClass::Utf16Be:
        return (static_cast<std::uint32_t>(byteAt(sample, offset)) << 8U) |
               static_cast<std::uint32_t>(byteAt(sample, offset + 1U));
    case FramingClass::Utf32Le:
        return static_cast<std::uint32_t>(byteAt(sample, offset)) |
               (static_cast<std::uint32_t>(byteAt(sample, offset + 1U)) << 8U) |
               (static_cast<std::uint32_t>(byteAt(sample, offset + 2U)) << 16U) |
               (static_cast<std::uint32_t>(byteAt(sample, offset + 3U)) << 24U);
    case FramingClass::Utf32Be:
        return (static_cast<std::uint32_t>(byteAt(sample, offset)) << 24U) |
               (static_cast<std::uint32_t>(byteAt(sample, offset + 1U)) << 16U) |
               (static_cast<std::uint32_t>(byteAt(sample, offset + 2U)) << 8U) |
               static_cast<std::uint32_t>(byteAt(sample, offset + 3U));
    }
    return byteAt(sample, offset);
}

[[nodiscard]] std::size_t unitWidthForFraming(FramingClass framing) noexcept {
    switch (framing) {
    case FramingClass::AsciiSuperset:
        return 1U;
    case FramingClass::Utf16Le:
    case FramingClass::Utf16Be:
        return 2U;
    case FramingClass::Utf32Le:
    case FramingClass::Utf32Be:
        return 4U;
    }
    return 1U;
}

} // namespace

std::optional<EncodingId> encodingFromCharsetName(std::string_view charsetName) noexcept {
    if (charsetName.empty()) {
        return std::nullopt;
    }

    std::array<char, 32> buf{};
    const std::string_view token = normalizeCharsetToken(charsetName, buf);
    if (token.empty() || token == "ASCII" || token == "US-ASCII") {
        return std::nullopt;
    }
    if (token == "UTF-8" || token == "UTF8") {
        return EncodingId::Utf8;
    }
    if (token == "UTF-16LE" || token == "UTF16LE") {
        return EncodingId::Utf16Le;
    }
    if (token == "UTF-16BE" || token == "UTF16BE") {
        return EncodingId::Utf16Be;
    }
    if (token == "UTF-32LE" || token == "UTF32LE") {
        return EncodingId::Utf32Le;
    }
    if (token == "UTF-32BE" || token == "UTF32BE") {
        return EncodingId::Utf32Be;
    }
    if (token == "ISO-8859-1" || token == "ISO_8859-1" || token == "ISO8859-1" ||
        token == "ISO88591" || token == "LATIN1" || token == "LATIN-1") {
        return EncodingId::Iso8859_1;
    }
    if (token == "WINDOWS-1252" || token == "CP1252" || token == "WIN-1252" ||
        token == "WINDOWS1252") {
        return EncodingId::Windows1252;
    }
    if (token == "SHIFT_JIS" || token == "SHIFT-JIS" || token == "SHIFTJIS" || token == "SJIS" ||
        token == "WINDOWS-31J" || token == "CP932" || token == "MS_KANJI") {
        return EncodingId::ShiftJis;
    }
    if (token == "GB18030" || token == "GBK" || token == "GB2312" || token == "GB-2312" ||
        token == "GB_2312-80" || token == "EUC-CN") {
        return EncodingId::Gb18030;
    }
    if (token == "EUC-KR" || token == "EUCKR" || token == "CP949" || token == "KS_C_5601-1987" ||
        token == "UHC") {
        return EncodingId::EucKr;
    }
    return std::nullopt;
}

LineEndingMode classifyLineEndingMode(std::span<const std::byte> sample,
                                      FramingClass framing) noexcept {
    const std::size_t width = unitWidthForFraming(framing);
    if (sample.size() < width) {
        return LineEndingMode::Lf;
    }

    std::size_t crlfCount = 0U;
    std::size_t lfOnlyCount = 0U;
    bool prevWasCr = false;

    for (std::size_t offset = 0U; offset + width <= sample.size(); offset += width) {
        const std::uint32_t unit = readCodeUnit(sample, offset, framing);
        if (unit == 0x0AU) {
            if (prevWasCr) {
                ++crlfCount;
            } else {
                ++lfOnlyCount;
            }
            prevWasCr = false;
        } else {
            prevWasCr = (unit == 0x0DU);
        }
    }

    if (crlfCount == 0U) {
        return LineEndingMode::Lf;
    }
    if (lfOnlyCount == 0U) {
        return LineEndingMode::CrLf;
    }
    return LineEndingMode::Mixed;
}

EncodingDetectionResult detectEncoding(std::span<const std::byte> sample64KiB,
                                       EncodingId fallbackEncoding) {
    const std::span<const std::byte> sample = (sample64KiB.size() > kEncodingSampleBytes)
                                                  ? sample64KiB.first(kEncodingSampleBytes)
                                                  : sample64KiB;

    if (sample.empty()) {
        return EncodingDetectionResult{fallbackEncoding, LineEndingMode::Lf};
    }

    // Precedence 1: BOM prefixes (4-byte UTF-32LE before 2-byte UTF-16LE).
    if (const auto bom = detectBom(sample); bom.has_value()) {
        const EncodingId encoding = bom->first;
        const std::span<const std::byte> body = sample.subspan(bom->second);
        const LineEndingMode lineEnding =
            classifyLineEndingMode(body, framingClassForEncoding(encoding));
        return EncodingDetectionResult{encoding, lineEnding};
    }

    // Precedence 2: Even/odd NUL-byte lane parity for BOM-less UTF-32 and UTF-16.
    if (const auto nulDetected = detectBomlessUtfByNulParity(sample); nulDetected.has_value()) {
        const EncodingId encoding = *nulDetected;
        const LineEndingMode lineEnding =
            classifyLineEndingMode(sample, framingClassForEncoding(encoding));
        return EncodingDetectionResult{encoding, lineEnding};
    }

    // Precedence 3: uchardet statistical detection, normalizing "ASCII", empty, or unsupported
    // charsets to fallbackEncoding.
    EncodingId detected = fallbackEncoding;
    UchardetGuard ud;
    if (ud.handle != nullptr) {
        const int rc = uchardet_handle_data(ud.handle, reinterpret_cast<const char*>(sample.data()),
                                            sample.size());
        if (rc == 0) {
            uchardet_data_end(ud.handle);
            const char* rawCharset = uchardet_get_charset(ud.handle);
            if (rawCharset != nullptr && rawCharset[0] != '\0') {
                if (const auto mapped = encodingFromCharsetName(rawCharset); mapped.has_value()) {
                    detected = *mapped;
                    if (detected == EncodingId::Iso8859_1 && hasWindows1252C1Printable(sample)) {
                        detected = EncodingId::Windows1252;
                    }
                }
            }
        }
    }

    const LineEndingMode lineEnding =
        classifyLineEndingMode(sample, framingClassForEncoding(detected));
    return EncodingDetectionResult{detected, lineEnding};
}

} // namespace qlogg::core
