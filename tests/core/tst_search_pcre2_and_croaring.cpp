// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/DocumentSnapshot.h"
#include "qlogg/core/IByteSource.h"
#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/MatchSet.h"
#include "qlogg/core/Pcre2SearchBackend.h"
#include "qlogg/core/SearchCoordinator.h"
#include "qlogg/core/Types.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QString>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

using namespace qlogg::core;

namespace {

struct ForceJitGuard {
    explicit ForceJitGuard(bool force) noexcept {
        detail::setForceJitFailureForTesting(force);
    }
    ~ForceJitGuard() {
        detail::setForceJitFailureForTesting(false);
    }
    ForceJitGuard(const ForceJitGuard&) = delete;
    ForceJitGuard& operator=(const ForceJitGuard&) = delete;
};

class MemoryCursor final : public ISequentialCursor {
public:
    MemoryCursor(std::shared_ptr<const std::string> data, ByteOffset pos)
        : data_(std::move(data)), pos_(pos) {}

    Result<std::size_t> readNext(std::span<std::byte> out) override {
        if (pos_ >= data_->size() || out.empty()) {
            return static_cast<std::size_t>(0);
        }
        const std::size_t avail = data_->size() - static_cast<std::size_t>(pos_);
        const std::size_t toCopy = std::min(avail, out.size());
        std::memcpy(out.data(), data_->data() + static_cast<std::size_t>(pos_), toCopy);
        pos_ += toCopy;
        return toCopy;
    }

    [[nodiscard]] ByteOffset position() const override {
        return pos_;
    }

private:
    std::shared_ptr<const std::string> data_;
    ByteOffset pos_ = 0;
};

class MemoryByteSource final : public IByteSource {
public:
    explicit MemoryByteSource(std::string bytes)
        : data_(std::make_shared<std::string>(std::move(bytes))) {}

    void setBytes(std::string bytes) {
        data_ = std::make_shared<std::string>(std::move(bytes));
    }

    [[nodiscard]] std::uint64_t size() const override {
        return data_->size();
    }

    Result<std::uint64_t> refreshSize() override {
        return static_cast<std::uint64_t>(data_->size());
    }

    Result<std::size_t> readSpan(ByteOffset offset, std::span<std::byte> out) override {
        if (offset >= data_->size() || out.empty()) {
            return static_cast<std::size_t>(0);
        }
        const std::size_t avail = data_->size() - static_cast<std::size_t>(offset);
        const std::size_t toCopy = std::min(avail, out.size());
        std::memcpy(out.data(), data_->data() + static_cast<std::size_t>(offset), toCopy);
        return toCopy;
    }

    Result<std::shared_ptr<const ChunkBuffer>> readChunk(ByteOffset alignedOffset) override {
        auto chunk = std::make_shared<ChunkBuffer>();
        chunk->data.resize(kChunkBytes);
        auto res = readSpan(alignedOffset, chunk->data);
        if (!isOk(res)) {
            return getError(res);
        }
        chunk->validBytes = std::get<std::size_t>(res);
        return std::shared_ptr<const ChunkBuffer>(std::move(chunk));
    }

    Result<std::unique_ptr<ISequentialCursor>>
    openSequentialCursor(ByteOffset startOffset) override {
        return std::unique_ptr<ISequentialCursor>(
            std::make_unique<MemoryCursor>(data_, startOffset));
    }

    Result<> reopenHostPath() override {
        return std::monostate{};
    }

    Result<> reopenFromDirectory(int /*dirFd*/, const char* /*basename*/) override {
        return std::monostate{};
    }

    [[nodiscard]] FileIdentity fileIdentity() const override {
        FileIdentity id;
        id.size = data_->size();
        return id;
    }

private:
    std::shared_ptr<std::string> data_;
};

// Virtual byte source that serves small real regions and records any forbidden read touching a
// giant >16 MiB line byte range, proving SearchCoordinator skips >16 MiB lines without copying.
class SparseGiantLineByteSource final : public IByteSource {
public:
    SparseGiantLineByteSource(std::string line0, std::uint64_t giantLineBytes, std::string line2)
        : line0_(std::move(line0)), giantStart_(line0_.size()),
          giantEnd_(giantStart_ + giantLineBytes), line2_(std::move(line2)),
          totalSize_(giantEnd_ + line2_.size()) {}

    [[nodiscard]] bool giantRegionRead() const noexcept {
        return giantRegionRead_;
    }

    [[nodiscard]] std::uint64_t size() const override {
        return totalSize_;
    }

    Result<std::uint64_t> refreshSize() override {
        return totalSize_;
    }

    Result<std::size_t> readSpan(ByteOffset offset, std::span<std::byte> out) override {
        if (offset >= totalSize_ || out.empty()) {
            return static_cast<std::size_t>(0);
        }
        const std::uint64_t reqEnd =
            std::min<std::uint64_t>(totalSize_, offset + static_cast<std::uint64_t>(out.size()));
        if (offset < line0_.size()) {
            const std::uint64_t avail = line0_.size() - offset;
            const std::size_t n =
                static_cast<std::size_t>(std::min<std::uint64_t>(avail, out.size()));
            std::memcpy(out.data(), line0_.data() + static_cast<std::size_t>(offset), n);
            return n;
        }
        if (offset >= giantEnd_) {
            const std::uint64_t rel = offset - giantEnd_;
            const std::uint64_t avail = line2_.size() - rel;
            const std::size_t n =
                static_cast<std::size_t>(std::min<std::uint64_t>(avail, out.size()));
            std::memcpy(out.data(), line2_.data() + static_cast<std::size_t>(rel), n);
            return n;
        }
        if (reqEnd > giantStart_ && offset < giantEnd_ - kGiantLineStrideBytes - 1ULL) {
            giantRegionRead_ = true;
            return makeError(ErrorCode::IoError,
                             "Unexpected read inside >16 MiB skipped line body.");
        }
        // Serve the final <= 64 KiB tail window ending with LF at giantEnd_ - 1.
        const std::uint64_t avail = giantEnd_ - offset;
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(avail, out.size()));
        std::memset(out.data(), 'x', n);
        if (offset + n == giantEnd_) {
            out[n - 1U] = static_cast<std::byte>('\n');
        }
        return n;
    }

    Result<std::shared_ptr<const ChunkBuffer>> readChunk(ByteOffset alignedOffset) override {
        auto chunk = std::make_shared<ChunkBuffer>();
        chunk->data.resize(kChunkBytes);
        auto res = readSpan(alignedOffset, chunk->data);
        if (!isOk(res)) {
            return getError(res);
        }
        chunk->validBytes = std::get<std::size_t>(res);
        return std::shared_ptr<const ChunkBuffer>(std::move(chunk));
    }

    Result<std::unique_ptr<ISequentialCursor>>
    openSequentialCursor(ByteOffset startOffset) override {
        class SparseCursor final : public ISequentialCursor {
        public:
            SparseCursor(SparseGiantLineByteSource& owner, ByteOffset pos)
                : owner_(owner), pos_(pos) {}

            Result<std::size_t> readNext(std::span<std::byte> out) override {
                auto res = owner_.readSpan(pos_, out);
                if (isOk(res)) {
                    pos_ += std::get<std::size_t>(res);
                }
                return res;
            }

            [[nodiscard]] ByteOffset position() const override {
                return pos_;
            }

        private:
            SparseGiantLineByteSource& owner_;
            ByteOffset pos_ = 0;
        };
        return std::unique_ptr<ISequentialCursor>(
            std::make_unique<SparseCursor>(*this, startOffset));
    }

    Result<> reopenHostPath() override {
        return std::monostate{};
    }

    Result<> reopenFromDirectory(int /*dirFd*/, const char* /*basename*/) override {
        return std::monostate{};
    }

    [[nodiscard]] FileIdentity fileIdentity() const override {
        FileIdentity id;
        id.size = totalSize_;
        return id;
    }

private:
    std::string line0_;
    std::uint64_t giantStart_ = 0;
    std::uint64_t giantEnd_ = 0;
    std::string line2_;
    std::uint64_t totalSize_ = 0;
    bool giantRegionRead_ = false;
};

} // namespace

class SearchPcre2AndCroaringTest : public QObject {
    Q_OBJECT

private slots:
    void rejectsNewlinePatternsAndAllowsEscapedBackslashN() {
        const std::vector<std::pair<std::string, bool>> rejected = {
            {"foo\nbar", true},      {"foo\rbar", true},      {"foo\\nbar", true},
            {"foo\\rbar", true},     {"foo\\x0abar", true},   {"foo\\x0Abar", true},
            {"foo\\x0dbar", true},   {"foo\\x{0a}bar", true}, {"foo\\u000abar", true},
            {"foo\\u000dbar", true}, {"foo[\\n]bar", true},   {"foo\\Q\\n\\Ebar", true},
            {"raw\nliteral", false}, {"raw\rliteral", false},
        };

        for (const auto& [pat, isRegex] : rejected) {
            Pcre2SearchBackend backend;
            SearchQuery q;
            q.pattern = pat;
            q.isRegex = isRegex;
            const auto res = backend.compile(q);
            QVERIFY2(!isOk(res), ("Expected InvalidRegex for pattern: " + pat).c_str());
            QCOMPARE(getError(res).code, ErrorCode::InvalidRegex);
        }

        // Escaped literal backslash followed by 'n' must be allowed.
        Pcre2SearchBackend backend;
        SearchQuery allowed;
        allowed.pattern = R"(\\n)";
        allowed.isRegex = true;
        QVERIFY(isOk(backend.compile(allowed)));
    }

    void forceJitFailureFallsBackToInterpreter() {
        ForceJitGuard guard(true);
        Pcre2SearchBackend backend;
        SearchQuery q;
        q.pattern = "ERROR";
        q.isRegex = true;
        q.caseSensitive = true;
        q.preferVectorscan = true;

        const auto res = backend.compile(q);
        QVERIFY(isOk(res));
        const CompiledSearchPlan plan = std::get<CompiledSearchPlan>(res);
        QCOMPARE(plan.activeEngine, SearchEngineKind::Pcre2Interpreter);
        QCOMPARE(plan.fallback, FallbackReason::JitBlockedByPolicy);

        std::vector<LineNumber> hits;
        const std::string block = "INFO ok\nERROR boom\n";
        const std::vector<std::uint32_t> starts = {0U, 8U};
        const auto scanRes =
            backend.scanBlock(block, 10, starts, [&](LineNumber line, MatchOutcome outcome) {
                QCOMPARE(outcome, MatchOutcome::Matched);
                hits.push_back(line);
            });
        QVERIFY(isOk(scanRes));
        QCOMPARE(hits.size(), static_cast<std::size_t>(1));
        QCOMPARE(hits[0], static_cast<LineNumber>(11));
    }

    void literalModeOmitsUcpAndMatchesMetacharacters() {
        Pcre2SearchBackend backend;
        SearchQuery q;
        q.pattern = "a[b]+(c)$";
        q.isRegex = false;
        q.caseSensitive = false;
        q.preferVectorscan = false;

        const auto res = backend.compile(q);
        QVERIFY(isOk(res));
        const CompiledSearchPlan plan = std::get<CompiledSearchPlan>(res);
        QCOMPARE(plan.fallback, FallbackReason::DisabledByUser);

        std::vector<LineNumber> hits;
        const std::string block = "prefix A[B]+(C)$ suffix\nabbc\n";
        const std::vector<std::uint32_t> starts = {0U, 24U};
        QVERIFY(
            isOk(backend.scanBlock(block, 0, starts, [&](LineNumber line, MatchOutcome outcome) {
                QCOMPARE(outcome, MatchOutcome::Matched);
                hits.push_back(line);
            })));
        QCOMPARE(hits.size(), static_cast<std::size_t>(1));
        QCOMPARE(hits[0], static_cast<LineNumber>(0));

        std::vector<HighlightSpan> spans;
        QVERIFY(isOk(backend.extractVisibleSpans("prefix A[B]+(C)$ suffix\r\n", spans)));
        QCOMPARE(spans.size(), static_cast<std::size_t>(1));
        QCOMPARE(spans[0].startByte, static_cast<std::uint32_t>(7));
        QCOMPARE(spans[0].lengthBytes, static_cast<std::uint32_t>(9));
    }

    void crlfStripsSingleTrailingCrInScanAndSpans() {
        Pcre2SearchBackend backend;
        SearchQuery q;
        q.pattern = "^foo$";
        q.isRegex = true;

        QVERIFY(isOk(backend.compile(q)));

        // Line 0: foo\r\n (match), Line 1: foo\n (match), Line 2: foo\r\r\n (no match),
        // Line 3: foo (match).
        const std::string block = "foo\r\nfoo\nfoo\r\r\nfoo";
        const std::vector<std::uint32_t> starts = {0U, 5U, 9U, 15U};
        std::vector<LineNumber> hits;
        QVERIFY(
            isOk(backend.scanBlock(block, 0, starts, [&](LineNumber line, MatchOutcome outcome) {
                QCOMPARE(outcome, MatchOutcome::Matched);
                hits.push_back(line);
            })));
        const std::vector<LineNumber> expected = {0, 1, 3};
        QCOMPARE(hits, expected);

        std::vector<HighlightSpan> spans;
        QVERIFY(isOk(backend.extractVisibleSpans("foo\r\n", spans)));
        QCOMPARE(spans.size(), static_cast<std::size_t>(1));
        QCOMPARE(spans[0].startByte, static_cast<std::uint32_t>(0));
        QCOMPARE(spans[0].lengthBytes, static_cast<std::uint32_t>(3));

        QVERIFY(isOk(backend.extractVisibleSpans("foo\r\r\n", spans)));
        QVERIFY(spans.empty());
    }

    void redosPatternRoutesLimitExceededToExcludedBuckets() {
        // Include a trailing 'b' after '!' so PCRE2's required-character ('b') pre-scan
        // passes and exercises real catastrophic backtracking against match_limit = 100000.
        const std::string redosLine = std::string(35U, 'a') + "!b";
        const std::string logData = "ok line\n" + redosLine + "\n" + "aaab\n" + "another ok\n";
        MemoryByteSource source(logData);
        LineIndexer indexer;
        std::stop_source stopSrc;
        QVERIFY(isOk(indexer.start(source, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                   stopSrc.get_token())));
        indexer.markSourceComplete();
        const auto snap = indexer.snapshot();
        QVERIFY(snap != nullptr);
        QCOMPARE(snap->totalLines, static_cast<LineNumber>(4));

        SearchCoordinatorOptions opts;
        opts.workerThreads = 1;
        SearchCoordinator coordinator(source, indexer, opts);
        SearchQuery q;
        q.pattern = "(a+)+b";
        q.isRegex = true;
        q.preferVectorscan = false;

        const auto res =
            coordinator.startSearch(*snap, q, LineEndingMode::Lf, {}, stopSrc.get_token());
        QVERIFY(isOk(res));

        const auto ms = coordinator.latestMatchSet();
        QVERIFY(ms != nullptr);
        QCOMPARE(ms->scannedLineCount, static_cast<LineNumber>(4));
        QCOMPARE(ms->indeterminateCount, static_cast<LineNumber>(1));
        QCOMPARE(ms->oversizedSkippedCount, static_cast<LineNumber>(0));
        QVERIFY(ms->isExcluded(1));
        QVERIFY(!ms->isMatched(1));
        // Positive matches: only line 2 ("aaab").
        QCOMPARE(ms->totalMatches(false), static_cast<LineNumber>(1));
        QCOMPARE(ms->lineAtDisplayRow(0, false), std::optional<LineNumber>(2));
        // Inverted (NOT) matches: lines 0 and 3 (line 1 is excluded, line 2 matched).
        QCOMPARE(ms->totalMatches(true), static_cast<LineNumber>(2));
        QCOMPARE(ms->lineAtDisplayRow(0, true), std::optional<LineNumber>(0));
        QCOMPARE(ms->lineAtDisplayRow(1, true), std::optional<LineNumber>(3));
        QVERIFY(!ms->displayRowForLine(1, true).has_value());

        // Also verify Stage 2 interactive limits (match_limit=10000) report DepthLimitExceeded.
        std::vector<HighlightSpan> spans;
        const auto stage2Res = coordinator.activeBackend()->extractVisibleSpans(redosLine, spans);
        QVERIFY(!isOk(stage2Res));
        QCOMPARE(getError(stage2Res).code, ErrorCode::DepthLimitExceeded);
    }

    void transient4To16MiBLineAndOversizedSkip() {
        // Part A: 5 MiB searchable line (> 4 MiB, <= 16 MiB) must be scanned and matched.
        const std::size_t fiveMiB = 5ULL * 1024ULL * 1024ULL;
        std::string fiveMiBLog = "short0\n";
        fiveMiBLog.append(fiveMiB, 'x');
        fiveMiBLog.append("NEEDLE_5MIB\n");
        fiveMiBLog.append("short2\n");

        MemoryByteSource fiveSrc(std::move(fiveMiBLog));
        LineIndexer fiveIndexer;
        std::stop_source stopSrc;
        QVERIFY(isOk(fiveIndexer.start(fiveSrc, EncodingId::Utf8, FramingClass::AsciiSuperset, 1,
                                       {}, stopSrc.get_token())));
        fiveIndexer.markSourceComplete();
        const auto fiveSnap = fiveIndexer.snapshot();
        QVERIFY(fiveSnap != nullptr);
        QCOMPARE(fiveSnap->totalLines, static_cast<LineNumber>(3));

        SearchCoordinatorOptions opts;
        opts.workerThreads = 2;
        SearchCoordinator fiveCoord(fiveSrc, fiveIndexer, opts);
        SearchQuery q;
        q.pattern = "NEEDLE_5MIB";
        q.isRegex = false;
        QVERIFY(
            isOk(fiveCoord.startSearch(*fiveSnap, q, LineEndingMode::Lf, {}, stopSrc.get_token())));
        const auto fiveMs = fiveCoord.latestMatchSet();
        QVERIFY(fiveMs != nullptr);
        QCOMPARE(fiveMs->oversizedSkippedCount, static_cast<LineNumber>(0));
        QCOMPARE(fiveMs->totalMatches(false), static_cast<LineNumber>(1));
        QCOMPARE(fiveMs->lineAtDisplayRow(0, false), std::optional<LineNumber>(1));

        // Part B: 17 MiB line (> 16 MiB) must be skipped from offsets without reading its bytes.
        const std::uint64_t seventeenMiB =
            (17ULL * 1024ULL * 1024ULL) + 1ULL; // includes trailing LF
        SparseGiantLineByteSource giantSrc("HIT first\n", seventeenMiB, "HIT last\n");
        LineIndexer giantIndexer;
        giantIndexer.setSource(&giantSrc);

        DocumentSnapshot giantSnap;
        giantSnap.generation = 1;
        giantSnap.epoch = 1;
        giantSnap.totalLines = 3;
        giantSnap.indexedBytes = giantSrc.size();
        giantSnap.isSourceComplete = true;
        giantSnap.encoding = EncodingId::Utf8;
        giantSnap.framing = FramingClass::AsciiSuperset;
        auto page = std::make_shared<CheckpointPage>();
        page->offsets[0] = 0;
        giantSnap.pages.push_back(page);

        // Populate giantLineOffsets every 64 KiB so SearchCoordinator skips the >16 MiB body
        // without calling readSpan/readNext inside the giant line.
        auto giantMap = std::make_shared<GiantLineOffsetMap>();
        std::vector<ByteOffset> intra;
        for (ByteOffset off = 10ULL + kGiantLineStrideBytes; off < 10ULL + seventeenMiB;
             off += kGiantLineStrideBytes) {
            intra.push_back(off);
        }
        giantMap->emplace(1, std::move(intra));
        giantSnap.giantLineOffsets = giantMap;

        SearchCoordinator giantCoord(giantSrc, giantIndexer, opts);
        SearchQuery hitQuery;
        hitQuery.pattern = "HIT";
        hitQuery.isRegex = false;
        const auto giantRes = giantCoord.startSearch(giantSnap, hitQuery, LineEndingMode::Lf, {},
                                                     stopSrc.get_token());
        QVERIFY(isOk(giantRes));
        const auto giantMs = giantCoord.latestMatchSet();
        QVERIFY(giantMs != nullptr);
        QCOMPARE(giantMs->oversizedSkippedCount, static_cast<LineNumber>(1));
        QVERIFY(giantMs->isExcluded(1));
        QCOMPARE(giantMs->totalMatches(false), static_cast<LineNumber>(2));
        QCOMPARE(giantMs->lineAtDisplayRow(0, false), std::optional<LineNumber>(0));
        QCOMPARE(giantMs->lineAtDisplayRow(1, false), std::optional<LineNumber>(2));
        QCOMPARE(giantMs->totalMatches(true), static_cast<LineNumber>(0));
        QVERIFY(!giantSrc.giantRegionRead());
    }

    void croaringMultiBucketInvertedRankParity() {
        constexpr LineNumber kTotalLines = 140000; // Spans 3 buckets of 65,536 lines.
        MatchSetBuilder builder(42, 7, 4);

        std::vector<bool> refMatched(static_cast<std::size_t>(kTotalLines), false);
        std::vector<bool> refExcluded(static_cast<std::size_t>(kTotalLines), false);

        std::size_t sliceIdx = 0;
        for (LineNumber start = 0; start < kTotalLines; start += 20000) {
            const LineNumber end = std::min<LineNumber>(start + 20000, kTotalLines);
            MatchSetBuilder::SliceResult slice;
            slice.sliceIndex = sliceIdx++;
            slice.startLine = start;
            slice.endLine = end;
            for (LineNumber ln = start; ln < end; ++ln) {
                if (ln % 13 == 0 || ln == 65535 || ln == 65536 || ln == 131071 || ln == 131072) {
                    slice.matchedLines.push_back(ln);
                    refMatched[static_cast<std::size_t>(ln)] = true;
                } else if (ln % 37 == 0 || ln == 65534 || ln == 65537) {
                    slice.indeterminateLines.push_back(ln);
                    refExcluded[static_cast<std::size_t>(ln)] = true;
                } else if (ln % 997 == 0) {
                    slice.oversizedLines.push_back(ln);
                    refExcluded[static_cast<std::size_t>(ln)] = true;
                }
            }
            QVERIFY(builder.submitSlice(std::move(slice)));
        }

        const auto ms = builder.buildSnapshot();
        std::vector<LineNumber> expectedPos;
        std::vector<LineNumber> expectedNeg;
        for (LineNumber ln = 0; ln < kTotalLines; ++ln) {
            const std::size_t i = static_cast<std::size_t>(ln);
            if (refMatched[i] && !refExcluded[i]) {
                expectedPos.push_back(ln);
            } else if (!refMatched[i] && !refExcluded[i]) {
                expectedNeg.push_back(ln);
            }
        }

        QCOMPARE(ms->totalMatches(false), static_cast<LineNumber>(expectedPos.size()));
        QCOMPARE(ms->totalMatches(true), static_cast<LineNumber>(expectedNeg.size()));

        // Verify sampled + bucket-boundary exact roundtrip parity.
        for (std::size_t row = 0; row < expectedPos.size(); row += 97) {
            const LineNumber ln = expectedPos[row];
            QCOMPARE(ms->lineAtDisplayRow(static_cast<LineNumber>(row), false),
                     std::optional<LineNumber>(ln));
            QCOMPARE(ms->displayRowForLine(ln, false),
                     std::optional<LineNumber>(static_cast<LineNumber>(row)));
        }
        for (std::size_t row = 0; row < expectedNeg.size(); row += 101) {
            const LineNumber ln = expectedNeg[row];
            QCOMPARE(ms->lineAtDisplayRow(static_cast<LineNumber>(row), true),
                     std::optional<LineNumber>(ln));
            QCOMPARE(ms->displayRowForLine(ln, true),
                     std::optional<LineNumber>(static_cast<LineNumber>(row)));
        }
        QVERIFY(!ms->displayRowForLine(65534, false).has_value());
        QVERIFY(!ms->displayRowForLine(65534, true).has_value());
        QVERIFY(!ms->displayRowForLine(65537, false).has_value());
        QVERIFY(!ms->displayRowForLine(65537, true).has_value());
    }

    void contiguousWatermarkOutOfOrderSlices() {
        MatchSetBuilder builder(1, 1, 4);

        MatchSetBuilder::SliceResult s2;
        s2.sliceIndex = 2;
        s2.startLine = 128;
        s2.endLine = 192;
        s2.matchedLines = {150};
        QVERIFY(builder.submitSlice(std::move(s2)));
        QCOMPARE(builder.scannedLineCount(), static_cast<LineNumber>(0));
        QCOMPARE(builder.bufferedSliceCount(), static_cast<std::size_t>(1));

        MatchSetBuilder::SliceResult s1;
        s1.sliceIndex = 1;
        s1.startLine = 64;
        s1.endLine = 128;
        s1.matchedLines = {80};
        QVERIFY(builder.submitSlice(std::move(s1)));
        QCOMPARE(builder.scannedLineCount(), static_cast<LineNumber>(0));
        QCOMPARE(builder.bufferedSliceCount(), static_cast<std::size_t>(2));
        auto snap0 = builder.buildSnapshot();
        QCOMPARE(snap0->totalMatches(false), static_cast<LineNumber>(0));

        MatchSetBuilder::SliceResult s0;
        s0.sliceIndex = 0;
        s0.startLine = 0;
        s0.endLine = 64;
        s0.matchedLines = {10};
        QVERIFY(builder.submitSlice(std::move(s0)));
        QCOMPARE(builder.scannedLineCount(), static_cast<LineNumber>(192));
        QCOMPARE(builder.bufferedSliceCount(), static_cast<std::size_t>(0));
        auto snap1 = builder.buildSnapshot();
        QCOMPARE(snap1->totalMatches(false), static_cast<LineNumber>(3));
        QCOMPARE(snap1->lineAtDisplayRow(0, false), std::optional<LineNumber>(10));
        QCOMPARE(snap1->lineAtDisplayRow(1, false), std::optional<LineNumber>(80));
        QCOMPARE(snap1->lineAtDisplayRow(2, false), std::optional<LineNumber>(150));
    }

    void appendTailScanPreservesPriorSnapshotAndScansNewLines() {
        std::string data = "INFO a\nERROR b\nINFO c\n";
        MemoryByteSource source(data);
        LineIndexer indexer;
        std::stop_source stopSrc;
        QVERIFY(isOk(indexer.start(source, EncodingId::Utf8, FramingClass::AsciiSuperset, 5, {},
                                   stopSrc.get_token())));
        auto snap1 = indexer.snapshot();
        QVERIFY(snap1 != nullptr);

        SearchCoordinator coordinator(source, indexer);
        SearchQuery q;
        q.pattern = "ERROR";
        q.isRegex = false;
        QVERIFY(
            isOk(coordinator.startSearch(*snap1, q, LineEndingMode::Lf, {}, stopSrc.get_token())));
        auto ms1 = coordinator.latestMatchSet();
        QVERIFY(ms1 != nullptr);
        QCOMPARE(ms1->totalMatches(false), static_cast<LineNumber>(1));
        QCOMPARE(ms1->scannedLineCount, static_cast<LineNumber>(3));

        // Append two new lines under the same ContentGeneration.
        data += "ERROR d\nINFO e\n";
        source.setBytes(data);
        QVERIFY(isOk(indexer.start(source, EncodingId::Utf8, FramingClass::AsciiSuperset, 5, {},
                                   stopSrc.get_token())));
        auto snap2 = indexer.snapshot();
        QVERIFY(snap2 != nullptr);
        QCOMPARE(snap2->totalLines, static_cast<LineNumber>(5));

        QVERIFY(isOk(coordinator.appendTailScan(*snap2, 3, stopSrc.get_token())));
        auto ms2 = coordinator.latestMatchSet();
        QVERIFY(ms2 != nullptr);
        QCOMPARE(ms2->scannedLineCount, static_cast<LineNumber>(5));
        QCOMPARE(ms2->totalMatches(false), static_cast<LineNumber>(2));
        QCOMPARE(ms2->lineAtDisplayRow(0, false), std::optional<LineNumber>(1));
        QCOMPARE(ms2->lineAtDisplayRow(1, false), std::optional<LineNumber>(3));
        // Previously published snapshot must remain immutable.
        QCOMPARE(ms1->scannedLineCount, static_cast<LineNumber>(3));
        QCOMPARE(ms1->totalMatches(false), static_cast<LineNumber>(1));

        // Generation mismatch must fail with InvalidInput.
        DocumentSnapshot wrongGen = *snap2;
        wrongGen.generation = 6;
        const auto mismatch = coordinator.appendTailScan(wrongGen, 5, stopSrc.get_token());
        QVERIFY(!isOk(mismatch));
        QCOMPARE(getError(mismatch).code, ErrorCode::InvalidInput);
    }

    void overviewBinsHandleZeroHitsAndLogScaling() {
        MatchSetBuilder emptyBuilder(1, 1, 1);
        MatchSetBuilder::SliceResult emptySlice;
        emptySlice.sliceIndex = 0;
        emptySlice.startLine = 0;
        emptySlice.endLine = 100;
        QVERIFY(emptyBuilder.submitSlice(std::move(emptySlice)));
        const auto emptyMs = emptyBuilder.buildSnapshot();

        std::vector<float> bins(10, 99.0F);
        emptyMs->populateOverviewBins(10, false, bins);
        for (float h : bins) {
            QCOMPARE(h, 0.0F);
        }

        // Populated bins with unequal densities should follow log1p(hits) / log1p(maxHits).
        MatchSetBuilder denseBuilder(1, 1, 1);
        MatchSetBuilder::SliceResult s;
        s.sliceIndex = 0;
        s.startLine = 0;
        s.endLine = 100;
        s.matchedLines = {0, 10, 11, 12, 13, 14, 15, 16, 17, 18};
        QVERIFY(denseBuilder.submitSlice(std::move(s)));
        const auto denseMs = denseBuilder.buildSnapshot();

        std::vector<float> out(10, 0.0F);
        denseMs->populateOverviewBins(10, false, out);
        const float expectedBin0 = static_cast<float>(std::log1p(1.0) / std::log1p(9.0));
        QVERIFY(std::fabs(out[0] - expectedBin0) < 1e-4F);
        QVERIFY(std::fabs(out[1] - 1.0F) < 1e-4F);
        QCOMPARE(out[2], 0.0F);
    }

    void atomicExportMatchesAndInvertedExport() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const std::string data = "INFO 0\nERROR 1\nINFO 2\nERROR 3\n";
        MemoryByteSource source(data);
        LineIndexer indexer;
        std::stop_source stopSrc;
        QVERIFY(isOk(indexer.start(source, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                   stopSrc.get_token())));
        indexer.markSourceComplete();
        const auto snap = indexer.snapshot();

        SearchCoordinator coordinator(source, indexer);
        SearchQuery q;
        q.pattern = "ERROR";
        q.isRegex = false;
        QVERIFY(
            isOk(coordinator.startSearch(*snap, q, LineEndingMode::Lf, {}, stopSrc.get_token())));

        const std::filesystem::path posPath =
            QDir(tempDir.path()).filePath(QStringLiteral("pos.log")).toStdString();
        QVERIFY(isOk(coordinator.exportMatches(posPath, false, stopSrc.get_token())));

        QFile posFile(QString::fromStdString(posPath.string()));
        QVERIFY(posFile.open(QIODevice::ReadOnly));
        QCOMPARE(posFile.readAll(), QByteArray("ERROR 1\nERROR 3\n"));
        posFile.close();

        const std::filesystem::path invPath =
            QDir(tempDir.path()).filePath(QStringLiteral("inv.log")).toStdString();
        QVERIFY(isOk(coordinator.exportMatches(invPath, true, stopSrc.get_token())));

        QFile invFile(QString::fromStdString(invPath.string()));
        QVERIFY(invFile.open(QIODevice::ReadOnly));
        QCOMPARE(invFile.readAll(), QByteArray("INFO 0\nINFO 2\n"));
        invFile.close();

        // Ensure no lingering temp files remain.
        const QStringList entries =
            QDir(tempDir.path()).entryList(QDir::Files | QDir::NoDotAndDotDot);
        QCOMPARE(entries.size(), 2);
    }

    void invalidUtf8SanitizationAndUtf16Decoding() {
        // Invalid UTF-8 bytes (0xFF, 0xFE) must not break matching.
        std::string invalidUtf8 = "bad\xFF\xFE"
                                  "ERROR here\nINFO ok\n";
        MemoryByteSource utf8Src(std::move(invalidUtf8));
        LineIndexer utf8Idx;
        std::stop_source stopSrc;
        QVERIFY(isOk(utf8Idx.start(utf8Src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                   stopSrc.get_token())));
        utf8Idx.markSourceComplete();
        const auto utf8Snap = utf8Idx.snapshot();

        SearchCoordinator utf8Coord(utf8Src, utf8Idx);
        SearchQuery q;
        q.pattern = "ERROR";
        q.isRegex = false;
        QVERIFY(
            isOk(utf8Coord.startSearch(*utf8Snap, q, LineEndingMode::Lf, {}, stopSrc.get_token())));
        QCOMPARE(utf8Coord.latestMatchSet()->totalMatches(false), static_cast<LineNumber>(1));
        QCOMPARE(utf8Coord.latestMatchSet()->lineAtDisplayRow(0, false),
                 std::optional<LineNumber>(0));

        // UTF-16LE decoded without offset maps.
        auto toUtf16Le = [](std::string_view ascii) {
            std::string out;
            out.reserve(ascii.size() * 2U);
            for (char c : ascii) {
                out.push_back(c);
                out.push_back('\0');
            }
            return out;
        };
        MemoryByteSource u16Src(toUtf16Le("INFO line0\nERROR line1\n"));
        LineIndexer u16Idx;
        QVERIFY(isOk(u16Idx.start(u16Src, EncodingId::Utf16Le, FramingClass::Utf16Le, 1, {},
                                  stopSrc.get_token())));
        u16Idx.markSourceComplete();
        const auto u16Snap = u16Idx.snapshot();

        SearchCoordinator u16Coord(u16Src, u16Idx);
        QVERIFY(
            isOk(u16Coord.startSearch(*u16Snap, q, LineEndingMode::Lf, {}, stopSrc.get_token())));
        QCOMPARE(u16Coord.latestMatchSet()->totalMatches(false), static_cast<LineNumber>(1));
        QCOMPARE(u16Coord.latestMatchSet()->lineAtDisplayRow(0, false),
                 std::optional<LineNumber>(1));
    }
};

QTEST_GUILESS_MAIN(SearchPcre2AndCroaringTest)
#include "tst_search_pcre2_and_croaring.moc"
