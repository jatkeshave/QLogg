// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "TestFixtures.h"

#include "qlogg/core/EncodingDetector.h"
#include "qlogg/core/ITextDecoder.h"
#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/SearchCoordinator.h"
#include "qlogg/core/Types.h"

#include <QtTest>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

using namespace qlogg::core;
using qlogg::test::InMemoryByteSource;

namespace {

std::vector<std::byte> toBytes(std::string_view text) {
    std::vector<std::byte> out(text.size());
    if (!text.empty()) {
        std::memcpy(out.data(), text.data(), text.size());
    }
    return out;
}

std::vector<std::byte> repeatBytes(std::span<const std::uint8_t> unit, std::size_t times) {
    std::vector<std::byte> out;
    out.reserve(unit.size() * times);
    for (std::size_t r = 0U; r < times; ++r) {
        for (std::uint8_t b : unit) {
            out.push_back(static_cast<std::byte>(b));
        }
    }
    return out;
}

std::vector<std::byte> encodeAsciiUtf16(std::string_view ascii, bool bigEndian, bool withBom) {
    std::vector<std::byte> out;
    out.reserve((ascii.size() * 2U) + (withBom ? 2U : 0U));
    if (withBom) {
        out.push_back(static_cast<std::byte>(bigEndian ? 0xFEU : 0xFFU));
        out.push_back(static_cast<std::byte>(bigEndian ? 0xFFU : 0xFEU));
    }
    for (char ch : ascii) {
        const auto b = static_cast<std::byte>(static_cast<std::uint8_t>(ch));
        if (bigEndian) {
            out.push_back(std::byte{0x00});
            out.push_back(b);
        } else {
            out.push_back(b);
            out.push_back(std::byte{0x00});
        }
    }
    return out;
}

std::vector<std::byte> encodeAsciiUtf32(std::string_view ascii, bool bigEndian, bool withBom) {
    std::vector<std::byte> out;
    out.reserve((ascii.size() * 4U) + (withBom ? 4U : 0U));
    if (withBom) {
        if (bigEndian) {
            out.push_back(std::byte{0x00});
            out.push_back(std::byte{0x00});
            out.push_back(std::byte{0xFE});
            out.push_back(std::byte{0xFF});
        } else {
            out.push_back(std::byte{0xFF});
            out.push_back(std::byte{0xFE});
            out.push_back(std::byte{0x00});
            out.push_back(std::byte{0x00});
        }
    }
    for (char ch : ascii) {
        const auto b = static_cast<std::byte>(static_cast<std::uint8_t>(ch));
        if (bigEndian) {
            out.push_back(std::byte{0x00});
            out.push_back(std::byte{0x00});
            out.push_back(std::byte{0x00});
            out.push_back(b);
        } else {
            out.push_back(b);
            out.push_back(std::byte{0x00});
            out.push_back(std::byte{0x00});
            out.push_back(std::byte{0x00});
        }
    }
    return out;
}

// Spy decoder verifying SearchCoordinator passes utf8ToRawOffsetMap == nullptr in Stage 1.
class Stage1NullMapSpyDecoder final : public ITextDecoder {
public:
    Result<> decodeChunkToUtf8(EncodingId encoding, std::span<const std::byte> input,
                               bool isFinalChunk, DecodeState& state, std::string& outUtf8,
                               std::vector<std::uint32_t>* utf8ToRawOffsetMap) const override {
        callCount_.fetch_add(1U, std::memory_order_relaxed);
        if (utf8ToRawOffsetMap != nullptr) {
            nonNullMapObserved_.store(true, std::memory_order_relaxed);
        }
        return inner_.decodeChunkToUtf8(encoding, input, isFinalChunk, state, outUtf8,
                                        utf8ToRawOffsetMap);
    }

    [[nodiscard]] std::size_t callCount() const noexcept {
        return callCount_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] bool nonNullMapObserved() const noexcept {
        return nonNullMapObserved_.load(std::memory_order_relaxed);
    }

private:
    AsciiUtf8Utf16Decoder inner_;
    mutable std::atomic<std::size_t> callCount_{0U};
    mutable std::atomic<bool> nonNullMapObserved_{false};
};

} // namespace

class EncodingDetectorTest final : public QObject {
    Q_OBJECT

private slots:
    void bomDetectionAndUtf32LeBeforeUtf16Le() {
        // Empty input -> fallback + Lf.
        const auto emptyRes = detectEncoding({}, EncodingId::Windows1252);
        QCOMPARE(emptyRes.encoding, EncodingId::Windows1252);
        QCOMPARE(emptyRes.lineEnding, LineEndingMode::Lf);

        // UTF-8 BOM (EF BB BF).
        std::vector<std::byte> utf8Bom = {std::byte{0xEF}, std::byte{0xBB}, std::byte{0xBF}};
        const auto asciiTail = toBytes("INFO ok\nWARN next\n");
        utf8Bom.insert(utf8Bom.end(), asciiTail.begin(), asciiTail.end());
        const auto rUtf8 = detectEncoding(utf8Bom, EncodingId::Windows1252);
        QCOMPARE(rUtf8.encoding, EncodingId::Utf8);
        QCOMPARE(rUtf8.lineEnding, LineEndingMode::Lf);

        // UTF-32LE BOM (FF FE 00 00) MUST take precedence over 2-byte UTF-16LE (FF FE).
        const auto utf32Le = encodeAsciiUtf32("INFO ok\r\nWARN next\r\n", false, true);
        const auto r32Le = detectEncoding(utf32Le);
        QCOMPARE(r32Le.encoding, EncodingId::Utf32Le);
        QCOMPARE(r32Le.lineEnding, LineEndingMode::CrLf);

        // Exact 4-byte UTF-32LE BOM with empty body.
        const std::vector<std::byte> bom32LeOnly = {std::byte{0xFF}, std::byte{0xFE},
                                                    std::byte{0x00}, std::byte{0x00}};
        QCOMPARE(detectEncoding(bom32LeOnly).encoding, EncodingId::Utf32Le);

        // UTF-32BE BOM (00 00 FE FF).
        const auto utf32Be = encodeAsciiUtf32("INFO ok\n", true, true);
        const auto r32Be = detectEncoding(utf32Be);
        QCOMPARE(r32Be.encoding, EncodingId::Utf32Be);
        QCOMPARE(r32Be.lineEnding, LineEndingMode::Lf);

        // UTF-16LE BOM (FF FE).
        const auto utf16Le = encodeAsciiUtf16("INFO ok\r\nERROR fail\r\n", false, true);
        const auto r16Le = detectEncoding(utf16Le);
        QCOMPARE(r16Le.encoding, EncodingId::Utf16Le);
        QCOMPARE(r16Le.lineEnding, LineEndingMode::CrLf);

        // Exact 2-byte UTF-16LE BOM.
        const std::vector<std::byte> bom16LeOnly = {std::byte{0xFF}, std::byte{0xFE}};
        QCOMPARE(detectEncoding(bom16LeOnly).encoding, EncodingId::Utf16Le);

        // UTF-16BE BOM (FE FF) with mixed endings.
        const auto utf16Be = encodeAsciiUtf16("INFO ok\nERROR fail\r\n", true, true);
        const auto r16Be = detectEncoding(utf16Be);
        QCOMPARE(r16Be.encoding, EncodingId::Utf16Be);
        QCOMPARE(r16Be.lineEnding, LineEndingMode::Mixed);
    }

    void bomlessNulParityUtf16AndUtf32() {
        // BOM-less UTF-16LE ASCII (>= 30% odd NUL, < 2% even NUL).
        const auto u16Le = encodeAsciiUtf16("2026-12-20 INFO service started\r\n", false, false);
        const auto r16Le = detectEncoding(u16Le);
        QCOMPARE(r16Le.encoding, EncodingId::Utf16Le);
        QCOMPARE(r16Le.lineEnding, LineEndingMode::CrLf);

        // BOM-less UTF-16BE ASCII (>= 30% even NUL, < 2% odd NUL).
        const auto u16Be = encodeAsciiUtf16("2026-12-20 INFO service started\n", true, false);
        const auto r16Be = detectEncoding(u16Be);
        QCOMPARE(r16Be.encoding, EncodingId::Utf16Be);
        QCOMPARE(r16Be.lineEnding, LineEndingMode::Lf);

        // BOM-less UTF-16LE with 50% CJK BMP + 50% ASCII (50% odd NUL >= 30%, 0% even NUL < 2%).
        std::vector<std::byte> mixedU16Le;
        for (int i = 0; i < 20; ++i) {
            // U+65E5 ('日') in UTF-16LE: E5 65
            mixedU16Le.push_back(std::byte{0xE5});
            mixedU16Le.push_back(std::byte{0x65});
            // 'A' in UTF-16LE: 41 00
            mixedU16Le.push_back(std::byte{0x41});
            mixedU16Le.push_back(std::byte{0x00});
        }
        QCOMPARE(detectEncoding(mixedU16Le).encoding, EncodingId::Utf16Le);

        // BOM-less UTF-32LE ASCII.
        const auto u32Le = encodeAsciiUtf32("ERROR disk full\n", false, false);
        const auto r32Le = detectEncoding(u32Le);
        QCOMPARE(r32Le.encoding, EncodingId::Utf32Le);
        QCOMPARE(r32Le.lineEnding, LineEndingMode::Lf);

        // BOM-less UTF-32LE BMP CJK (lanes 0 & 1 non-NUL, lanes 2 & 3 100% NUL).
        std::vector<std::byte> u32LeCjk;
        for (int i = 0; i < 16; ++i) {
            // U+4E2D ('中'): 2D 4E 00 00
            u32LeCjk.push_back(std::byte{0x2D});
            u32LeCjk.push_back(std::byte{0x4E});
            u32LeCjk.push_back(std::byte{0x00});
            u32LeCjk.push_back(std::byte{0x00});
        }
        QCOMPARE(detectEncoding(u32LeCjk).encoding, EncodingId::Utf32Le);

        // BOM-less UTF-32BE ASCII and BMP CJK.
        const auto u32Be = encodeAsciiUtf32("ERROR disk full\r\n", true, false);
        const auto r32Be = detectEncoding(u32Be);
        QCOMPARE(r32Be.encoding, EncodingId::Utf32Be);
        QCOMPARE(r32Be.lineEnding, LineEndingMode::CrLf);

        std::vector<std::byte> u32BeCjk;
        for (int i = 0; i < 16; ++i) {
            // U+4E2D ('中'): 00 00 4E 2D
            u32BeCjk.push_back(std::byte{0x00});
            u32BeCjk.push_back(std::byte{0x00});
            u32BeCjk.push_back(std::byte{0x4E});
            u32BeCjk.push_back(std::byte{0x2D});
        }
        QCOMPARE(detectEncoding(u32BeCjk).encoding, EncodingId::Utf32Be);

        // All-NUL binary buffer must NOT trigger UTF-16/UTF-32 (both lanes >= 2% NUL).
        const std::vector<std::byte> allNul(64U, std::byte{0x00});
        QCOMPARE(detectEncoding(allNul, EncodingId::Utf8).encoding, EncodingId::Utf8);
    }

    void uchardetMultiEncodingAsciiAndUnsupportedFallback() {
        // Charset name normalization sanity checks.
        QCOMPARE(encodingFromCharsetName("UTF-8"), std::optional<EncodingId>(EncodingId::Utf8));
        QCOMPARE(encodingFromCharsetName("ISO-8859-1"),
                 std::optional<EncodingId>(EncodingId::Iso8859_1));
        QCOMPARE(encodingFromCharsetName("windows-1252"),
                 std::optional<EncodingId>(EncodingId::Windows1252));
        QCOMPARE(encodingFromCharsetName("Shift_JIS"),
                 std::optional<EncodingId>(EncodingId::ShiftJis));
        QCOMPARE(encodingFromCharsetName("GB18030"),
                 std::optional<EncodingId>(EncodingId::Gb18030));
        QCOMPARE(encodingFromCharsetName("EUC-KR"), std::optional<EncodingId>(EncodingId::EucKr));
        QVERIFY(!encodingFromCharsetName("ASCII").has_value());
        QVERIFY(!encodingFromCharsetName("").has_value());
        QVERIFY(!encodingFromCharsetName("Big5").has_value());
        QVERIFY(!encodingFromCharsetName("KOI8-R").has_value());

        // Pure ASCII normalizes to fallbackEncoding (default UTF-8).
        const auto pureAscii = toBytes("2026-12-20T00:00:00Z INFO health check passed ok\n");
        QCOMPARE(detectEncoding(pureAscii).encoding, EncodingId::Utf8);
        QCOMPARE(detectEncoding(pureAscii, EncodingId::Windows1252).encoding,
                 EncodingId::Windows1252);

        // Shift_JIS Japanese log sample.
        static constexpr std::uint8_t kShiftJis[] = {
            0x83, 0x56, 0x83, 0x58, 0x83, 0x65, 0x83, 0x80, 0x83, 0x47, 0x83, 0x89, 0x81, 0x5B,
            0x83, 0x8D, 0x83, 0x4F, 0x82, 0xCC, 0x89, 0xF0, 0x90, 0xCD, 0x82, 0xAA, 0x8A, 0xAE,
            0x97, 0xB9, 0x82, 0xB5, 0x82, 0xDC, 0x82, 0xB5, 0x82, 0xBD, 0x81, 0x42, 0x93, 0xFA,
            0x96, 0x7B, 0x8C, 0xEA, 0x82, 0xCC, 0x83, 0x8D, 0x83, 0x4F, 0x83, 0x74, 0x83, 0x40,
            0x83, 0x43, 0x83, 0x8B, 0x82, 0xF0, 0x8A, 0x6D, 0x94, 0x46, 0x82, 0xB5, 0x82, 0xC4,
            0x82, 0xA2, 0x82, 0xDC, 0x82, 0xB7, 0x81, 0x42, 0x93, 0x8C, 0x8B, 0x9E, 0x82, 0xCC,
            0x83, 0x54, 0x81, 0x5B, 0x83, 0x6F, 0x81, 0x5B, 0x82, 0xC9, 0x90, 0xDA, 0x91, 0xB1,
            0x82, 0xC5, 0x82, 0xAB, 0x82, 0xDC, 0x82, 0xB5, 0x82, 0xBD, 0x81, 0x42, 0x8F, 0x88,
            0x97, 0x9D, 0x82, 0xCD, 0x90, 0xB3, 0x8F, 0xED, 0x82, 0xC9, 0x8F, 0x49, 0x97, 0xB9,
            0x82, 0xB5, 0x82, 0xDC, 0x82, 0xB5, 0x82, 0xBD, 0x81, 0x42, 0x0A,
        };
        const auto sjisSample = repeatBytes(kShiftJis, 10U);
        QCOMPARE(detectEncoding(sjisSample).encoding, EncodingId::ShiftJis);

        // GB18030 Simplified Chinese log sample.
        static constexpr std::uint8_t kGb18030[] = {
            0xD5, 0xE2, 0xCA, 0xC7, 0xD2, 0xBB, 0xB8, 0xF6, 0xCF, 0xB5, 0xCD, 0xB3, 0xB4, 0xED,
            0xCE, 0xF3, 0xC8, 0xD5, 0xD6, 0xBE, 0xCE, 0xC4, 0xBC, 0xFE, 0xA1, 0xA3, 0xB7, 0xFE,
            0xCE, 0xF1, 0xC6, 0xF7, 0xC1, 0xAC, 0xBD, 0xD3, 0xB3, 0xAC, 0xCA, 0xB1, 0xA3, 0xAC,
            0xD5, 0xFD, 0xD4, 0xDA, 0xD6, 0xD8, 0xD0, 0xC2, 0xB3, 0xA2, 0xCA, 0xD4, 0xC1, 0xAC,
            0xBD, 0xD3, 0xCA, 0xFD, 0xBE, 0xDD, 0xBF, 0xE2, 0xA1, 0xA3, 0xCF, 0xB5, 0xCD, 0xB3,
            0xD4, 0xCB, 0xD0, 0xD0, 0xD5, 0xFD, 0xB3, 0xA3, 0xA3, 0xAC, 0xC3, 0xBB, 0xD3, 0xD0,
            0xB7, 0xA2, 0xCF, 0xD6, 0xD1, 0xCF, 0xD6, 0xD8, 0xCE, 0xCA, 0xCC, 0xE2, 0xA3, 0xAC,
            0xC7, 0xEB, 0xBC, 0xCC, 0xD0, 0xF8, 0xBC, 0xE0, 0xBF, 0xD8, 0xB7, 0xFE, 0xCE, 0xF1,
            0xD7, 0xB4, 0xCC, 0xAC, 0xA1, 0xA3, 0x0A,
        };
        const auto gbSample = repeatBytes(kGb18030, 10U);
        QCOMPARE(detectEncoding(gbSample).encoding, EncodingId::Gb18030);

        // EUC-KR Korean log sample.
        static constexpr std::uint8_t kEucKr[] = {
            0xBD, 0xC3, 0xBD, 0xBA, 0xC5, 0xDB, 0x20, 0xB7, 0xCE, 0xB1, 0xD7, 0x20, 0xC6, 0xC4,
            0xC0, 0xCF, 0x20, 0xBA, 0xD0, 0xBC, 0xAE, 0xC0, 0xBB, 0x20, 0xBD, 0xC3, 0xC0, 0xDB,
            0xC7, 0xD5, 0xB4, 0xCF, 0xB4, 0xD9, 0x2E, 0x20, 0xB5, 0xA5, 0xC0, 0xCC, 0xC5, 0xCD,
            0xBA, 0xA3, 0xC0, 0xCC, 0xBD, 0xBA, 0x20, 0xBF, 0xAC, 0xB0, 0xE1, 0x20, 0xBF, 0xC0,
            0xB7, 0xF9, 0xB0, 0xA1, 0x20, 0xB9, 0xDF, 0xBB, 0xFD, 0xC7, 0xCF, 0xBF, 0xA9, 0x20,
            0xB4, 0xD9, 0xBD, 0xC3, 0x20, 0xBD, 0xC3, 0xB5, 0xB5, 0xC7, 0xD5, 0xB4, 0xCF, 0xB4,
            0xD9, 0x2E, 0x20, 0xBC, 0xAD, 0xB9, 0xF6, 0x20, 0xBB, 0xF3, 0xC5, 0xC2, 0xB0, 0xA1,
            0x20, 0xC1, 0xA4, 0xBB, 0xF3, 0xC0, 0xFB, 0xC0, 0xB8, 0xB7, 0xCE, 0x20, 0xBA, 0xB9,
            0xB1, 0xB8, 0xB5, 0xC7, 0xBE, 0xFA, 0xBD, 0xC0, 0xB4, 0xCF, 0xB4, 0xD9, 0x2E, 0x0A,
        };
        const auto eucKrSample = repeatBytes(kEucKr, 10U);
        QCOMPARE(detectEncoding(eucKrSample).encoding, EncodingId::EucKr);

        // Windows-1252 sample with C1 printable bytes (0x80 €, 0x93/0x94 quotes, 0x99 ™).
        static constexpr std::uint8_t kWin1252[] = {
            0x54, 0x68, 0x65, 0x20, 0x70, 0x72, 0x6F, 0x64, 0x75, 0x63, 0x74, 0x69, 0x6F, 0x6E,
            0x20, 0x73, 0x65, 0x72, 0x76, 0x65, 0x72, 0x20, 0x72, 0x65, 0x70, 0x6F, 0x72, 0x74,
            0x65, 0x64, 0x20, 0x80, 0x31, 0x32, 0x38, 0x2E, 0x35, 0x30, 0x20, 0x69, 0x6E, 0x20,
            0x62, 0x69, 0x6C, 0x6C, 0x69, 0x6E, 0x67, 0x20, 0x97, 0x20, 0x93, 0x43, 0x6F, 0x6E,
            0x6E, 0x65, 0x63, 0x74, 0x69, 0x6F, 0x6E, 0x20, 0x72, 0x65, 0x73, 0x74, 0x6F, 0x72,
            0x65, 0x64, 0x94, 0x20, 0x95, 0x20, 0x41, 0x63, 0x6D, 0x65, 0x99, 0x20, 0x96, 0x20,
            0x72, 0xE9, 0x73, 0x75, 0x6D, 0xE9, 0x20, 0x6F, 0x66, 0x20, 0x73, 0x79, 0x73, 0x74,
            0x65, 0x6D, 0x20, 0x6C, 0x6F, 0x67, 0x73, 0x3A, 0x20, 0x63, 0x61, 0x66, 0xE9, 0x2C,
            0x20, 0xE9, 0x74, 0xE9, 0x2C, 0x20, 0x64, 0xE9, 0x6A, 0xE0, 0x2C, 0x20, 0x63, 0x72,
            0xE8, 0x6D, 0x65, 0x2C, 0x20, 0x66, 0x61, 0xE7, 0x61, 0x64, 0x65, 0x2E, 0x0A,
        };
        const auto win1252Sample = repeatBytes(kWin1252, 10U);
        QCOMPARE(detectEncoding(win1252Sample).encoding, EncodingId::Windows1252);

        // ISO-8859-1 French prose (only 0xA0..0xFF high bytes; uchardet classifies as ISO-8859-1
        // or its printable superset WINDOWS-1252 depending on prober weights).
        static constexpr std::uint8_t kIso8859_1[] = {
            0x4C, 0x65, 0x20, 0x73, 0x65, 0x72, 0x76, 0x65, 0x75, 0x72, 0x20, 0x64, 0x65, 0x20,
            0x70, 0x72, 0x6F, 0x64, 0x75, 0x63, 0x74, 0x69, 0x6F, 0x6E, 0x20, 0x61, 0x20, 0x65,
            0x6E, 0x72, 0x65, 0x67, 0x69, 0x73, 0x74, 0x72, 0xE9, 0x20, 0x70, 0x6C, 0x75, 0x73,
            0x69, 0x65, 0x75, 0x72, 0x73, 0x20, 0xE9, 0x76, 0xE9, 0x6E, 0x65, 0x6D, 0x65, 0x6E,
            0x74, 0x73, 0x20, 0x63, 0x72, 0x69, 0x74, 0x69, 0x71, 0x75, 0x65, 0x73, 0x20, 0x63,
            0x65, 0x74, 0x74, 0x65, 0x20, 0x6A, 0x6F, 0x75, 0x72, 0x6E, 0xE9, 0x65, 0x2E, 0x20,
            0x4C, 0x65, 0x73, 0x20, 0x64, 0x6F, 0x6E, 0x6E, 0xE9, 0x65, 0x73, 0x20, 0x6F, 0x6E,
            0x74, 0x20, 0xE9, 0x74, 0xE9, 0x20, 0x73, 0x61, 0x75, 0x76, 0x65, 0x67, 0x61, 0x72,
            0x64, 0xE9, 0x65, 0x73, 0x20, 0x61, 0x76, 0x65, 0x63, 0x20, 0x73, 0x75, 0x63, 0x63,
            0xE8, 0x73, 0x20, 0x61, 0x70, 0x72, 0xE8, 0x73, 0x20, 0x6C, 0x61, 0x20, 0x76, 0xE9,
            0x72, 0x69, 0x66, 0x69, 0x63, 0x61, 0x74, 0x69, 0x6F, 0x6E, 0x20, 0x63, 0x6F, 0x6D,
            0x70, 0x6C, 0xE8, 0x74, 0x65, 0x20, 0x64, 0x75, 0x20, 0x73, 0x79, 0x73, 0x74, 0xE8,
            0x6D, 0x65, 0x2E, 0x20, 0x41, 0x75, 0x63, 0x75, 0x6E, 0x65, 0x20, 0x61, 0x6E, 0x6F,
            0x6D, 0x61, 0x6C, 0x69, 0x65, 0x20, 0x73, 0x75, 0x70, 0x70, 0x6C, 0xE9, 0x6D, 0x65,
            0x6E, 0x74, 0x61, 0x69, 0x72, 0x65, 0x20, 0x6E, 0x27, 0x61, 0x20, 0xE9, 0x74, 0xE9,
            0x20, 0x64, 0xE9, 0x74, 0x65, 0x63, 0x74, 0xE9, 0x65, 0x20, 0x73, 0x75, 0x72, 0x20,
            0x6C, 0x65, 0x20, 0x72, 0xE9, 0x73, 0x65, 0x61, 0x75, 0x20, 0x70, 0x72, 0x69, 0x6E,
            0x63, 0x69, 0x70, 0x61, 0x6C, 0x2E, 0x0A,
        };
        const auto isoSample = repeatBytes(kIso8859_1, 10U);
        const EncodingId isoDetected = detectEncoding(isoSample).encoding;
        QVERIFY(isoDetected == EncodingId::Iso8859_1 || isoDetected == EncodingId::Windows1252);

        // Unsupported charsets (KOI8-R, Big5) must normalize to fallbackEncoding.
        static constexpr std::uint8_t kKoi8R[] = {
            0xF3, 0xC9, 0xD3, 0xD4, 0xC5, 0xCD, 0xCE, 0xD9, 0xCA, 0x20, 0xD6, 0xD5, 0xD2, 0xCE,
            0xC1, 0xCC, 0x20, 0xCF, 0xDB, 0xC9, 0xC2, 0xCF, 0xCB, 0x20, 0xD3, 0xC5, 0xD2, 0xD7,
            0xC5, 0xD2, 0xC1, 0x3A, 0x20, 0xD0, 0xCF, 0xC4, 0xCB, 0xCC, 0xC0, 0xDE, 0xC5, 0xCE,
            0xC9, 0xC5, 0x20, 0xCB, 0x20, 0xC2, 0xC1, 0xDA, 0xC5, 0x20, 0xC4, 0xC1, 0xCE, 0xCE,
            0xD9, 0xC8, 0x20, 0xD7, 0xCF, 0xD3, 0xD3, 0xD4, 0xC1, 0xCE, 0xCF, 0xD7, 0xCC, 0xC5,
            0xCE, 0xCF, 0x20, 0xD5, 0xD3, 0xD0, 0xC5, 0xDB, 0xCE, 0xCF, 0x2C, 0x20, 0xCF, 0xC2,
            0xD2, 0xC1, 0xC2, 0xCF, 0xD4, 0xCB, 0xC1, 0x20, 0xDA, 0xC1, 0xD0, 0xD2, 0xCF, 0xD3,
            0xCF, 0xD7, 0x20, 0xD0, 0xD2, 0xCF, 0xC4, 0xCF, 0xCC, 0xD6, 0xC1, 0xC5, 0xD4, 0xD3,
            0xD1, 0x20, 0xD7, 0x20, 0xDB, 0xD4, 0xC1, 0xD4, 0xCE, 0xCF, 0xCD, 0x20, 0xD2, 0xC5,
            0xD6, 0xC9, 0xCD, 0xC5, 0x2E, 0x0A,
        };
        const auto koi8rSample = repeatBytes(kKoi8R, 10U);
        QCOMPARE(detectEncoding(koi8rSample, EncodingId::Utf8).encoding, EncodingId::Utf8);
        QCOMPARE(detectEncoding(koi8rSample, EncodingId::Windows1252).encoding,
                 EncodingId::Windows1252);

        static constexpr std::uint8_t kBig5[] = {
            0xB3, 0x6F, 0xAC, 0x4F, 0xA4, 0x40, 0xAD, 0xD3, 0xC1, 0x63, 0xC5, 0xE9, 0xA4,
            0xA4, 0xA4, 0xE5, 0xA8, 0x74, 0xB2, 0xCE, 0xBF, 0xF9, 0xBB, 0x7E, 0xA4, 0xE9,
            0xBB, 0x78, 0xC0, 0xC9, 0xAE, 0xD7, 0xA1, 0x43, 0xA6, 0xF8, 0xAA, 0x41, 0xBE,
            0xB9, 0xB3, 0x73, 0xBD, 0x75, 0xB9, 0x4F, 0xAE, 0xC9, 0xA1, 0x41, 0xA5, 0xBF,
            0xA6, 0x62, 0xAD, 0xAB, 0xB7, 0x73, 0xB9, 0xC1, 0xB8, 0xD5, 0xB3, 0x73, 0xBD,
            0x75, 0xB8, 0xEA, 0xAE, 0xC6, 0xAE, 0x77, 0xA1, 0x41, 0xBD, 0xD0, 0xBD, 0x54,
            0xBB, 0x7B, 0xBA, 0xF4, 0xB8, 0xF4, 0xAA, 0xAC, 0xBA, 0x41, 0xBB, 0x50, 0xA8,
            0x74, 0xB2, 0xCE, 0xB8, 0xEA, 0xB7, 0xBD, 0xB0, 0x74, 0xB8, 0x6D, 0xAC, 0x4F,
            0xA7, 0x5F, 0xA5, 0xBF, 0xB1, 0x60, 0xA1, 0x43, 0x0A,
        };
        const auto big5Sample = repeatBytes(kBig5, 10U);
        QCOMPARE(detectEncoding(big5Sample, EncodingId::Utf8).encoding, EncodingId::Utf8);
        QCOMPARE(detectEncoding(big5Sample, EncodingId::Iso8859_1).encoding, EncodingId::Iso8859_1);
    }

    void lineEndingModeClassification() {
        QCOMPARE(classifyLineEndingMode(toBytes("no newline at all"), FramingClass::AsciiSuperset),
                 LineEndingMode::Lf);
        QCOMPARE(classifyLineEndingMode(toBytes("lone\rcr\ronly\r"), FramingClass::AsciiSuperset),
                 LineEndingMode::Lf);
        QCOMPARE(classifyLineEndingMode(toBytes("a\nb\nc\n"), FramingClass::AsciiSuperset),
                 LineEndingMode::Lf);
        QCOMPARE(classifyLineEndingMode(toBytes("a\r\nb\r\nc\r\n"), FramingClass::AsciiSuperset),
                 LineEndingMode::CrLf);
        QCOMPARE(classifyLineEndingMode(toBytes("a\r\nb\nc\r\n"), FramingClass::AsciiSuperset),
                 LineEndingMode::Mixed);

        QCOMPARE(classifyLineEndingMode(encodeAsciiUtf16("a\r\nb\r\n", false, false),
                                        FramingClass::Utf16Le),
                 LineEndingMode::CrLf);
        QCOMPARE(classifyLineEndingMode(encodeAsciiUtf16("a\nb\r\n", true, false),
                                        FramingClass::Utf16Be),
                 LineEndingMode::Mixed);
        QCOMPARE(
            classifyLineEndingMode(encodeAsciiUtf32("a\r\n", false, false), FramingClass::Utf32Le),
            LineEndingMode::CrLf);
        QCOMPARE(
            classifyLineEndingMode(encodeAsciiUtf32("a\rb", true, false), FramingClass::Utf32Be),
            LineEndingMode::Lf);
    }

    void manualOverrideBomSkipMatchesOnlyOverriddenEncoding() {
        // UTF-8 BOM (EF BB BF) + "alpha\nbeta\n":
        std::vector<std::byte> utf8BomData = {std::byte{0xEF}, std::byte{0xBB}, std::byte{0xBF}};
        const auto body = toBytes("alpha\nbeta\n");
        utf8BomData.insert(utf8BomData.end(), body.begin(), body.end());

        InMemoryByteSource src(utf8BomData);
        LineIndexer indexer;
        std::stop_source stop;

        // With matching encoding Utf8: BOM skipped (bomBytes == 3, line 0 starts at byte 3).
        QVERIFY(isOk(indexer.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                   stop.get_token())));
        indexer.markSourceComplete();
        auto snapUtf8 = indexer.snapshot();
        QCOMPARE(snapUtf8->bomBytes, std::size_t{3});
        QCOMPARE(indexer.lineByteRange(*snapUtf8, 0).first, ByteOffset{3});

        // Manual override to Windows1252 (ContentGeneration incremented): BOM does NOT match
        // Windows1252, so bomBytes == 0 and line 0 starts at byte 0.
        indexer.reset(2, EncodingId::Windows1252, FramingClass::AsciiSuperset);
        QVERIFY(isOk(indexer.start(src, EncodingId::Windows1252, FramingClass::AsciiSuperset, 2, {},
                                   stop.get_token())));
        indexer.markSourceComplete();
        auto snapWin = indexer.snapshot();
        QCOMPARE(snapWin->bomBytes, std::size_t{0});
        QCOMPARE(indexer.lineByteRange(*snapWin, 0).first, ByteOffset{0});

        // UTF-16LE BOM overridden to UTF-16BE must NOT skip FF FE.
        const auto u16LeBytes = encodeAsciiUtf16("hi\n", false, true);
        InMemoryByteSource u16Src(u16LeBytes);
        LineIndexer u16Idx;
        QVERIFY(isOk(u16Idx.start(u16Src, EncodingId::Utf16Le, FramingClass::Utf16Le, 1, {},
                                  stop.get_token())));
        u16Idx.markSourceComplete();
        QCOMPARE(u16Idx.snapshot()->bomBytes, std::size_t{2});
        QCOMPARE(u16Idx.lineByteRange(*u16Idx.snapshot(), 0).first, ByteOffset{2});

        u16Idx.reset(2, EncodingId::Utf16Be, FramingClass::Utf16Be);
        QVERIFY(isOk(u16Idx.start(u16Src, EncodingId::Utf16Be, FramingClass::Utf16Be, 2, {},
                                  stop.get_token())));
        u16Idx.markSourceComplete();
        QCOMPARE(u16Idx.snapshot()->bomBytes, std::size_t{0});
        QCOMPARE(u16Idx.lineByteRange(*u16Idx.snapshot(), 0).first, ByteOffset{0});
    }

    void stage1NullOffsetMapAndDecodeStateCarryover() {
        AsciiUtf8Utf16Decoder decoder;

        // 1. UTF-8 3-byte euro sign (E2 82 AC) + 4-byte emoji (F0 9F 98 80) split across chunks
        //    with nullptr offset map (Stage 1 path).
        DecodeState utf8State;
        std::string out1;
        std::string out2;
        std::string out3;
        const std::vector<std::byte> chunk1 = {std::byte{'A'}, std::byte{0xE2}};
        const std::vector<std::byte> chunk2 = {std::byte{0x82}, std::byte{0xAC}, std::byte{0xF0},
                                               std::byte{0x9F}};
        const std::vector<std::byte> chunk3 = {std::byte{0x98}, std::byte{0x80}, std::byte{'Z'}};

        QVERIFY(isOk(
            decoder.decodeChunkToUtf8(EncodingId::Utf8, chunk1, false, utf8State, out1, nullptr)));
        QCOMPARE(out1, std::string("A"));
        QCOMPARE(utf8State.carryoverLen, std::uint8_t{1});

        QVERIFY(isOk(
            decoder.decodeChunkToUtf8(EncodingId::Utf8, chunk2, false, utf8State, out2, nullptr)));
        QCOMPARE(out2, std::string("\xE2\x82\xAC"));
        QCOMPARE(utf8State.carryoverLen, std::uint8_t{2});

        QVERIFY(isOk(
            decoder.decodeChunkToUtf8(EncodingId::Utf8, chunk3, true, utf8State, out3, nullptr)));
        QCOMPARE(out3, std::string("\xF0\x9F\x98\x80Z"));
        QCOMPARE(utf8State.carryoverLen, std::uint8_t{0});

        // 2. UTF-16LE surrogate pair U+1F600 (3D D8 00 DE) split 1 + 2 + 1 bytes.
        DecodeState u16State;
        std::string u16Out1;
        std::string u16Out2;
        std::string u16Out3;
        const std::vector<std::byte> u16c1 = {std::byte{0x3D}};
        const std::vector<std::byte> u16c2 = {std::byte{0xD8}, std::byte{0x00}};
        const std::vector<std::byte> u16c3 = {std::byte{0xDE}};

        QVERIFY(isOk(decoder.decodeChunkToUtf8(EncodingId::Utf16Le, u16c1, false, u16State, u16Out1,
                                               nullptr)));
        QVERIFY(u16Out1.empty());
        QCOMPARE(u16State.carryoverLen, std::uint8_t{1});

        QVERIFY(isOk(decoder.decodeChunkToUtf8(EncodingId::Utf16Le, u16c2, false, u16State, u16Out2,
                                               nullptr)));
        QVERIFY(u16Out2.empty());
        QCOMPARE(u16State.carryoverLen, std::uint8_t{3});

        QVERIFY(isOk(decoder.decodeChunkToUtf8(EncodingId::Utf16Le, u16c3, true, u16State, u16Out3,
                                               nullptr)));
        QCOMPARE(u16Out3, std::string("\xF0\x9F\x98\x80"));
        QCOMPARE(u16State.carryoverLen, std::uint8_t{0});

        // 3. Verify SearchCoordinator invokes Stage 1 decoding with utf8ToRawOffsetMap == nullptr.
        const auto u16Log = encodeAsciiUtf16("INFO one\nERROR two\nINFO three\n", false, true);
        InMemoryByteSource u16Src(u16Log);
        LineIndexer indexer;
        std::stop_source stop;
        QVERIFY(isOk(indexer.start(u16Src, EncodingId::Utf16Le, FramingClass::Utf16Le, 1, {},
                                   stop.get_token())));
        indexer.markSourceComplete();
        const auto snap = indexer.snapshot();

        auto spyDecoder = std::make_shared<Stage1NullMapSpyDecoder>();
        SearchCoordinatorOptions opts;
        opts.workerThreads = 1;
        opts.decoder = spyDecoder;
        SearchCoordinator coordinator(u16Src, indexer, opts);

        SearchQuery q;
        q.pattern = "ERROR";
        q.isRegex = false;
        QVERIFY(isOk(coordinator.startSearch(*snap, q, LineEndingMode::Lf, {}, stop.get_token())));
        QVERIFY(spyDecoder->callCount() > 0U);
        QVERIFY(!spyDecoder->nonNullMapObserved());
        QCOMPARE(coordinator.latestMatchSet()->totalMatches(false), LineNumber{1});
        QCOMPARE(coordinator.latestMatchSet()->lineAtDisplayRow(0, false),
                 std::optional<LineNumber>(1));
    }

    void edgeCasesAndCharsetAliases() {
        // Oversized (> 64 KiB) sample truncates cleanly to kEncodingSampleBytes.
        std::vector<std::byte> huge(kEncodingSampleBytes + 1024U, std::byte{'A'});
        huge[0] = std::byte{0xEF};
        huge[1] = std::byte{0xBB};
        huge[2] = std::byte{0xBF};
        huge[100] = std::byte{'\n'};
        QCOMPARE(detectEncoding(huge).encoding, EncodingId::Utf8);
        QCOMPARE(detectEncoding(huge).lineEnding, LineEndingMode::Lf);

        // Single-byte sample (< 2 bytes) skips NUL-parity heuristic and falls back.
        const std::vector<std::byte> oneByte = {std::byte{0x41}};
        QCOMPARE(detectEncoding(oneByte, EncodingId::Iso8859_1).encoding, EncodingId::Iso8859_1);
        QCOMPARE(classifyLineEndingMode(oneByte, FramingClass::Utf16Le), LineEndingMode::Lf);
        QCOMPARE(classifyLineEndingMode(oneByte, FramingClass::Utf32Be), LineEndingMode::Lf);

        // Whitespace-padded, mixed-case, and over-length (> 32 chars) charset tokens.
        QCOMPARE(encodingFromCharsetName("  utf-8\t\r\n"),
                 std::optional<EncodingId>(EncodingId::Utf8));
        QCOMPARE(encodingFromCharsetName("utf16le"),
                 std::optional<EncodingId>(EncodingId::Utf16Le));
        QCOMPARE(encodingFromCharsetName("utf-16be"),
                 std::optional<EncodingId>(EncodingId::Utf16Be));
        QCOMPARE(encodingFromCharsetName("utf32le"),
                 std::optional<EncodingId>(EncodingId::Utf32Le));
        QCOMPARE(encodingFromCharsetName("utf-32be"),
                 std::optional<EncodingId>(EncodingId::Utf32Be));
        QCOMPARE(encodingFromCharsetName("latin1"),
                 std::optional<EncodingId>(EncodingId::Iso8859_1));
        QCOMPARE(encodingFromCharsetName("cp1252"),
                 std::optional<EncodingId>(EncodingId::Windows1252));
        QCOMPARE(encodingFromCharsetName("sjis"), std::optional<EncodingId>(EncodingId::ShiftJis));
        QCOMPARE(encodingFromCharsetName("gbk"), std::optional<EncodingId>(EncodingId::Gb18030));
        QCOMPARE(encodingFromCharsetName("cp949"), std::optional<EncodingId>(EncodingId::EucKr));
        QVERIFY(!encodingFromCharsetName("US-ASCII").has_value());
        QVERIFY(
            !encodingFromCharsetName("THIS-CHARSET-NAME-IS-WAY-TOO-LONG-TO-FIT-32").has_value());
        QVERIFY(!encodingFromCharsetName("   \t  ").has_value());
    }
};

QTEST_GUILESS_MAIN(EncodingDetectorTest)
#include "tst_encoding_detector.moc"
