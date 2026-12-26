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
            text += "line-" + std::to_string(i) + "\n";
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

QTEST_MAIN(TestLineIndexer)
#include "tst_line_indexer.moc"
