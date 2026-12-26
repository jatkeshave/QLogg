// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/DocumentSnapshot.h"
#include "qlogg/core/IByteSource.h"
#include "qlogg/core/ITextDecoder.h"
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
#include <atomic>
#include <chrono>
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

class FailingByteSource final : public IByteSource {
public:
    explicit FailingByteSource(std::string bytes) : data_(std::move(bytes)) {}

    void setFailOpenCursor(bool fail) noexcept {
        failOpenCursor_ = fail;
    }
    void setFailReadAfterBytes(std::uint64_t threshold) noexcept {
        failReadAfterBytes_ = threshold;
        hasReadFailThreshold_ = true;
    }
    void setShortEofBytes(std::size_t maxBytes) noexcept {
        shortEofBytes_ = maxBytes;
        hasShortEof_ = true;
    }

    [[nodiscard]] std::uint64_t size() const override {
        return data_.size();
    }

    Result<std::uint64_t> refreshSize() override {
        return static_cast<std::uint64_t>(data_.size());
    }

    Result<std::size_t> readSpan(ByteOffset offset, std::span<std::byte> out) override {
        if (offset >= data_.size() || out.empty()) {
            return std::size_t{0};
        }
        const std::size_t avail = data_.size() - static_cast<std::size_t>(offset);
        const std::size_t n = std::min(avail, out.size());
        std::memcpy(out.data(), data_.data() + static_cast<std::size_t>(offset), n);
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
        if (failOpenCursor_) {
            return makeError(ErrorCode::IoError, "Simulated openSequentialCursor failure.");
        }
        class FailingCursor final : public ISequentialCursor {
        public:
            FailingCursor(const FailingByteSource& owner, ByteOffset pos)
                : owner_(owner), pos_(pos) {}

            Result<std::size_t> readNext(std::span<std::byte> out) override {
                if (owner_.hasReadFailThreshold_ && pos_ >= owner_.failReadAfterBytes_) {
                    return makeError(ErrorCode::IoError, "Simulated cursor read failure.");
                }
                const std::size_t limit = owner_.hasShortEof_
                                              ? std::min(owner_.data_.size(), owner_.shortEofBytes_)
                                              : owner_.data_.size();
                if (pos_ >= limit || out.empty()) {
                    return std::size_t{0};
                }
                const std::size_t avail = limit - static_cast<std::size_t>(pos_);
                const std::size_t n = std::min(avail, out.size());
                std::memcpy(out.data(), owner_.data_.data() + static_cast<std::size_t>(pos_), n);
                pos_ += n;
                return n;
            }

            [[nodiscard]] ByteOffset position() const override {
                return pos_;
            }

        private:
            const FailingByteSource& owner_;
            ByteOffset pos_ = 0;
        };
        return std::unique_ptr<ISequentialCursor>(
            std::make_unique<FailingCursor>(*this, startOffset));
    }

    Result<> reopenHostPath() override {
        return std::monostate{};
    }

    Result<> reopenFromDirectory(int /*dirFd*/, const char* /*basename*/) override {
        return std::monostate{};
    }

    [[nodiscard]] FileIdentity fileIdentity() const override {
        FileIdentity id;
        id.size = data_.size();
        return id;
    }

private:
    std::string data_;
    bool failOpenCursor_ = false;
    bool hasReadFailThreshold_ = false;
    std::uint64_t failReadAfterBytes_ = 0;
    bool hasShortEof_ = false;
    std::size_t shortEofBytes_ = 0;
};

// Minimal ASCII UTF-32LE/BE + AsciiUtf8Utf16 decoder for testing UTF-32 framing paths in
// SearchCoordinator without linking qlogg_app.
class TestUtf32CapableDecoder final : public ITextDecoder {
public:
    Result<> decodeChunkToUtf8(EncodingId encoding, std::span<const std::byte> input,
                               bool isFinalChunk, DecodeState& state, std::string& outUtf8,
                               std::vector<std::uint32_t>* utf8ToRawOffsetMap) const override {
        if (encoding != EncodingId::Utf32Le && encoding != EncodingId::Utf32Be) {
            return fallback_.decodeChunkToUtf8(encoding, input, isFinalChunk, state, outUtf8,
                                               utf8ToRawOffsetMap);
        }
        outUtf8.clear();
        if (utf8ToRawOffsetMap != nullptr) {
            utf8ToRawOffsetMap->clear();
        }
        const bool be = (encoding == EncodingId::Utf32Be);
        for (std::size_t i = 0U; i + 4U <= input.size(); i += 4U) {
            const std::uint8_t ch = static_cast<std::uint8_t>(be ? input[i + 3U] : input[i]);
            outUtf8.push_back(static_cast<char>(ch));
            if (utf8ToRawOffsetMap != nullptr) {
                utf8ToRawOffsetMap->push_back(static_cast<std::uint32_t>(i));
            }
        }
        if (utf8ToRawOffsetMap != nullptr) {
            utf8ToRawOffsetMap->push_back(static_cast<std::uint32_t>(input.size()));
        }
        return std::monostate{};
    }

private:
    AsciiUtf8Utf16Decoder fallback_;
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

    void pcre2ValidationUtf8AndScanEdgeCases() {
        // 1. validateSingleLinePattern escapes: \x, \u, \Q...\E, trailing backslash.
        QVERIFY(!isOk(Pcre2SearchBackend::validateSingleLinePattern("", true)));
        QVERIFY(!isOk(Pcre2SearchBackend::validateSingleLinePattern("", false)));
        QVERIFY(!isOk(Pcre2SearchBackend::validateSingleLinePattern(R"(\x{0d})", true)));
        QVERIFY(!isOk(Pcre2SearchBackend::validateSingleLinePattern(R"(\x{0000000a})", true)));
        QVERIFY(!isOk(Pcre2SearchBackend::validateSingleLinePattern(R"(\u{0a})", true)));
        QVERIFY(!isOk(Pcre2SearchBackend::validateSingleLinePattern(R"(\u{0d})", true)));
        QVERIFY(!isOk(Pcre2SearchBackend::validateSingleLinePattern(R"(\x0D)", true)));
        QVERIFY(!isOk(Pcre2SearchBackend::validateSingleLinePattern(R"(\Qabc\r\E)", true)));
        QVERIFY(!isOk(Pcre2SearchBackend::validateSingleLinePattern(R"(\Q\n)", true)));

        // Non-newline escapes pass single-line validation (even malformed ones left to PCRE2).
        const std::vector<std::string> nonNewlineEscapes = {
            R"(\)",      R"(\x41)",   R"(\x4f)",  R"(\x4F)", R"(\x{41})",    R"(\x{123456789})",
            R"(\x{})",   R"(\x{ZZ})", R"(\x{41)", R"(\xZ)",  R"(\x)",        R"(\u0041)",
            R"(\u{41})", R"(\u{ZZ})", R"(\u{41)", R"(\u)",   R"(\Qabc\t\E)", R"(\Qabc)",
        };
        for (const std::string& pat : nonNewlineEscapes) {
            QVERIFY2(isOk(Pcre2SearchBackend::validateSingleLinePattern(pat, true)), pat.c_str());
        }

        // 2. isValidUtf8 full branch matrix.
        QVERIFY(Pcre2SearchBackend::isValidUtf8(""));
        QVERIFY(Pcre2SearchBackend::isValidUtf8("ASCII 0123"));
        QVERIFY(Pcre2SearchBackend::isValidUtf8("\xC2\xA0\xDF\xBF"));
        QVERIFY(Pcre2SearchBackend::isValidUtf8("\xE0\xA0\x80\xED\x80\x80\xE2\x82\xAC"));
        QVERIFY(
            Pcre2SearchBackend::isValidUtf8("\xF0\x90\x80\x80\xF1\x80\x80\x80\xF4\x80\x80\x80"));

        const std::vector<std::string> invalidUtf8Samples = {
            "\x80",             // lone continuation
            "\xC0\xAF",         // overlong 2-byte
            "\xC2",             // truncated 2-byte
            "\xC2\x20",         // bad b1 in 2-byte
            "\xE0\x80\x80",     // overlong 3-byte E0
            "\xE0\xC0\x80",     // high b1 for E0
            "\xED\xA0\x80",     // UTF-16 surrogate ED
            "\xED\x7F\x80",     // low b1 for ED
            "\xE2\x20\x80",     // bad b1 in other 3-byte
            "\xE2\x82\x20",     // bad b2 in 3-byte
            "\xE2\x82",         // truncated 3-byte
            "\xF0\x80\x80\x80", // overlong 4-byte F0
            "\xF4\x90\x80\x80", // > U+10FFFF F4
            "\xF1\x20\x80\x80", // bad b1 in other 4-byte
            "\xF1\x80\x20\x80", // bad b2 in 4-byte
            "\xF1\x80\x80\x20", // bad b3 in 4-byte
            "\xF1\x80\x80",     // truncated 4-byte
            "\xF5\x80\x80\x80", // lead > F4
            "\xFF",
        };
        for (const std::string& bad : invalidUtf8Samples) {
            QVERIFY(!Pcre2SearchBackend::isValidUtf8(bad));
        }

        // 3. Uncompiled backend errors on all scan/span methods.
        {
            Pcre2SearchBackend uncompiled;
            QVERIFY(!uncompiled.isCompiled());
            const std::vector<std::uint32_t> starts = {0U};
            std::vector<HighlightSpan> spans;
            QCOMPARE(getError(uncompiled.scanSingleLine("a", 0, true, {})).code,
                     ErrorCode::InvalidRegex);
            QCOMPARE(getError(uncompiled.scanValidatedUtf8Block("a", 0, starts, {})).code,
                     ErrorCode::InvalidRegex);
            QCOMPARE(getError(uncompiled.scanBlock("a", 0, starts, {})).code,
                     ErrorCode::InvalidRegex);
            QCOMPARE(getError(uncompiled.extractVisibleSpans("a", spans)).code,
                     ErrorCode::InvalidRegex);
        }

        // 4. Invalid regex error with offset + move semantics + activePlan.
        {
            Pcre2SearchBackend b1;
            const auto badCompile = b1.compile(SearchQuery{"(unclosed", true, true, false, false});
            QVERIFY(!isOk(badCompile));
            QCOMPARE(getError(badCompile).code, ErrorCode::InvalidRegex);
            QVERIFY(getError(badCompile).message.find("at offset") != std::string::npos);

            QVERIFY(isOk(b1.compile(SearchQuery{"ERR", true, true, false, true})));
            QVERIFY(b1.isCompiled());
            QCOMPARE(b1.activePlan().activeEngine, SearchEngineKind::Pcre2Jit);
            Pcre2SearchBackend b2(std::move(b1));
            Pcre2SearchBackend b3;
            b3 = std::move(b2);
            QVERIFY(b3.isCompiled());

            // scanSingleLine: validated/unvalidated, match/nomatch, empty sink, invalid UTF-8 err.
            std::vector<LineNumber> singleHits;
            QVERIFY(
                isOk(b3.scanSingleLine("ERR ok\r\n", 5, true, [&](LineNumber ln, MatchOutcome o) {
                    QCOMPARE(o, MatchOutcome::Matched);
                    singleHits.push_back(ln);
                })));
            QCOMPARE(singleHits, std::vector<LineNumber>({5}));
            QVERIFY(isOk(b3.scanSingleLine("ERR ok\n", 6, false, {})));
            QVERIFY(isOk(b3.scanSingleLine("INFO ok\n", 7, true, {})));
            const auto utfErr = b3.scanSingleLine("bad\xFF\n", 8, false, {});
            QVERIFY(!isOk(utfErr));
            QCOMPARE(getError(utfErr).code, ErrorCode::InvalidRegex);

            // scanValidatedUtf8Block: invalid lineStarts + empty sink.
            QCOMPARE(getError(b3.scanValidatedUtf8Block("abc", 0, {10U}, {})).code,
                     ErrorCode::InvalidInput);
            QCOMPARE(getError(b3.scanValidatedUtf8Block("abcdef", 0, {4U, 2U}, {})).code,
                     ErrorCode::InvalidInput);
            QVERIFY(isOk(b3.scanValidatedUtf8Block("ERR\nINFO\n", 0, {0U, 4U}, {})));
        }

        // 5. scanBlock on invalid UTF-8 block (lines 505-543) + ReDoS LimitExceeded in all paths.
        {
            Pcre2SearchBackend redos;
            QVERIFY(isOk(redos.compile(SearchQuery{"(a+)+b", true, true, false, false})));
            const std::string pathological = std::string(35U, 'a') + "!b";

            // scanSingleLine limit exceeded with sink and null sink.
            std::vector<MatchOutcome> outcomes;
            QVERIFY(
                isOk(redos.scanSingleLine(pathological, 1, true, [&](LineNumber, MatchOutcome o) {
                    outcomes.push_back(o);
                })));
            QCOMPARE(outcomes, std::vector<MatchOutcome>({MatchOutcome::LimitExceeded}));
            QVERIFY(isOk(redos.scanSingleLine(pathological, 1, true, {})));

            // scanValidatedUtf8Block limit exceeded with null sink.
            QVERIFY(isOk(redos.scanValidatedUtf8Block(pathological + "\n", 0, {0U}, {})));

            // scanBlock with invalid UTF-8 block: valid match, nomatch, limit exceeded, then bad
            // UTF-8 line triggering PCRE2 UTF error, plus invalid lineStarts check.
            std::string mixedInvalid = "aaab\nno\n";
            mixedInvalid += pathological;
            mixedInvalid += "\nbad\xFFline\n";
            const std::vector<std::uint32_t> starts = {
                0U, 5U, 8U, static_cast<std::uint32_t>(9U + pathological.size())};
            QCOMPARE(getError(redos.scanBlock(mixedInvalid, 0, {999U}, {})).code,
                     ErrorCode::InvalidInput);
            QCOMPARE(getError(redos.scanBlock(mixedInvalid, 0, {8U, 5U}, {})).code,
                     ErrorCode::InvalidInput);

            std::vector<std::pair<LineNumber, MatchOutcome>> events;
            const auto invRes =
                redos.scanBlock(mixedInvalid, 10, starts,
                                [&](LineNumber ln, MatchOutcome o) { events.emplace_back(ln, o); });
            QVERIFY(!isOk(invRes));
            QCOMPARE(getError(invRes).code, ErrorCode::InvalidRegex);
            QCOMPARE(events.size(), std::size_t{2});
            QCOMPARE(events[0], std::make_pair(LineNumber{10}, MatchOutcome::Matched));
            QCOMPARE(events[1], std::make_pair(LineNumber{12}, MatchOutcome::LimitExceeded));

            // Null sink on invalid UTF-8 block path.
            QVERIFY(!isOk(redos.scanBlock(mixedInvalid, 0, starts, {})));
        }

        // 6. extractVisibleSpans: empty line, multi-match, zero-length matches over ASCII & UTF-8,
        //    and invalid UTF-8 line error.
        {
            Pcre2SearchBackend zeroLen;
            QVERIFY(isOk(zeroLen.compile(SearchQuery{"a*", true, true, false, false})));
            std::vector<HighlightSpan> spans;
            QVERIFY(isOk(zeroLen.extractVisibleSpans("", spans)));
            QVERIFY(spans.empty());

            // Subject has 2-byte 'é' (C3 A9), 4-byte '🚀' (F0 9F 9A 80), and "aa".
            const std::string utf8Line = "\xC3\xA9\xF0\x9F\x9A\x80"
                                         "aa\n";
            QVERIFY(isOk(zeroLen.extractVisibleSpans(utf8Line, spans)));
            QCOMPARE(spans.size(), std::size_t{1});
            QCOMPARE(spans[0].startByte, std::uint32_t{6});
            QCOMPARE(spans[0].lengthBytes, std::uint32_t{2});

            // Lookahead zero-length pattern produces 0 non-empty spans without infinite loop.
            Pcre2SearchBackend look;
            QVERIFY(isOk(look.compile(SearchQuery{"(?=a)", true, true, false, false})));
            QVERIFY(isOk(look.extractVisibleSpans("ba\xC3\xA9"
                                                  "a",
                                                  spans)));
            QVERIFY(spans.empty());

            // Invalid UTF-8 line returns InvalidRegex.
            QCOMPARE(getError(zeroLen.extractVisibleSpans("ok\xFF", spans)).code,
                     ErrorCode::InvalidRegex);
        }
    }

    void searchCoordinatorConfigEmptyMultiSliceAndCancellation() {
        // 1. Default/configured worker thread counts, setDecoder, idle cancel, empty snapshot.
        MemoryByteSource emptySrc("");
        LineIndexer emptyIdx;
        std::stop_source stopSrc;
        QVERIFY(isOk(emptyIdx.start(emptySrc, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                    stopSrc.get_token())));
        emptyIdx.markSourceComplete();
        const auto emptySnap = emptyIdx.snapshot();

        SearchCoordinatorOptions autoOpts;
        autoOpts.workerThreads = 0U;
        SearchCoordinator coord(emptySrc, emptyIdx, autoOpts);
        QVERIFY(SearchCoordinator::defaultWorkerThreadCount() >= 1U);
        QCOMPARE(coord.workerThreadCount(), SearchCoordinator::defaultWorkerThreadCount());
        coord.setWorkerThreadCount(0U);
        QCOMPARE(coord.workerThreadCount(), SearchCoordinator::defaultWorkerThreadCount());
        coord.setWorkerThreadCount(100U);
        QCOMPARE(coord.workerThreadCount(), std::size_t{16});
        coord.setWorkerThreadCount(2U);
        QCOMPARE(coord.workerThreadCount(), std::size_t{2});
        coord.setDecoder(nullptr);
        coord.setDecoder(std::make_shared<AsciiUtf8Utf16Decoder>());
        coord.cancel(); // No active search -> safe no-op.
        QVERIFY(coord.latestMatchSet() == nullptr);
        QVERIFY(coord.activeBackend() == nullptr);

        // Invalid regex returns compile error.
        QCOMPARE(getError(coord.startSearch(*emptySnap, SearchQuery{"", true, true, false, true},
                                            LineEndingMode::Lf, {}, stopSrc.get_token()))
                     .code,
                 ErrorCode::InvalidRegex);
        QCOMPARE(
            getError(coord.startSearch(*emptySnap, SearchQuery{"[bad", true, true, false, false},
                                       LineEndingMode::Lf, {}, stopSrc.get_token()))
                .code,
            ErrorCode::InvalidRegex);

        // Empty snapshot search with and without onProgress.
        int emptyProgressCalls = 0;
        QVERIFY(isOk(coord.startSearch(
            *emptySnap, SearchQuery{"ERR", false, true, false, true}, LineEndingMode::Lf,
            [&](const std::shared_ptr<const MatchSet>& ms) {
                QVERIFY(ms != nullptr);
                QCOMPARE(ms->scannedLineCount, LineNumber{0});
                ++emptyProgressCalls;
            },
            stopSrc.get_token())));
        QCOMPARE(emptyProgressCalls, 1);
        QVERIFY(isOk(coord.startSearch(*emptySnap, SearchQuery{"ERR", false, true, false, false},
                                       LineEndingMode::Lf, {}, stopSrc.get_token())));

        // 2. Single line without trailing LF.
        {
            MemoryByteSource oneSrc("single ERR line");
            LineIndexer oneIdx;
            QVERIFY(isOk(oneIdx.start(oneSrc, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                      stopSrc.get_token())));
            oneIdx.markSourceComplete();
            SearchCoordinator oneCoord(oneSrc, oneIdx);
            QVERIFY(isOk(oneCoord.startSearch(*oneIdx.snapshot(),
                                              SearchQuery{"ERR", true, true, false, true},
                                              LineEndingMode::Lf, {}, stopSrc.get_token())));
            QCOMPARE(oneCoord.latestMatchSet()->totalMatches(false), LineNumber{1});
        }

        // 3. Multi-slice coalescing/splitting, 4 workers, progress callbacks, mid-search cancel,
        //    and full sanitizeUtf8ToReplacement coverage.
        std::string multiLog;
        for (int i = 0; i < 400; ++i) {
            if (i == 0) {
                // Valid + invalid 2/3/4-byte UTF-8 sequences to exercise sanitizeUtf8ToReplacement.
                multiLog.append("A\xC2\xA9\xE0\xA0\x80\xED\x80\x80\xE2\x82\xAC\xF0\x90\x80\x80"
                                "\xF1\x80\x80\x80\xF4\x80\x80\x80");
                multiLog.append("\xC2X\xE0\x80\x80\xED\xA0\x80\xE2X\x80\xE2\x82X"
                                "\xF0\x80\x80\x80\xF4\x90\x80\x80\xF1X\x80\x80\xF1\x80X\x80"
                                "\xF1\x80\x80X\x80\xFF");
                multiLog.append("HIT\n");
            } else if (i % 10 == 0) {
                multiLog.append("HIT_");
                multiLog.append(std::to_string(i));
                multiLog.push_back('\n');
            } else {
                multiLog.append("ok_");
                multiLog.append(std::to_string(i));
                multiLog.push_back('\n');
            }
        }
        // Final line with truncated 2/3/4-byte UTF-8 without trailing LF.
        multiLog.append("end\xF0\x90\x80");

        MemoryByteSource multiSrc(multiLog);
        LineIndexer multiIdx;
        QVERIFY(isOk(multiIdx.start(multiSrc, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                    stopSrc.get_token())));
        multiIdx.markSourceComplete();
        const auto multiSnap = multiIdx.snapshot();
        QCOMPARE(multiSnap->totalLines, LineNumber{401});

        SearchCoordinatorOptions multiOpts;
        multiOpts.workerThreads = 4U;
        // Coalesces ~2 checkpoints (~960 B), splits into ~4 slices.
        multiOpts.sliceTargetBytes = 1024U;
        multiOpts.progressInterval = std::chrono::milliseconds{0};
        SearchCoordinator multiCoord(multiSrc, multiIdx, multiOpts);

        std::atomic<int> progressCount{0};
        QVERIFY(isOk(multiCoord.startSearch(
            *multiSnap, SearchQuery{"HIT", true, true, false, true}, LineEndingMode::Lf,
            [&](const std::shared_ptr<const MatchSet>&) {
                progressCount.fetch_add(1, std::memory_order_relaxed);
            },
            stopSrc.get_token())));
        QVERIFY(progressCount.load() >= 2);
        QCOMPARE(multiCoord.latestMatchSet()->totalMatches(false), LineNumber{40});

        // Pre-cancelled stop token returns Cancelled.
        std::stop_source cancelledStop;
        cancelledStop.request_stop();
        QCOMPARE(getError(multiCoord.startSearch(*multiSnap,
                                                 SearchQuery{"HIT", false, true, false, false},
                                                 LineEndingMode::Lf, {}, cancelledStop.get_token()))
                     .code,
                 ErrorCode::Cancelled);

        // Mid-search cancellation via coordinator.cancel() inside onProgress.
        {
            std::string cancelLog;
            for (int i = 0; i < 1200; ++i) {
                cancelLog.append("line_payload_for_cancel_test_");
                cancelLog.append(std::to_string(i));
                cancelLog.push_back('\n');
            }
            MemoryByteSource cancelSrc(cancelLog);
            LineIndexer cancelIdx;
            QVERIFY(isOk(cancelIdx.start(cancelSrc, EncodingId::Utf8, FramingClass::AsciiSuperset,
                                         1, {}, stopSrc.get_token())));
            cancelIdx.markSourceComplete();
            SearchCoordinatorOptions cOpts;
            cOpts.workerThreads = 1U;
            cOpts.sliceTargetBytes = 1024U;
            cOpts.progressInterval = std::chrono::milliseconds{0};
            SearchCoordinator cCoord(cancelSrc, cancelIdx, cOpts);
            const auto cRes = cCoord.startSearch(
                *cancelIdx.snapshot(), SearchQuery{"payload", false, true, false, false},
                LineEndingMode::Lf,
                [&](const std::shared_ptr<const MatchSet>&) { cCoord.cancel(); },
                stopSrc.get_token());
            QVERIFY(!isOk(cRes));
            QCOMPARE(getError(cRes).code, ErrorCode::Cancelled);
        }

        // 4. I/O error paths (openSequentialCursor fail, cursor read fail, short EOF) and
        //    unsupported decoder error.
        {
            FailingByteSource failSrc(multiLog);
            LineIndexer failIdx;
            QVERIFY(isOk(failIdx.start(failSrc, EncodingId::Utf8, FramingClass::AsciiSuperset, 1,
                                       {}, stopSrc.get_token())));
            failIdx.markSourceComplete();
            const auto failSnap = failIdx.snapshot();

            SearchCoordinatorOptions fOpts;
            fOpts.workerThreads = 2U;
            fOpts.sliceTargetBytes = 1024U;
            SearchCoordinator failCoord(failSrc, failIdx, fOpts);

            failSrc.setFailOpenCursor(true);
            QCOMPARE(getError(failCoord.startSearch(*failSnap,
                                                    SearchQuery{"HIT", false, true, false, false},
                                                    LineEndingMode::Lf, {}, stopSrc.get_token()))
                         .code,
                     ErrorCode::IoError);

            failSrc.setFailOpenCursor(false);
            failSrc.setFailReadAfterBytes(1024U);
            QCOMPARE(getError(failCoord.startSearch(*failSnap,
                                                    SearchQuery{"HIT", false, true, false, false},
                                                    LineEndingMode::Lf, {}, stopSrc.get_token()))
                         .code,
                     ErrorCode::IoError);

            // Unsupported encoding in normal slice.
            DocumentSnapshot isoSnap = *failSnap;
            isoSnap.encoding = EncodingId::Iso8859_1;
            FailingByteSource cleanSrc(multiLog);
            SearchCoordinator isoCoord(cleanSrc, failIdx, fOpts);
            QCOMPARE(getError(isoCoord.startSearch(isoSnap,
                                                   SearchQuery{"HIT", false, true, false, false},
                                                   LineEndingMode::Lf, {}, stopSrc.get_token()))
                         .code,
                     ErrorCode::UnsupportedFormat);

            // Short EOF on normal slice read.
            FailingByteSource shortSrc(multiLog);
            shortSrc.setShortEofBytes(100U);
            SearchCoordinator shortCoord(shortSrc, failIdx, fOpts);
            QVERIFY(isOk(shortCoord.startSearch(*failSnap,
                                                SearchQuery{"HIT", false, true, false, false},
                                                LineEndingMode::Lf, {}, stopSrc.get_token())));
        }
    }

    void searchCoordinatorOversizedFramingsTailAndExportEdges() {
        std::stop_source stopSrc;

        // 1. Oversized checkpoint slices (cpBytes > sliceTargetBytes = 1024) across UTF-8 (valid,
        //    invalid, ReDoS, transient >1024B line), UTF-16LE, UTF-16BE, UTF-32LE, UTF-32BE.
        {
            const std::string redosLine = std::string(35U, 'a') + "!b";
            std::string oversizedUtf8;
            oversizedUtf8.append(1200U, 'x'); // > 1024 B transient buffer line
            oversizedUtf8.append("aaab\n");
            oversizedUtf8.append("bad\xFF\xFE"
                                 "aaab\n");
            oversizedUtf8.append(redosLine);
            oversizedUtf8.push_back('\n');
            oversizedUtf8.append("plain tail");

            MemoryByteSource src(oversizedUtf8);
            LineIndexer idx;
            QVERIFY(isOk(idx.start(src, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                   stopSrc.get_token())));
            idx.markSourceComplete();
            const auto snap = idx.snapshot();

            SearchCoordinatorOptions opts;
            opts.workerThreads = 1U;
            opts.sliceTargetBytes = 1024U;
            SearchCoordinator coord(src, idx, opts);

            // With preferVectorscan = true (exercises Vectorscan -> pcre2Backend() cast).
            QVERIFY(isOk(coord.startSearch(*snap, SearchQuery{"(a+)+b", true, true, false, true},
                                           LineEndingMode::Lf, {}, stopSrc.get_token())));
            QCOMPARE(coord.latestMatchSet()->totalMatches(false), LineNumber{2});
            QCOMPARE(coord.latestMatchSet()->indeterminateCount, LineNumber{1});

            // With preferVectorscan = false (exercises direct Pcre2SearchBackend cast).
            QVERIFY(isOk(coord.startSearch(*snap, SearchQuery{"aaab", false, true, false, false},
                                           LineEndingMode::Lf, {}, stopSrc.get_token())));
            QCOMPARE(coord.latestMatchSet()->totalMatches(false), LineNumber{2});

            // Unsupported encoding inside oversized checkpoint slice returns UnsupportedFormat.
            DocumentSnapshot isoSnap = *snap;
            isoSnap.encoding = EncodingId::Iso8859_1;
            QCOMPARE(
                getError(coord.startSearch(isoSnap, SearchQuery{"aaab", false, true, false, false},
                                           LineEndingMode::Lf, {}, stopSrc.get_token()))
                    .code,
                ErrorCode::UnsupportedFormat);
        }

        // Oversized checkpoints for UTF-16LE, UTF-16BE, UTF-32LE, UTF-32BE.
        auto encodeFixed = [](std::string_view ascii, std::size_t width, bool be) {
            std::string out;
            out.reserve(ascii.size() * width);
            for (char ch : ascii) {
                for (std::size_t k = 0U; k < width; ++k) {
                    const bool isDataByte = be ? (k == width - 1U) : (k == 0U);
                    out.push_back(isDataByte ? ch : '\0');
                }
            }
            return out;
        };

        std::string multiWideAscii;
        multiWideAscii.append(600U, 'm');
        multiWideAscii.append("\nNEEDLE_WIDE\n");
        multiWideAscii.append(600U, 'n');
        multiWideAscii.push_back('\n');

        struct WideCase {
            EncodingId enc;
            FramingClass framing;
            std::size_t width;
            bool be;
        };
        const std::vector<WideCase> wideCases = {
            {EncodingId::Utf16Le, FramingClass::Utf16Le, 2U, false},
            {EncodingId::Utf16Be, FramingClass::Utf16Be, 2U, true},
            {EncodingId::Utf32Le, FramingClass::Utf32Le, 4U, false},
            {EncodingId::Utf32Be, FramingClass::Utf32Be, 4U, true},
        };
        for (const WideCase& wc : wideCases) {
            MemoryByteSource wSrc(encodeFixed(multiWideAscii, wc.width, wc.be));
            LineIndexer wIdx;
            QVERIFY(isOk(wIdx.start(wSrc, wc.enc, wc.framing, 1, {}, stopSrc.get_token())));
            wIdx.markSourceComplete();
            SearchCoordinatorOptions wOpts;
            wOpts.workerThreads = 1U;
            wOpts.sliceTargetBytes = 1024U;
            wOpts.decoder = std::make_shared<TestUtf32CapableDecoder>();
            SearchCoordinator wCoord(wSrc, wIdx, wOpts);
            QVERIFY(isOk(wCoord.startSearch(*wIdx.snapshot(),
                                            SearchQuery{"NEEDLE_WIDE", false, true, false, false},
                                            LineEndingMode::Lf, {}, stopSrc.get_token())));
            QCOMPARE(wCoord.latestMatchSet()->totalMatches(false), LineNumber{1});
            QCOMPARE(wCoord.latestMatchSet()->lineAtDisplayRow(0, false),
                     std::optional<LineNumber>(1));
        }

        // 2. appendTailScan error, no-op, coalescing, oversized tail, progress, and cancel paths.
        {
            std::string tailData = "INFO 0\nHIT 1\n";
            MemoryByteSource tSrc(tailData);
            LineIndexer tIdx;
            QVERIFY(isOk(tIdx.start(tSrc, EncodingId::Utf8, FramingClass::AsciiSuperset, 10, {},
                                    stopSrc.get_token())));
            const auto snap0 = tIdx.snapshot();

            SearchCoordinatorOptions tOpts;
            tOpts.workerThreads = 1U;
            tOpts.sliceTargetBytes = 1024U;
            SearchCoordinator tCoord(tSrc, tIdx, tOpts);

            // appendTailScan before any startSearch fails with InvalidInput.
            QCOMPARE(getError(tCoord.appendTailScan(*snap0, 0, stopSrc.get_token())).code,
                     ErrorCode::InvalidInput);

            int tailProgressCalls = 0;
            QVERIFY(isOk(tCoord.startSearch(
                *snap0, SearchQuery{"HIT", false, true, false, true}, LineEndingMode::Lf,
                [&](const std::shared_ptr<const MatchSet>&) { ++tailProgressCalls; },
                stopSrc.get_token())));

            // Empty tail (no new lines) returns Ok without changing snapshot.
            QVERIFY(isOk(tCoord.appendTailScan(*snap0, 2, stopSrc.get_token())));
            QCOMPARE(tCoord.latestMatchSet()->scannedLineCount, LineNumber{2});

            // Append 140 small lines (coalesced tail checkpoints) + 1 oversized >1024B line.
            for (int i = 0; i < 140; ++i) {
                tailData.append((i % 20 == 0) ? "HIT\n" : "ok\n");
            }
            tailData.append(1200U, 'z');
            tailData.append("HIT\n");
            tSrc.setBytes(tailData);
            QVERIFY(isOk(tIdx.start(tSrc, EncodingId::Utf8, FramingClass::AsciiSuperset, 10, {},
                                    stopSrc.get_token())));
            const auto snap1 = tIdx.snapshot();

            // Cancelled tail scan returns Cancelled.
            std::stop_source cancelTail;
            cancelTail.request_stop();
            QCOMPARE(getError(tCoord.appendTailScan(*snap1, 2, cancelTail.get_token())).code,
                     ErrorCode::Cancelled);

            // Real multi-slice tail scan invokes progress callback and matches all new hits.
            const int beforeCalls = tailProgressCalls;
            QVERIFY(isOk(tCoord.appendTailScan(*snap1, 2, stopSrc.get_token())));
            QVERIFY(tailProgressCalls > beforeCalls);
            QCOMPARE(tCoord.latestMatchSet()->scannedLineCount, snap1->totalLines);
            QCOMPARE(tCoord.latestMatchSet()->totalMatches(false), LineNumber{9});
        }

        // 3. exportMatches: empty path, no active search, missing parent, 0-match flush, >64 KiB
        //    buffered flush, >=64 KiB direct write, unterminated last line, cancel, and read fail.
        {
            QTemporaryDir tempDir;
            QVERIFY(tempDir.isValid());

            MemoryByteSource idleSrc("abc\n");
            LineIndexer idleIdx;
            SearchCoordinator idleCoord(idleSrc, idleIdx);

            QCOMPARE(getError(idleCoord.exportMatches({}, false, stopSrc.get_token())).code,
                     ErrorCode::InvalidInput);
            const std::filesystem::path outPath =
                QDir(tempDir.path()).filePath(QStringLiteral("out.log")).toStdString();
            QCOMPARE(getError(idleCoord.exportMatches(outPath, false, stopSrc.get_token())).code,
                     ErrorCode::InvalidInput);

            // Build dataset with: >64 KiB of small matching lines, one 70 KiB matching line,
            // and a final matching line WITHOUT trailing '\n'.
            std::string expData;
            for (int i = 0; i < 2000; ++i) {
                expData.append("EXP_SMALL_LINE_0123456789_0123456789\n");
            }
            expData.append("EXP_BIG_");
            expData.append(70000U, 'B');
            expData.push_back('\n');
            expData.append("EXP_NO_NEWLINE");

            FailingByteSource expSrc(expData);
            LineIndexer expIdx;
            QVERIFY(isOk(expIdx.start(expSrc, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                      stopSrc.get_token())));
            expIdx.markSourceComplete();
            const auto expSnap = expIdx.snapshot();

            SearchCoordinator expCoord(expSrc, expIdx);
            QVERIFY(isOk(expCoord.startSearch(*expSnap,
                                              SearchQuery{"NOMATCH_XYZ", false, true, false, false},
                                              LineEndingMode::Lf, {}, stopSrc.get_token())));
            // Missing parent directory -> NotFound.
            const std::filesystem::path badParent =
                std::filesystem::path(tempDir.path().toStdString()) / "no_such_dir" / "out.log";
            QCOMPARE(getError(expCoord.exportMatches(badParent, false, stopSrc.get_token())).code,
                     ErrorCode::NotFound);

            // 0-match export creates empty file (exercises flush() when buffer is empty).
            const std::filesystem::path emptyOut =
                QDir(tempDir.path()).filePath(QStringLiteral("empty.log")).toStdString();
            QVERIFY(isOk(expCoord.exportMatches(emptyOut, false, stopSrc.get_token())));
            QCOMPARE(std::filesystem::file_size(emptyOut), std::uintmax_t{0});

            // Now match all lines and exercise buffered flush + direct >=64 KiB write + '\n' add.
            QVERIFY(
                isOk(expCoord.startSearch(*expSnap, SearchQuery{"EXP_", false, true, false, false},
                                          LineEndingMode::Lf, {}, stopSrc.get_token())));
            const std::filesystem::path bigOut =
                QDir(tempDir.path()).filePath(QStringLiteral("big.log")).toStdString();
            QVERIFY(isOk(expCoord.exportMatches(bigOut, false, stopSrc.get_token())));
            QCOMPARE(std::filesystem::file_size(bigOut),
                     static_cast<std::uintmax_t>(expData.size() + 1U));

            // Pre-cancelled export returns Cancelled and cleans up temp file.
            std::stop_source cancelExp;
            cancelExp.request_stop();
            const std::filesystem::path cancelOut =
                QDir(tempDir.path()).filePath(QStringLiteral("cancelled.log")).toStdString();
            QCOMPARE(getError(expCoord.exportMatches(cancelOut, false, cancelExp.get_token())).code,
                     ErrorCode::Cancelled);
            QVERIFY(!std::filesystem::exists(cancelOut));

            // Read error during export returns IoError and cleans up temp file.
            expSrc.setFailOpenCursor(true);
            const std::filesystem::path failOut =
                QDir(tempDir.path()).filePath(QStringLiteral("failed.log")).toStdString();
            QCOMPARE(getError(expCoord.exportMatches(failOut, false, stopSrc.get_token())).code,
                     ErrorCode::IoError);
            QVERIFY(!std::filesystem::exists(failOut));
        }
    }

    void matchSetEdgeCasesMultiBucketOverviewAndBuilderGuards() {
        // 1. wrapRoaringBitmap(nullptr) and empty MatchSet queries.
        QVERIFY(wrapRoaringBitmap(nullptr) == nullptr);
        MatchSet emptyMs;
        QCOMPARE(emptyMs.totalMatches(false), LineNumber{0});
        QCOMPARE(emptyMs.totalMatches(true), LineNumber{0});
        QVERIFY(!emptyMs.isMatched(-1));
        QVERIFY(!emptyMs.isMatched(0));
        QVERIFY(!emptyMs.isExcluded(-1));
        QVERIFY(!emptyMs.isExcluded(0));
        QVERIFY(!emptyMs.lineAtDisplayRow(-1, false).has_value());
        QVERIFY(!emptyMs.lineAtDisplayRow(0, false).has_value());
        QVERIFY(!emptyMs.lineAtDisplayRow(0, true).has_value());
        QVERIFY(!emptyMs.displayRowForLine(-1, false).has_value());
        QVERIFY(!emptyMs.displayRowForLine(0, false).has_value());
        QVERIFY(!emptyMs.displayRowForLine(0, true).has_value());

        std::vector<float> bins(8, 1.0F);
        emptyMs.populateOverviewBins(0U, false, bins);
        QCOMPARE(bins[0], 0.0F);
        emptyMs.populateOverviewBins(8U, false, std::span<float>{});
        emptyMs.populateOverviewBins(8U, false, bins);
        QCOMPARE(bins[0], 0.0F);

        // 2. totalLines < bins branch in populateOverviewBins (both positive and inverted).
        {
            MatchSetBuilder smallBuilder(1, 1, 0); // maxBufferedSlices == 0 clamped to 1
            QCOMPARE(smallBuilder.maxBufferedSlices(), std::size_t{1});
            smallBuilder.setPlan(SearchEngineKind::VectorscanSimd, FallbackReason::None);

            // Invalid slice submissions rejected.
            MatchSetBuilder::SliceResult badNeg;
            badNeg.sliceIndex = 0;
            badNeg.startLine = -1;
            badNeg.endLine = 5;
            QVERIFY(!smallBuilder.submitSlice(std::move(badNeg)));

            MatchSetBuilder::SliceResult badRange;
            badRange.sliceIndex = 0;
            badRange.startLine = 5;
            badRange.endLine = 2;
            QVERIFY(!smallBuilder.submitSlice(std::move(badRange)));

            // Buffer capacity checks.
            QVERIFY(smallBuilder.canBufferSlice(0));
            QVERIFY(smallBuilder.canBufferSlice(1));
            MatchSetBuilder::SliceResult pending1;
            pending1.sliceIndex = 1;
            pending1.startLine = 3;
            pending1.endLine = 6;
            pending1.matchedLines = {4, 4, 100, -5}; // duplicates & out-of-range ignored
            pending1.indeterminateLines = {5, 100};
            pending1.oversizedLines = {5}; // already excluded -> not double-counted
            QVERIFY(smallBuilder.submitSlice(std::move(pending1)));
            // Buffer full (1 == maxBufferedSlices): next slice 0 allowed, future slice 2 blocked.
            QVERIFY(smallBuilder.canBufferSlice(0));
            QVERIFY(!smallBuilder.canBufferSlice(2));
            // Duplicate pending sliceIndex 1 rejected.
            MatchSetBuilder::SliceResult dup1;
            dup1.sliceIndex = 1;
            dup1.startLine = 3;
            dup1.endLine = 6;
            QVERIFY(!smallBuilder.submitSlice(std::move(dup1)));

            MatchSetBuilder::SliceResult s0;
            s0.sliceIndex = 0;
            s0.startLine = 0;
            s0.endLine = 3;
            s0.matchedLines = {1, 2};
            s0.indeterminateLines = {2}; // excluded overrides matched
            QVERIFY(smallBuilder.submitSlice(std::move(s0)));
            // Already-committed sliceIndex 0 rejected.
            MatchSetBuilder::SliceResult old0;
            old0.sliceIndex = 0;
            old0.startLine = 0;
            old0.endLine = 3;
            QVERIFY(!smallBuilder.submitSlice(std::move(old0)));

            // Two consecutive buildSnapshot() calls test dirty -> clean immutable bucket reuse.
            const auto msA = smallBuilder.buildSnapshot(12);
            const auto msB = smallBuilder.buildSnapshot(15);
            QCOMPARE(msA->activeEngine, SearchEngineKind::VectorscanSimd);
            QCOMPARE(msA->totalMatches(false), LineNumber{2}); // lines 1 and 4
            QCOMPARE(msA->totalMatches(true), LineNumber{2});  // lines 0 and 3
            QVERIFY(msA->isMatched(1));
            QVERIFY(!msA->isMatched(2));
            QVERIFY(msA->isExcluded(2));
            QVERIFY(!msA->isExcluded(1));
            QVERIFY(!msA->displayRowForLine(0, false).has_value());
            QVERIFY(!msA->displayRowForLine(1, true).has_value());
            QVERIFY(!msA->lineAtDisplayRow(99, false).has_value());
            QVERIFY(!msA->lineAtDisplayRow(99, true).has_value());
            QCOMPARE(msB->totalMatches(false), LineNumber{2});

            // totalLines (6) < bins (20) for positive and inverted.
            std::vector<float> posBins(20, 0.0F);
            std::vector<float> negBins(20, 0.0F);
            msA->populateOverviewBins(20U, false, posBins);
            msA->populateOverviewBins(20U, true, negBins);
            QVERIFY(std::any_of(posBins.begin(), posBins.end(), [](float v) { return v > 0.0F; }));
            QVERIFY(std::any_of(negBins.begin(), negBins.end(), [](float v) { return v > 0.0F; }));

            // Tail-scan copy-on-write builder modifying an existing bucket's match & excluded maps.
            MatchSetBuilder tailBuilder(*msA, 2, 2);
            MatchSetBuilder::SliceResult tailSlice;
            tailSlice.sliceIndex = 0;
            tailSlice.startLine = 6;
            tailSlice.endLine = 10;
            tailSlice.matchedLines = {6, 8};
            tailSlice.oversizedLines = {7};
            QVERIFY(tailBuilder.submitSlice(std::move(tailSlice)));
            const auto msTail = tailBuilder.buildSnapshot(20);
            QCOMPARE(msTail->scannedLineCount, LineNumber{10});
            QCOMPARE(msTail->totalMatches(false), LineNumber{4});
            QCOMPARE(msTail->oversizedSkippedCount, LineNumber{1});
        }

        // 3. 270,000-line multi-bucket MatchSet with empty middle bucket + 2-bin overview
        //    exercising cross-bucket prefix sums (firstBucket + 1 < clampedLast) and nullptr bmp.
        {
            constexpr LineNumber kBigLines = 270000;
            MatchSetBuilder bigBuilder(1, 1, 2);
            MatchSetBuilder::SliceResult bigSlice;
            bigSlice.sliceIndex = 0;
            bigSlice.startLine = 0;
            bigSlice.endLine = kBigLines;
            // Populate bucket 0, leave bucket 1 (65536..131071) completely empty, populate 2 & 4.
            bigSlice.matchedLines = {10, 1000, 131072, 131500, 265000};
            bigSlice.oversizedLines = {50, 131073, 265001};
            QVERIFY(bigBuilder.submitSlice(std::move(bigSlice)));
            const auto bigMs = bigBuilder.buildSnapshot();

            // Queries into empty bucket 1 (matchBmp == nullptr, exclBmp == nullptr).
            QVERIFY(!bigMs->isMatched(70000));
            QVERIFY(!bigMs->isExcluded(70000));
            QVERIFY(!bigMs->displayRowForLine(70000, false).has_value());
            QVERIFY(bigMs->displayRowForLine(70000, true).has_value());
            const auto invRow = *bigMs->displayRowForLine(70000, true);
            QCOMPARE(bigMs->lineAtDisplayRow(invRow, true), std::optional<LineNumber>(70000));

            // 2 bins over 270k lines -> bin 0 covers [0, 135000) spanning buckets 0, 1, 2!
            // Bin 1 covers [135000, 270000) spanning buckets 2, 3, 4!
            std::vector<float> twoPos(2, 0.0F);
            std::vector<float> twoNeg(2, 0.0F);
            bigMs->populateOverviewBins(2U, false, twoPos);
            bigMs->populateOverviewBins(2U, true, twoNeg);
            QVERIFY(twoPos[0] > 0.0F);
            QVERIFY(twoPos[1] > 0.0F);
            QVERIFY(twoNeg[0] > 0.0F);
            QVERIFY(twoNeg[1] > 0.0F);
        }
    }

    void threadLocalMatchDataGrowsForManyCaptures() {
        Pcre2SearchBackend backend;

        // First compile and run a 0-capture pattern on this thread.
        SearchQuery q0{"ERROR", false, true, false, false};
        QVERIFY(isOk(backend.compile(q0)));
        std::vector<HighlightSpan> spans;
        QVERIFY(isOk(backend.extractVisibleSpans("INFO ERROR tail", spans)));
        QCOMPARE(spans.size(), std::size_t{1U});

        // Now compile and run a 20-capture-group pattern on the same thread; matchData must grow.
        std::string pat20;
        for (int i = 0; i < 20; ++i) {
            if (i > 0) {
                pat20.push_back('-');
            }
            pat20.append("([a-z])");
        }
        SearchQuery q20{pat20, true, true, false, false};
        QVERIFY(isOk(backend.compile(q20)));
        const std::string line = "a-b-c-d-e-f-g-h-i-j-k-l-m-n-o-p-q-r-s-t";
        std::vector<LineNumber> hits;
        QVERIFY(isOk(backend.scanSingleLine(line, 42, true, [&](LineNumber ln, MatchOutcome out) {
            if (out == MatchOutcome::Matched) {
                hits.push_back(ln);
            }
        })));
        QCOMPARE(hits, std::vector<LineNumber>({42}));

        spans.clear();
        QVERIFY(isOk(backend.extractVisibleSpans(line, spans)));
        QCOMPARE(spans.size(), std::size_t{1U});
        QCOMPARE(spans[0].startByte, 0U);
        QCOMPARE(spans[0].lengthBytes, static_cast<std::uint32_t>(line.size()));
    }
};

QTEST_GUILESS_MAIN(SearchPcre2AndCroaringTest)
#include "tst_search_pcre2_and_croaring.moc"
