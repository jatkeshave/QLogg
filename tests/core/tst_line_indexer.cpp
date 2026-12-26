// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "TestFixtures.h"

#include "qlogg/core/ITextDecoder.h"
#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/LineMarks.h"

#include <QtTest>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stop_token>
#include <string>
#include <vector>

using namespace qlogg::core;
using qlogg::test::InMemoryByteSource;

class TestLineIndexer final : public QObject {
    Q_OBJECT

private slots:
    void zeroByteFileHasZeroLines();
    void trailingLfDoesNotAddEmptyLine();
    void partialUtf16AndUtf32TrailingUnits();
    void giantLineFramingAlignedOffsetsAndSharing();
    void statefulCjkOmitsGiantOffsets();
    void stopTokenCancellation();
    void exactCheckpointMultiples64And128();
    void lineMarksOperations();
    void decoderReplacementAndSentinelMap();
    void decoderUtf8AndUtf16AllBranches();
    void lineIndexerUtf16Utf32GiantAndEdgeCases();
    void lineIndexerErrorAndFallbackPaths();
    void typesHelpersAllBranches();
    void memchrAsciiSupersetEdgeCasesAndGiantLines();
    void concurrentSnapshotReadsDuringStart();
    void readLineRawMatchesLineByteRangeAndReadSpan();
};

void TestLineIndexer::zeroByteFileHasZeroLines() {
    InMemoryByteSource src("");
    LineIndexer indexer;
    std::stop_source stop;
    QVERIFY(isOk(indexer.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                               stop.get_token())));
    indexer.markSourceComplete();
    auto snap = indexer.snapshot();
    QVERIFY(snap != nullptr);
    QCOMPARE(snap->totalLines, LineNumber{0});
    QCOMPARE(snap->indexedBytes, std::uint64_t{0});
}

void TestLineIndexer::trailingLfDoesNotAddEmptyLine() {
    InMemoryByteSource src("alpha\nbeta\n");
    LineIndexer indexer;
    std::stop_source stop;
    QVERIFY(isOk(indexer.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                               stop.get_token())));
    indexer.markSourceComplete();
    auto snap = indexer.snapshot();
    QCOMPARE(snap->totalLines, LineNumber{2});

    const auto r0 = indexer.lineByteRange(*snap, 0);
    const auto r1 = indexer.lineByteRange(*snap, 1);
    QCOMPARE(r0.first, 0ULL);
    QCOMPARE(r0.second, 6ULL);
    QCOMPARE(r1.first, 6ULL);
    QCOMPARE(r1.second, 11ULL);
}

void TestLineIndexer::partialUtf16AndUtf32TrailingUnits() {
    // UTF-16LE: BOM (FF FE) + "A\n" (41 00 0A 00) + incomplete 1 byte (42)
    std::vector<std::byte> u16 = {
        std::byte{0xFF}, std::byte{0xFE}, std::byte{0x41}, std::byte{0x00},
        std::byte{0x0A}, std::byte{0x00}, std::byte{0x42},
    };
    InMemoryByteSource src16(u16);
    LineIndexer idx16;
    std::stop_source stop;
    QVERIFY(isOk(
        idx16.start(src16, EncodingId::Utf16Le, FramingClass::Utf16Le, 1, {}, stop.get_token())));
    auto beforeComplete = idx16.snapshot();
    QCOMPARE(beforeComplete->bomBytes, std::size_t{2});
    QCOMPARE(beforeComplete->totalLines, LineNumber{1});

    idx16.markSourceComplete();
    auto afterComplete = idx16.snapshot();
    QCOMPARE(afterComplete->totalLines, LineNumber{2});
    const auto lastRange = idx16.lineByteRange(*afterComplete, 1);
    QCOMPARE(lastRange.first, 6ULL);
    QCOMPARE(lastRange.second, 7ULL);

    // UTF-32LE: BOM (FF FE 00 00) + "\n" (0A 00 00 00) + 3 trailing partial bytes.
    std::vector<std::byte> u32 = {
        std::byte{0xFF}, std::byte{0xFE}, std::byte{0x00}, std::byte{0x00},
        std::byte{0x0A}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00},
        std::byte{0x41}, std::byte{0x00}, std::byte{0x00},
    };
    InMemoryByteSource src32(u32);
    LineIndexer idx32;
    QVERIFY(isOk(
        idx32.start(src32, EncodingId::Utf32Le, FramingClass::Utf32Le, 1, {}, stop.get_token())));
    QCOMPARE(idx32.snapshot()->totalLines, LineNumber{1});
    idx32.markSourceComplete();
    QCOMPARE(idx32.snapshot()->totalLines, LineNumber{2});
    QCOMPARE(idx32.lineByteRange(*idx32.snapshot(), 1).second, 11ULL);
}

void TestLineIndexer::giantLineFramingAlignedOffsetsAndSharing() {
    // Build a 10 MiB single UTF-8 line filled with 3-byte euro signs (U+20AC: E2 82 AC), followed
    // by normal lines so a second publish reuses the exact same giantLineOffsets pointer.
    constexpr std::size_t kTargetBytes = 10ULL * 1024ULL * 1024ULL;
    std::vector<std::byte> data;
    data.reserve(kTargetBytes + 128);
    while (data.size() + 3 <= kTargetBytes) {
        data.push_back(std::byte{0xE2});
        data.push_back(std::byte{0x82});
        data.push_back(std::byte{0xAC});
    }
    data.push_back(std::byte{0x0A});

    InMemoryByteSource src(data);
    LineIndexer indexer;
    std::stop_source stop;
    QVERIFY(isOk(indexer.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                               stop.get_token())));
    indexer.markSourceComplete();

    auto snap1 = indexer.snapshot();
    QVERIFY(snap1->giantLineOffsets != nullptr);
    auto it = snap1->giantLineOffsets->find(0);
    QVERIFY(it != snap1->giantLineOffsets->end());
    QVERIFY(it->second.size() >= 150);

    // Every intra-line offset must land on a UTF-8 lead byte (never 10xxxxxx continuation).
    for (ByteOffset off : it->second) {
        QVERIFY(off < data.size());
        const auto b = static_cast<std::uint8_t>(data[static_cast<std::size_t>(off)]);
        QVERIFY((b & 0xC0U) != 0x80U);
    }

    // Appending a normal line must keep the exact same shared_ptr<const GiantLineOffsetMap>.
    const char* tail = "normal line\n";
    data.insert(data.end(), reinterpret_cast<const std::byte*>(tail),
                reinterpret_cast<const std::byte*>(tail) + std::strlen(tail));
    src.setBytes(data);
    QVERIFY(isOk(indexer.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                               stop.get_token())));
    auto snap2 = indexer.snapshot();
    QCOMPARE(snap2->totalLines, LineNumber{2});
    QCOMPARE(snap2->giantLineOffsets.get(), snap1->giantLineOffsets.get());
}

void TestLineIndexer::statefulCjkOmitsGiantOffsets() {
    std::vector<std::byte> data(300ULL * 1024ULL, std::byte{'A'});
    data.push_back(std::byte{0x0A});
    InMemoryByteSource src(data);
    LineIndexer indexer;
    std::stop_source stop;
    QVERIFY(isOk(indexer.start(src, EncodingId::ShiftJis, FramingClass::AsciiSuperset, 1, {},
                               stop.get_token())));
    indexer.markSourceComplete();
    auto snap = indexer.snapshot();
    QVERIFY(snap->giantLineOffsets == nullptr || snap->giantLineOffsets->empty());
}

void TestLineIndexer::stopTokenCancellation() {
    std::vector<std::byte> data(1024, std::byte{'x'});
    InMemoryByteSource src(data);
    LineIndexer indexer;
    std::stop_source stop;
    stop.request_stop();
    auto res =
        indexer.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {}, stop.get_token());
    QVERIFY(!isOk(res));
    QCOMPARE(getError(res).code, ErrorCode::Cancelled);
}

void TestLineIndexer::exactCheckpointMultiples64And128() {
    for (int lineCount : {64, 128}) {
        std::string text;
        std::vector<std::pair<ByteOffset, ByteOffset>> expected;
        for (int i = 0; i < lineCount; ++i) {
            const ByteOffset start = text.size();
            text += "line-";
            text += std::to_string(i);
            text.push_back('\n');
            expected.emplace_back(start, text.size());
        }

        InMemoryByteSource src(text);
        LineIndexer indexer;
        std::stop_source stop;
        QVERIFY(isOk(indexer.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                   stop.get_token())));
        indexer.markSourceComplete();
        auto snap = indexer.snapshot();
        QCOMPARE(snap->totalLines, static_cast<LineNumber>(lineCount));

        // Verify exact checkpoint offsets populated at multiples of 64.
        const std::size_t expectedCpCount = static_cast<std::size_t>(lineCount) / kCheckpointStride;
        for (std::size_t cp = 0; cp <= expectedCpCount; ++cp) {
            const ByteOffset expectedOff =
                (cp < expectedCpCount) ? expected[cp * kCheckpointStride].first : text.size();
            QCOMPARE(snap->checkpointOffset(cp), expectedOff);
        }

        for (int i = 0; i < lineCount; ++i) {
            const auto range = indexer.lineByteRange(*snap, i);
            QCOMPARE(range.first, expected[static_cast<std::size_t>(i)].first);
            QCOMPARE(range.second, expected[static_cast<std::size_t>(i)].second);
        }
    }
}

void TestLineIndexer::lineMarksOperations() {
    LineMarks marks;
    QVERIFY(marks.toggle(5));
    QVERIFY(marks.toggle(2));
    QVERIFY(marks.toggle(10));
    QVERIFY(marks.contains(5));
    QCOMPARE(marks.nextAfter(2), std::optional<LineNumber>{5});
    QCOMPARE(marks.prevBefore(10), std::optional<LineNumber>{5});
    QVERIFY(!marks.prevBefore(2).has_value());
    QVERIFY(!marks.toggle(5));
    QVERIFY(!marks.contains(5));
    marks.pruneBeyond(10);
    QCOMPARE(marks.all(), (std::vector<LineNumber>{2}));
    marks.clear();
    QVERIFY(marks.all().empty());
}

void TestLineIndexer::decoderReplacementAndSentinelMap() {
    AsciiUtf8Utf16Decoder decoder;
    DecodeState state;
    std::string out;
    std::vector<std::uint32_t> map;

    // Invalid UTF-8 byte 0xFF between 'a' and 'b'.
    std::vector<std::byte> input = {std::byte{'a'}, std::byte{0xFF}, std::byte{'b'}};
    QVERIFY(isOk(decoder.decodeChunkToUtf8(EncodingId::Utf8, input, true, state, out, &map)));
    QCOMPARE(out.size(), std::size_t{5});
    QCOMPARE(map.size(), out.size() + 1);
    QCOMPARE(map[0], 0U);
    QCOMPARE(map[1], 1U);
    QCOMPARE(map[2], 1U);
    QCOMPARE(map[3], 1U);
    QCOMPARE(map[4], 2U);
    QCOMPARE(map[5], 3U); // sentinel == input.size()

    // Non-UTF-8 encoding unsupported before Phase 2 QtTextDecoder.
    auto res = decoder.decodeChunkToUtf8(EncodingId::Iso8859_1, input, true, state, out, nullptr);
    QVERIFY(!isOk(res));
    QCOMPARE(getError(res).code, ErrorCode::UnsupportedFormat);
}

void TestLineIndexer::decoderUtf8AndUtf16AllBranches() {
    AsciiUtf8Utf16Decoder decoder;

    auto decodeAll = [&](EncodingId enc, const std::vector<std::byte>& bytes, bool isFinal,
                         DecodeState& state, std::vector<std::uint32_t>* map) -> std::string {
        std::string out;
        auto res = decoder.decodeChunkToUtf8(enc, bytes, isFinal, state, out, map);
        if (!isOk(res)) {
            QTest::qFail("decodeChunkToUtf8 failed", __FILE__, __LINE__);
            return {};
        }
        if (map != nullptr) {
            if (map->size() != out.size() + 1 ||
                map->back() != static_cast<std::uint32_t>(bytes.size())) {
                QTest::qFail("utf8ToRawOffsetMap size/sentinel mismatch", __FILE__, __LINE__);
                return {};
            }
        }
        return out;
    };

    const std::string kRepl = "\xEF\xBF\xBD";

    // UTF-8 valid 1/2/3/4-byte sequences with offset map.
    {
        DecodeState st;
        std::vector<std::uint32_t> map;
        // 'A' (1B), U+00E9 (2B: C3 A9), U+20AC (3B: E2 82 AC), U+1F600 (4B: F0 9F 98 80)
        const std::vector<std::byte> in = {
            std::byte{'A'},  std::byte{0xC3}, std::byte{0xA9}, std::byte{0xE2}, std::byte{0x82},
            std::byte{0xAC}, std::byte{0xF0}, std::byte{0x9F}, std::byte{0x98}, std::byte{0x80},
        };
        const std::string out = decodeAll(EncodingId::Utf8, in, true, st, &map);
        QCOMPARE(out.size(), std::size_t{10});
        QCOMPARE(map[0], 0U);
        QCOMPARE(map[1], 1U);
        QCOMPARE(map[2], 1U);
        QCOMPARE(map[3], 3U);
        QCOMPARE(map[6], 6U);
        QCOMPARE(map[9], 6U);
        QCOMPARE(map[10], 10U);
    }

    // UTF-8 invalid sequences:
    // - 2-byte lead with bad continuation (C3 'x')
    // - 2-byte lead truncated at final chunk (C3)
    // - overlong 3-byte (E0 80 80)
    // - surrogate 3-byte (ED A0 80)
    // - 3-byte valid b1 with bad b2 (E2 82 'x')
    // - 3-byte truncated at 1 byte (E2) and 2 bytes (E2 82)
    // - 4-byte overlong (F0 80 80 80) and > U+10FFFF (F4 90 80 80)
    // - 4-byte valid b1 with bad b2 (F0 9F 'x' 'y')
    // - 4-byte valid b1+b2 with bad b3 (F0 9F 98 'x')
    // - 4-byte truncated at 1, 2, 3 bytes
    // - lone continuation (80), overlong C0/C1, invalid F5..FF
    {
        auto checkInvalid = [&](const std::vector<std::byte>& in, const std::string& expected) {
            DecodeState st;
            std::vector<std::uint32_t> map;
            const std::string out = decodeAll(EncodingId::Utf8, in, true, st, &map);
            QCOMPARE(out, expected);
        };

        checkInvalid({std::byte{0xC3}, std::byte{'x'}}, kRepl + "x");
        checkInvalid({std::byte{0xC3}}, kRepl);
        checkInvalid({std::byte{0xE0}, std::byte{0x80}, std::byte{0x80}}, kRepl + kRepl + kRepl);
        checkInvalid({std::byte{0xED}, std::byte{0xA0}, std::byte{0x80}}, kRepl + kRepl + kRepl);
        checkInvalid({std::byte{0xE2}, std::byte{0x82}, std::byte{'x'}}, kRepl + "x");
        checkInvalid({std::byte{0xE2}}, kRepl);
        checkInvalid({std::byte{0xE2}, std::byte{0x82}}, kRepl);
        checkInvalid({std::byte{0xF0}, std::byte{0x80}, std::byte{0x80}, std::byte{0x80}},
                     kRepl + kRepl + kRepl + kRepl);
        checkInvalid({std::byte{0xF4}, std::byte{0x90}, std::byte{0x80}, std::byte{0x80}},
                     kRepl + kRepl + kRepl + kRepl);
        checkInvalid({std::byte{0xF0}, std::byte{0x9F}, std::byte{'x'}}, kRepl + "x");
        checkInvalid({std::byte{0xF0}, std::byte{0x9F}, std::byte{0x98}, std::byte{'x'}},
                     kRepl + "x");
        checkInvalid({std::byte{0xF0}}, kRepl);
        checkInvalid({std::byte{0xF0}, std::byte{0x9F}}, kRepl);
        checkInvalid({std::byte{0xF0}, std::byte{0x9F}, std::byte{0x98}}, kRepl);
        checkInvalid({std::byte{0x80}, std::byte{0xC0}, std::byte{0xC1}, std::byte{0xF5}},
                     kRepl + kRepl + kRepl + kRepl);
    }

    // UTF-8 carryover for truncated 2-byte, 3-byte (1 & 2 bytes), and 4-byte (1, 2, 3 bytes).
    {
        DecodeState st;
        std::vector<std::uint32_t> map;
        QCOMPARE(decodeAll(EncodingId::Utf8, {std::byte{0xC3}}, false, st, &map), std::string{});
        QCOMPARE(st.carryoverLen, std::uint8_t{1});
        QCOMPARE(decodeAll(EncodingId::Utf8, {std::byte{0xA9}}, true, st, &map),
                 std::string("\xC3\xA9"));
        QCOMPARE(map[0], 0U);
        QCOMPARE(map[1], 0U);
        QCOMPARE(map[2], 1U);

        QCOMPARE(decodeAll(EncodingId::Utf8, {std::byte{0xE2}}, false, st, &map), std::string{});
        QCOMPARE(st.carryoverLen, std::uint8_t{1});
        QCOMPARE(decodeAll(EncodingId::Utf8, {std::byte{0x82}}, false, st, &map), std::string{});
        QCOMPARE(st.carryoverLen, std::uint8_t{2});
        QCOMPARE(decodeAll(EncodingId::Utf8, {std::byte{0xAC}}, true, st, &map),
                 std::string("\xE2\x82\xAC"));

        QCOMPARE(decodeAll(EncodingId::Utf8, {std::byte{0xF0}}, false, st, &map), std::string{});
        QCOMPARE(st.carryoverLen, std::uint8_t{1});
        QCOMPARE(decodeAll(EncodingId::Utf8, {std::byte{0x9F}}, false, st, &map), std::string{});
        QCOMPARE(st.carryoverLen, std::uint8_t{2});
        QCOMPARE(decodeAll(EncodingId::Utf8, {std::byte{0x98}}, false, st, &map), std::string{});
        QCOMPARE(st.carryoverLen, std::uint8_t{3});
        QCOMPARE(decodeAll(EncodingId::Utf8, {std::byte{0x80}}, true, st, &map),
                 std::string("\xF0\x9F\x98\x80"));

        // Valid 3-byte E1..EC/EE..EF and valid 4-byte F1..F3.
        const std::vector<std::byte> midRanges = {
            std::byte{0xE4}, std::byte{0xB8}, std::byte{0xAD}, // U+4E2D
            std::byte{0xF1}, std::byte{0x80}, std::byte{0x80}, std::byte{0x80},
            std::byte{0xF4}, std::byte{0x8F}, std::byte{0xBF}, std::byte{0xBF},
        };
        QCOMPARE(decodeAll(EncodingId::Utf8, midRanges, true, st, nullptr).size(), std::size_t{11});
    }

    // UTF-16LE and UTF-16BE: 1/2/3-byte BMP, surrogate pairs, lone high/low surrogates,
    // high surrogate followed by non-low surrogate, odd trailing byte (carryover and final).
    {
        // U+0041 ('A'), U+00E9 (2B UTF-8), U+20AC (3B UTF-8), U+1F600 (4B UTF-8 via D83D DE00).
        const std::vector<std::byte> u16LeValid = {
            std::byte{0x41}, std::byte{0x00}, std::byte{0xE9}, std::byte{0x00}, std::byte{0xAC},
            std::byte{0x20}, std::byte{0x3D}, std::byte{0xD8}, std::byte{0x00}, std::byte{0xDE},
        };
        const std::vector<std::byte> u16BeValid = {
            std::byte{0x00}, std::byte{0x41}, std::byte{0x00}, std::byte{0xE9}, std::byte{0x20},
            std::byte{0xAC}, std::byte{0xD8}, std::byte{0x3D}, std::byte{0xDE}, std::byte{0x00},
        };
        const std::string expectedUtf8 = "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80";

        DecodeState stLe;
        std::vector<std::uint32_t> mapLe;
        QCOMPARE(decodeAll(EncodingId::Utf16Le, u16LeValid, true, stLe, &mapLe), expectedUtf8);
        QCOMPARE(mapLe[0], 0U);
        QCOMPARE(mapLe[1], 2U);
        QCOMPARE(mapLe[3], 4U);
        QCOMPARE(mapLe[6], 6U);
        QCOMPARE(mapLe[10], 10U);

        DecodeState stBe;
        std::vector<std::uint32_t> mapBe;
        QCOMPARE(decodeAll(EncodingId::Utf16Be, u16BeValid, true, stBe, &mapBe), expectedUtf8);

        // Lone high surrogate at EOF, high surrogate + ASCII, lone low surrogate, odd final byte.
        DecodeState stBad;
        std::vector<std::uint32_t> mapBad;
        QCOMPARE(decodeAll(EncodingId::Utf16Le, {std::byte{0x3D}, std::byte{0xD8}}, true, stBad,
                           &mapBad),
                 kRepl);
        QCOMPARE(decodeAll(EncodingId::Utf16Le,
                           {std::byte{0x3D}, std::byte{0xD8}, std::byte{'A'}, std::byte{0x00}},
                           true, stBad, &mapBad),
                 kRepl + "A");
        QCOMPARE(decodeAll(EncodingId::Utf16Le, {std::byte{0x00}, std::byte{0xDC}}, true, stBad,
                           &mapBad),
                 kRepl);
        QCOMPARE(decodeAll(EncodingId::Utf16Le, {std::byte{0x41}}, true, stBad, &mapBad), kRepl);

        // Non-final odd byte + high surrogate split across chunks (BE).
        DecodeState stCarry;
        std::vector<std::uint32_t> mapCarry;
        QCOMPARE(decodeAll(EncodingId::Utf16Be, {std::byte{0xD8}}, false, stCarry, &mapCarry),
                 std::string{});
        QCOMPARE(stCarry.carryoverLen, std::uint8_t{1});
        QCOMPARE(decodeAll(EncodingId::Utf16Be, {std::byte{0x3D}}, false, stCarry, &mapCarry),
                 std::string{});
        QCOMPARE(stCarry.carryoverLen, std::uint8_t{2});
        QCOMPARE(decodeAll(EncodingId::Utf16Be, {std::byte{0xDE}, std::byte{0x00}}, true, stCarry,
                           &mapCarry),
                 std::string("\xF0\x9F\x98\x80"));
        QCOMPARE(stCarry.carryoverLen, std::uint8_t{0});
    }
}

void TestLineIndexer::lineIndexerUtf16Utf32GiantAndEdgeCases() {
    std::stop_source stop;

    // UTF-16LE giant line with surrogate pair straddling the 64 KiB stride boundary.
    {
        std::vector<std::byte> data;
        // Fill 64 KiB - 2 bytes with 'A' (0x41 0x00), then place surrogate pair (U+1F600).
        for (std::size_t i = 0; i < (kGiantLineStrideBytes / 2) - 1; ++i) {
            data.push_back(std::byte{0x41});
            data.push_back(std::byte{0x00});
        }
        data.push_back(std::byte{0x3D});
        data.push_back(std::byte{0xD8});
        data.push_back(std::byte{0x00});
        data.push_back(std::byte{0xDE});
        while (data.size() < 300ULL * 1024ULL) {
            data.push_back(std::byte{0x42});
            data.push_back(std::byte{0x00});
        }
        // Leave an unterminated trailing giant line to exercise finalizeTrailingPartialLineLocked.
        InMemoryByteSource src(data);
        LineIndexer idx;
        QVERIFY(isOk(
            idx.start(src, EncodingId::Utf16Le, FramingClass::Utf16Le, 1, {}, stop.get_token())));
        idx.markSourceComplete();
        auto snap = idx.snapshot();
        QCOMPARE(snap->totalLines, LineNumber{1});
        QVERIFY(snap->giantLineOffsets != nullptr);
        auto it = snap->giantLineOffsets->find(0);
        QVERIFY(it != snap->giantLineOffsets->end());
        QVERIFY(!it->second.empty());
        // First offset at 64 KiB landed on low surrogate 0xDE00 and must snap forward by 2 bytes.
        QCOMPARE(it->second.front(), kGiantLineStrideBytes + 2ULL);
    }

    // UTF-16BE indexing with LF and CRLF, plus UTF-16BE giant line alignment.
    {
        std::vector<std::byte> data;
        auto pushBe16 = [&](std::uint16_t u) {
            data.push_back(static_cast<std::byte>((u >> 8U) & 0xFFU));
            data.push_back(static_cast<std::byte>(u & 0xFFU));
        };
        pushBe16(0xFEFF); // BOM
        pushBe16('A');
        pushBe16('\r');
        pushBe16('\n');
        for (std::size_t i = 0; i < (kGiantLineStrideBytes / 2) - 1; ++i) {
            pushBe16('X');
        }
        pushBe16(0xD83D);
        pushBe16(0xDE00);
        while (data.size() < 300ULL * 1024ULL) {
            pushBe16('Y');
        }
        pushBe16('\n');

        InMemoryByteSource src(data);
        LineIndexer idx;
        QVERIFY(isOk(
            idx.start(src, EncodingId::Utf16Be, FramingClass::Utf16Be, 1, {}, stop.get_token())));
        idx.markSourceComplete();
        auto snap = idx.snapshot();
        QCOMPARE(snap->bomBytes, std::size_t{2});
        QCOMPARE(snap->totalLines, LineNumber{2});
        const auto r0 = idx.lineByteRange(*snap, 0);
        QCOMPARE(r0.first, 2ULL);
        QCOMPARE(r0.second, 8ULL);
        QVERIFY(snap->giantLineOffsets != nullptr);
        QVERIFY(snap->giantLineOffsets->contains(1));
    }

    // UTF-32BE and UTF-32LE indexing with BOM and giant line (> 256 KiB).
    {
        std::vector<std::byte> data;
        auto pushBe32 = [&](std::uint32_t u) {
            data.push_back(static_cast<std::byte>((u >> 24U) & 0xFFU));
            data.push_back(static_cast<std::byte>((u >> 16U) & 0xFFU));
            data.push_back(static_cast<std::byte>((u >> 8U) & 0xFFU));
            data.push_back(static_cast<std::byte>(u & 0xFFU));
        };
        pushBe32(0x0000FEFFU);
        pushBe32('1');
        pushBe32('\n');
        for (std::size_t i = 0; i < 70000; ++i) {
            pushBe32('Z');
        }
        pushBe32('\n');

        InMemoryByteSource src(data);
        LineIndexer idx;
        std::size_t callbacks = 0;
        QVERIFY(isOk(idx.start(
            src, EncodingId::Utf32Be, FramingClass::Utf32Be, 1,
            [&](const std::shared_ptr<const DocumentSnapshot>&) { ++callbacks; },
            stop.get_token())));
        idx.markSourceComplete();
        QVERIFY(callbacks >= 1);
        auto snap = idx.snapshot();
        QCOMPARE(snap->bomBytes, std::size_t{4});
        QCOMPARE(snap->totalLines, LineNumber{2});
        QVERIFY(snap->giantLineOffsets != nullptr);
        QCOMPARE(idx.lineByteRange(*snap, 0), (std::pair<ByteOffset, ByteOffset>{4ULL, 12ULL}));
    }

    // Single line without trailing LF + incremental append completing it + unchanged resume.
    {
        InMemoryByteSource src("partial");
        LineIndexer idx;
        QVERIFY(isOk(idx.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                               stop.get_token())));
        QCOMPARE(idx.snapshot()->totalLines, LineNumber{0});

        src.setBytes([] {
            const std::string s = "partial-done\nnext";
            std::vector<std::byte> b(s.size());
            std::memcpy(b.data(), s.data(), s.size());
            return b;
        }());
        QVERIFY(isOk(idx.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                               stop.get_token())));
        QCOMPARE(idx.snapshot()->totalLines, LineNumber{1});

        // Unchanged resume returns cleanly.
        QVERIFY(isOk(idx.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                               stop.get_token())));
        idx.markSourceComplete();
        auto snap = idx.snapshot();
        QCOMPARE(snap->totalLines, LineNumber{2});
        QCOMPARE(idx.lineByteRange(*snap, 0), (std::pair<ByteOffset, ByteOffset>{0ULL, 13ULL}));
        QCOMPARE(idx.lineByteRange(*snap, 1), (std::pair<ByteOffset, ByteOffset>{13ULL, 17ULL}));

        // Out-of-range lineByteRange calls and null source fallback.
        QCOMPARE(idx.lineByteRange(*snap, -1), (std::pair<ByteOffset, ByteOffset>{0ULL, 0ULL}));
        QCOMPARE(idx.lineByteRange(*snap, 2), (std::pair<ByteOffset, ByteOffset>{0ULL, 0ULL}));
        idx.setSource(nullptr);
        QCOMPARE(idx.lineByteRange(*snap, 0), (std::pair<ByteOffset, ByteOffset>{0ULL, 17ULL}));

        // Out-of-range checkpoint lookup on DocumentSnapshot.
        QCOMPARE(snap->checkpointOffset(999999), ByteOffset{0});
    }

    // Incremental UTF-16LE resume when previous run ended on an odd byte.
    {
        std::vector<std::byte> half = {std::byte{0x41}, std::byte{0x00}, std::byte{0x42}};
        InMemoryByteSource src(half);
        LineIndexer idx;
        QVERIFY(isOk(
            idx.start(src, EncodingId::Utf16Le, FramingClass::Utf16Le, 1, {}, stop.get_token())));
        QCOMPARE(idx.snapshot()->indexedBytes, std::uint64_t{2});

        // Append high byte of 'B' and '\n', then complete.
        half.push_back(std::byte{0x00});
        half.push_back(std::byte{0x0A});
        half.push_back(std::byte{0x00});
        src.setBytes(half);
        QVERIFY(isOk(
            idx.start(src, EncodingId::Utf16Le, FramingClass::Utf16Le, 1, {}, stop.get_token())));
        idx.markSourceComplete();
        QCOMPARE(idx.snapshot()->totalLines, LineNumber{1});

        // Also test generation change triggering internal reset inside start().
        QVERIFY(isOk(
            idx.start(src, EncodingId::Utf16Le, FramingClass::Utf16Le, 2, {}, stop.get_token())));
        idx.markSourceComplete();
        QCOMPARE(idx.snapshot()->generation, ContentGeneration{2});
    }

    // Calling markSourceComplete() after reset() with matching generation/encoding/framing keeps
    // isSourceComplete_ true so trailing odd UTF-16LE byte is indexed immediately.
    {
        const std::vector<std::byte> odd = {std::byte{0x41}, std::byte{0x00}, std::byte{0x42}};
        InMemoryByteSource src(odd);
        LineIndexer idx;
        idx.reset(1, EncodingId::Utf16Le, FramingClass::Utf16Le);
        idx.markSourceComplete();
        QVERIFY(isOk(
            idx.start(src, EncodingId::Utf16Le, FramingClass::Utf16Le, 1, {}, stop.get_token())));
        QCOMPARE(idx.snapshot()->totalLines, LineNumber{1});
        QCOMPARE(idx.snapshot()->indexedBytes, std::uint64_t{3});
    }

    // Exercise LineMarks negative/empty/pruneBeyond(0) branches.
    {
        LineMarks marks;
        QVERIFY(!marks.toggle(-1));
        QVERIFY(!marks.nextAfter(0).has_value());
        QVERIFY(!marks.prevBefore(0).has_value());
        QVERIFY(marks.toggle(3));
        marks.pruneBeyond(0);
        QVERIFY(marks.all().empty());
    }
}

void TestLineIndexer::lineIndexerErrorAndFallbackPaths() {
    class FailingByteSource final : public IByteSource {
    public:
        bool failBom = false;
        bool failCursorOpen = false;
        bool failCursorRead = false;
        bool failRangeRead = false;
        bool eofRangeRead = false;

        [[nodiscard]] std::uint64_t size() const override {
            return 16;
        }
        Result<std::uint64_t> refreshSize() override {
            return std::uint64_t{16};
        }
        Result<std::size_t> readSpan(ByteOffset, std::span<std::byte> out) override {
            if (failBom || failRangeRead) {
                return makeError(ErrorCode::IoError, "read failed");
            }
            if (eofRangeRead) {
                return std::size_t{0};
            }
            const std::size_t n = std::min<std::size_t>(out.size(), 4);
            std::memset(out.data(), 'A', n);
            return n;
        }
        Result<std::shared_ptr<const ChunkBuffer>> readChunk(ByteOffset) override {
            return makeError(ErrorCode::IoError, "unused");
        }
        Result<std::unique_ptr<ISequentialCursor>> openSequentialCursor(ByteOffset) override {
            if (failCursorOpen) {
                return makeError(ErrorCode::PermissionDenied, "open cursor failed");
            }
            return std::unique_ptr<ISequentialCursor>(std::make_unique<Cursor>(failCursorRead));
        }
        Result<> reopenHostPath() override {
            return std::monostate{};
        }
        Result<> reopenFromDirectory(int, const char*) override {
            return std::monostate{};
        }
        [[nodiscard]] FileIdentity fileIdentity() const override {
            return FileIdentity{};
        }

    private:
        class Cursor final : public ISequentialCursor {
        public:
            explicit Cursor(bool fail) : fail_(fail) {}
            Result<std::size_t> readNext(std::span<std::byte>) override {
                if (fail_) {
                    return makeError(ErrorCode::IoError, "cursor read failed");
                }
                return std::size_t{0};
            }
            [[nodiscard]] ByteOffset position() const override {
                return 0;
            }

        private:
            bool fail_;
        };
    };

    std::stop_source stop;

    {
        FailingByteSource src;
        src.failBom = true;
        LineIndexer idx;
        auto res =
            idx.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {}, stop.get_token());
        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::IoError);
    }
    {
        FailingByteSource src;
        src.failCursorOpen = true;
        LineIndexer idx;
        auto res =
            idx.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {}, stop.get_token());
        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::PermissionDenied);
    }
    {
        FailingByteSource src;
        src.failCursorRead = true;
        LineIndexer idx;
        auto res =
            idx.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {}, stop.get_token());
        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::IoError);
    }

    // lineByteRange fallback when readSpan fails or returns 0.
    {
        DocumentSnapshot snap;
        snap.totalLines = 3;
        snap.indexedBytes = 30;
        snap.pages.push_back(std::make_shared<CheckpointPage>());

        FailingByteSource src;
        LineIndexer idx;
        idx.setSource(&src);

        src.failRangeRead = true;
        QCOMPARE(idx.lineByteRange(snap, 1), (std::pair<ByteOffset, ByteOffset>{0ULL, 30ULL}));

        src.failRangeRead = false;
        src.eofRangeRead = true;
        QCOMPARE(idx.lineByteRange(snap, 1), (std::pair<ByteOffset, ByteOffset>{0ULL, 30ULL}));
    }
}

void TestLineIndexer::typesHelpersAllBranches() {
    // framingClassForEncoding across all EncodingId values.
    QCOMPARE(framingClassForEncoding(EncodingId::Utf8), FramingClass::AsciiSuperset);
    QCOMPARE(framingClassForEncoding(EncodingId::Utf16Le), FramingClass::Utf16Le);
    QCOMPARE(framingClassForEncoding(EncodingId::Utf16Be), FramingClass::Utf16Be);
    QCOMPARE(framingClassForEncoding(EncodingId::Utf32Le), FramingClass::Utf32Le);
    QCOMPARE(framingClassForEncoding(EncodingId::Utf32Be), FramingClass::Utf32Be);
    QCOMPARE(framingClassForEncoding(EncodingId::Iso8859_1), FramingClass::AsciiSuperset);
    QCOMPARE(framingClassForEncoding(EncodingId::Windows1252), FramingClass::AsciiSuperset);
    QCOMPARE(framingClassForEncoding(EncodingId::ShiftJis), FramingClass::AsciiSuperset);
    QCOMPARE(framingClassForEncoding(EncodingId::Gb18030), FramingClass::AsciiSuperset);
    QCOMPARE(framingClassForEncoding(EncodingId::EucKr), FramingClass::AsciiSuperset);

    // isStatefulCjkEncoding across CJK and non-CJK encodings.
    QVERIFY(isStatefulCjkEncoding(EncodingId::ShiftJis));
    QVERIFY(isStatefulCjkEncoding(EncodingId::Gb18030));
    QVERIFY(isStatefulCjkEncoding(EncodingId::EucKr));
    QVERIFY(!isStatefulCjkEncoding(EncodingId::Utf8));
    QVERIFY(!isStatefulCjkEncoding(EncodingId::Utf16Le));

    // matchingBomLength across matching, non-matching, short prefix, and non-BOM encodings.
    const std::vector<std::byte> bUtf8 = {std::byte{0xEF}, std::byte{0xBB}, std::byte{0xBF}};
    const std::vector<std::byte> b32Le = {std::byte{0xFF}, std::byte{0xFE}, std::byte{0x00},
                                          std::byte{0x00}};
    const std::vector<std::byte> b32Be = {std::byte{0x00}, std::byte{0x00}, std::byte{0xFE},
                                          std::byte{0xFF}};
    const std::vector<std::byte> b16Le = {std::byte{0xFF}, std::byte{0xFE}};
    const std::vector<std::byte> b16Be = {std::byte{0xFE}, std::byte{0xFF}};
    const std::vector<std::byte> bAscii = {std::byte{'A'}};

    QCOMPARE(matchingBomLength(EncodingId::Utf8, bUtf8), std::size_t{3});
    QCOMPARE(matchingBomLength(EncodingId::Utf8, bAscii), std::size_t{0});
    QCOMPARE(matchingBomLength(EncodingId::Utf32Le, b32Le), std::size_t{4});
    QCOMPARE(matchingBomLength(EncodingId::Utf32Le, b16Le), std::size_t{0});
    QCOMPARE(matchingBomLength(EncodingId::Utf32Be, b32Be), std::size_t{4});
    QCOMPARE(matchingBomLength(EncodingId::Utf32Be, bAscii), std::size_t{0});
    QCOMPARE(matchingBomLength(EncodingId::Utf16Le, b16Le), std::size_t{2});
    QCOMPARE(matchingBomLength(EncodingId::Utf16Le, bAscii), std::size_t{0});
    QCOMPARE(matchingBomLength(EncodingId::Utf16Be, b16Be), std::size_t{2});
    QCOMPARE(matchingBomLength(EncodingId::Utf16Be, bAscii), std::size_t{0});
    QCOMPARE(matchingBomLength(EncodingId::Iso8859_1, bUtf8), std::size_t{0});
    QCOMPARE(matchingBomLength(EncodingId::Windows1252, bUtf8), std::size_t{0});
    QCOMPARE(matchingBomLength(EncodingId::ShiftJis, bUtf8), std::size_t{0});
    QCOMPARE(matchingBomLength(EncodingId::Gb18030, bUtf8), std::size_t{0});
    QCOMPARE(matchingBomLength(EncodingId::EucKr, bUtf8), std::size_t{0});

    // HighlightSpan and FileIdentity equality.
    const HighlightSpan h1{1, 2, SpanSource::MatchSpanRule, 0xFF000000U, 0};
    const HighlightSpan h2{1, 2, SpanSource::MatchSpanRule, 0xFF000000U, 0};
    const HighlightSpan h3{1, 3, SpanSource::SearchMatch, 0, 0};
    QVERIFY(h1 == h2);
    QVERIFY(h1 != h3);
    const FileIdentity fi1{1, 2, 3, 4};
    const FileIdentity fi2{1, 2, 3, 4};
    QVERIFY(fi1 == fi2);
}

void TestLineIndexer::memchrAsciiSupersetEdgeCasesAndGiantLines() {
    std::string content;
    content.append("\n");              // line 0: empty LF
    content.append("\r\n");            // line 1: empty CRLF
    content.append("alpha\r\n");       // line 2: CRLF
    content.append(300U * 1024U, 'G'); // line 3: giant > 256 KiB
    content.append("\n");
    content.append("unterminated-eof-record"); // line 4: no trailing LF

    InMemoryByteSource src(content);
    LineIndexer indexer;
    std::stop_source stop;
    QVERIFY(isOk(indexer.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 7, {},
                               stop.get_token())));
    indexer.markSourceComplete();
    auto snap = indexer.snapshot();
    QVERIFY(snap != nullptr);
    QCOMPARE(snap->totalLines, LineNumber{5});
    QVERIFY(snap->giantLineOffsets != nullptr);
    const auto giantIt = snap->giantLineOffsets->find(3);
    QVERIFY(giantIt != snap->giantLineOffsets->end());
    QVERIFY(giantIt->second.size() >= 4U);

    // Verify exact byte ranges across empty, CRLF, giant, and unterminated lines.
    const auto r0 = indexer.lineByteRange(*snap, 0);
    QCOMPARE(content.substr(r0.first, r0.second - r0.first), std::string("\n"));
    const auto r1 = indexer.lineByteRange(*snap, 1);
    QCOMPARE(content.substr(r1.first, r1.second - r1.first), std::string("\r\n"));
    const auto r2 = indexer.lineByteRange(*snap, 2);
    QCOMPARE(content.substr(r2.first, r2.second - r2.first), std::string("alpha\r\n"));
    const auto r3 = indexer.lineByteRange(*snap, 3);
    QCOMPARE(r3.second - r3.first, std::uint64_t{300U * 1024U + 1U});
    const auto r4 = indexer.lineByteRange(*snap, 4);
    QCOMPARE(content.substr(r4.first, r4.second - r4.first),
             std::string("unterminated-eof-record"));
}

void TestLineIndexer::concurrentSnapshotReadsDuringStart() {
    std::string content;
    content.reserve(10U * 1024U * 1024U);
    for (int i = 0; i < 160000; ++i) {
        content.append("2026-12-26 INFO worker=01 message=concurrent snapshot check line\n");
    }

    InMemoryByteSource src(content);
    LineIndexer indexer;
    std::atomic<bool> done{false};
    std::atomic<std::uint64_t> prevBytes{0};
    std::atomic<bool> monotonicOk{true};
    std::thread reader([&]() {
        while (!done.load(std::memory_order_acquire)) {
            auto s = indexer.snapshot();
            if (s != nullptr) {
                const std::uint64_t prev = prevBytes.load(std::memory_order_relaxed);
                if (s->indexedBytes < prev) {
                    monotonicOk.store(false, std::memory_order_relaxed);
                }
                prevBytes.store(s->indexedBytes, std::memory_order_relaxed);
            }
        }
    });

    std::stop_source stop;
    const auto res =
        indexer.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {}, stop.get_token());
    indexer.markSourceComplete();
    done.store(true, std::memory_order_release);
    reader.join();

    QVERIFY(isOk(res));
    QVERIFY(monotonicOk.load());
    QCOMPARE(indexer.snapshot()->totalLines, LineNumber{160000});
}

void TestLineIndexer::readLineRawMatchesLineByteRangeAndReadSpan() {
    // 1. UTF-8: normal lines, line straddling 64 KiB buffer, giant > 256 KiB windowed line.
    std::string content;
    for (int i = 0; i < 10; ++i) {
        content.append("line-");
        content.append(std::to_string(i));
        content.append("\n");
    }
    content.append(70U * 1024U, 'B'); // straddles 64 KiB read buffer
    content.append("\n");
    content.append(kStage2FullLineMaxBytes + 4096U, 'W'); // triggers window truncation
    content.append("\nlast");

    InMemoryByteSource src(content);
    LineIndexer indexer;
    std::stop_source stop;
    QVERIFY(isOk(indexer.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 2, {},
                               stop.get_token())));
    indexer.markSourceComplete();
    auto snap = indexer.snapshot();
    QVERIFY(snap != nullptr);
    QCOMPARE(snap->totalLines, LineNumber{13});

    for (LineNumber ln = 0; ln < snap->totalLines; ++ln) {
        const auto [s, e] = indexer.lineByteRange(*snap, ln);
        const auto raw = indexer.readLineRaw(*snap, ln);
        QCOMPARE(raw.startByte, s);
        QCOMPARE(raw.endByte, e);
        QCOMPARE(raw.fullRawBytes, static_cast<std::size_t>(e - s));
        QVERIFY(!raw.truncatedToWindow);
        std::string got(reinterpret_cast<const char*>(raw.bytes.data()), raw.bytes.size());
        QCOMPARE(got, content.substr(s, e - s));
    }

    // Windowed read on line 11 (> 256 KiB).
    const auto win = indexer.readLineRaw(*snap, 11, 1024U, 4096U);
    QVERIFY(win.truncatedToWindow);
    QCOMPARE(win.bytes.size(), std::size_t{4096U});
    QCOMPARE(std::string(reinterpret_cast<const char*>(win.bytes.data()), win.bytes.size()),
             content.substr(win.startByte + 1024U, 4096U));

    // 2. UTF-16LE parity.
    std::vector<std::byte> u16 = {std::byte{0xFF}, std::byte{0xFE}};
    auto pushU16 = [&](char16_t ch) {
        u16.push_back(static_cast<std::byte>(ch & 0xFFU));
        u16.push_back(static_cast<std::byte>((ch >> 8U) & 0xFFU));
    };
    for (char ch : std::string_view("hi\nthere\nend")) {
        pushU16(static_cast<char16_t>(ch));
    }
    InMemoryByteSource src16(u16);
    LineIndexer idx16;
    QVERIFY(isOk(
        idx16.start(src16, EncodingId::Utf16Le, FramingClass::Utf16Le, 3, {}, stop.get_token())));
    idx16.markSourceComplete();
    auto snap16 = idx16.snapshot();
    for (LineNumber ln = 0; ln < snap16->totalLines; ++ln) {
        const auto [s, e] = idx16.lineByteRange(*snap16, ln);
        const auto raw = idx16.readLineRaw(*snap16, ln);
        QCOMPARE(raw.startByte, s);
        QCOMPARE(raw.endByte, e);
        QCOMPARE(raw.bytes.size(), static_cast<std::size_t>(e - s));
        QCOMPARE(std::memcmp(raw.bytes.data(), u16.data() + s, raw.bytes.size()), 0);
    }

    // 3. UTF-32LE parity.
    std::vector<std::byte> u32 = {std::byte{0xFF}, std::byte{0xFE}, std::byte{0x00},
                                  std::byte{0x00}};
    auto pushU32 = [&](char32_t ch) {
        u32.push_back(static_cast<std::byte>(ch & 0xFFU));
        u32.push_back(static_cast<std::byte>((ch >> 8U) & 0xFFU));
        u32.push_back(static_cast<std::byte>((ch >> 16U) & 0xFFU));
        u32.push_back(static_cast<std::byte>((ch >> 24U) & 0xFFU));
    };
    for (char ch : std::string_view("ab\ncd\n")) {
        pushU32(static_cast<char32_t>(ch));
    }
    InMemoryByteSource src32(u32);
    LineIndexer idx32;
    QVERIFY(isOk(
        idx32.start(src32, EncodingId::Utf32Le, FramingClass::Utf32Le, 4, {}, stop.get_token())));
    idx32.markSourceComplete();
    auto snap32 = idx32.snapshot();
    for (LineNumber ln = 0; ln < snap32->totalLines; ++ln) {
        const auto [s, e] = idx32.lineByteRange(*snap32, ln);
        const auto raw = idx32.readLineRaw(*snap32, ln);
        QCOMPARE(raw.startByte, s);
        QCOMPARE(raw.endByte, e);
        QCOMPARE(raw.bytes.size(), static_cast<std::size_t>(e - s));
        QCOMPARE(std::memcmp(raw.bytes.data(), u32.data() + s, raw.bytes.size()), 0);
    }
}

QTEST_MAIN(TestLineIndexer)
#include "tst_line_indexer.moc"
