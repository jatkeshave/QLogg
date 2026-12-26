// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "TestFixtures.h"

#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/MatchSet.h"
#include "qlogg/core/Pcre2SearchBackend.h"
#include "qlogg/core/SearchCoordinator.h"
#include "qlogg/core/Types.h"
#include "qlogg/core/VectorscanSearchBackend.h"

#include <QtTest>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace qlogg::core;
using qlogg::test::InMemoryByteSource;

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

std::vector<std::uint32_t> buildStarts(std::string_view block) {
    std::vector<std::uint32_t> starts;
    if (block.empty()) {
        return starts;
    }
    starts.push_back(0U);
    for (std::size_t i = 0U; i < block.size(); ++i) {
        if (block[i] == '\n' && i + 1U < block.size()) {
            starts.push_back(static_cast<std::uint32_t>(i + 1U));
        }
    }
    return starts;
}

std::vector<LineNumber> collectMatches(const ISearchBackend& backend, std::string_view block,
                                       LineNumber firstLine,
                                       const std::vector<std::uint32_t>& starts) {
    std::vector<LineNumber> hits;
    const auto res =
        backend.scanBlock(block, firstLine, starts, [&](LineNumber line, MatchOutcome outcome) {
            if (outcome == MatchOutcome::Matched) {
                hits.push_back(line);
            }
        });
    Q_ASSERT(isOk(res));
    return hits;
}

std::vector<LineNumber> extractAllPositiveLines(const MatchSet& ms) {
    const LineNumber count = ms.totalMatches(false);
    std::vector<LineNumber> out;
    out.reserve(static_cast<std::size_t>(count));
    for (LineNumber row = 0; row < count; ++row) {
        const auto ln = ms.lineAtDisplayRow(row, false);
        if (ln.has_value()) {
            out.push_back(*ln);
        }
    }
    return out;
}

} // namespace

class VectorscanParityTest final : public QObject {
    Q_OBJECT

private slots:
    void versionAndPlatformProbe() {
        const std::string ver = VectorscanSearchBackend::vectorscanVersion();
        QVERIFY(!ver.empty());
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
        QVERIFY(VectorscanSearchBackend::isCompiledIn());
        QVERIFY(ver != "unavailable");
        QVERIFY(VectorscanSearchBackend::isPlatformSupported());
#else
        QVERIFY(!VectorscanSearchBackend::isCompiledIn());
        QVERIFY(!VectorscanSearchBackend::isPlatformSupported());
#endif
    }

    void rejectsNewlinePatternsAndInvalidSyntax() {
        const std::vector<std::pair<std::string, bool>> rejected = {
            {"", true},
            {"", false},
            {"foo\nbar", true},
            {"foo\rbar", true},
            {"foo\\nbar", true},
            {"foo\\rbar", true},
            {"foo\\x0abar", true},
            {"foo\\x0Abar", true},
            {"foo\\x0dbar", true},
            {"foo\\x{0a}bar", true},
            {"foo\\x{0d}bar", true},
            {"foo\\u000abar", true},
            {"foo\\u000dbar", true},
            {"foo[\\n]bar", true},
            {"foo[\\r]bar", true},
            {"foo\\Q\\n\\Ebar", true},
            {"raw\nlit", false},
            {"raw\rlit", false},
            {"[unclosed", true},
            {"(unclosed", true},
        };

        for (const auto& [pat, isRegex] : rejected) {
            VectorscanSearchBackend backend;
            SearchQuery q;
            q.pattern = pat;
            q.isRegex = isRegex;
            const auto res = backend.compile(q, LineEndingMode::Lf);
            QVERIFY2(!isOk(res), ("Expected InvalidRegex for: " + pat).c_str());
            QCOMPARE(getError(res).code, ErrorCode::InvalidRegex);
        }

        // Escaped literal backslash + 'n' must compile cleanly.
        VectorscanSearchBackend backend;
        SearchQuery allowed;
        allowed.pattern = R"(\\n)";
        allowed.isRegex = true;
        const auto okRes = backend.compile(allowed, LineEndingMode::Lf);
        QVERIFY(isOk(okRes));
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
        QCOMPARE(std::get<CompiledSearchPlan>(okRes).activeEngine,
                 SearchEngineKind::VectorscanSimd);
#endif
    }

    void fallbackRoutingForDisabledSyntaxNewlineClassesEmptyAndCrLf() {
        // 1. Disabled by user.
        {
            VectorscanSearchBackend backend;
            SearchQuery q{"ERROR|FATAL", true, true, false, false};
            const auto res = backend.compile(q, LineEndingMode::Lf);
            QVERIFY(isOk(res));
            const auto plan = std::get<CompiledSearchPlan>(res);
            QCOMPARE(plan.activeEngine, SearchEngineKind::Pcre2Jit);
            QCOMPARE(plan.fallback, FallbackReason::DisabledByUser);
            QVERIFY(!backend.usingVectorscan());
        }

        // 2. \n-matching classes, empty-matching patterns, and PCRE-only syntax.
        const std::vector<std::string> fallbackPatterns = {
            R"(foo\s+bar)", R"(foo\Wbar)",     R"(foo\Dbar)",   R"(foo[^a-z]bar)", R"((?s)foo.bar)",
            R"(\p{Space})", R"(\p{Zl})",       R"(\p{Zp})",     R"([[:space:]])",  R"([\x00-\x1f])",
            R"(a*)",        R"(^$)",           R"(foo|)",       R"(|bar)",         R"(a?)",
            R"(a{0,3})",    R"((?:foo|bar)*)", R"(foo(?=bar))", R"(foo(?!bar))",   R"((?<=foo)bar)",
            R"((foo)\1)",   R"((?>foo))",      R"(\Afoo)",      R"(foo\z)",        R"(foo\Z)",
            R"((?-m)^foo)",
        };

        for (const std::string& pat : fallbackPatterns) {
            VectorscanSearchBackend backend;
            SearchQuery q{pat, true, true, false, true};
            const auto res = backend.compile(q, LineEndingMode::Lf);
            QVERIFY2(isOk(res), ("Pattern failed to compile via fallback: " + pat).c_str());
            const auto plan = std::get<CompiledSearchPlan>(res);
            QCOMPARE(plan.activeEngine, SearchEngineKind::Pcre2Jit);
            QCOMPARE(plan.fallback, FallbackReason::UnsupportedVectorscanSyntax);
            QVERIFY(!backend.usingVectorscan());
        }

        // 3. CRLF / Mixed '$' routing vs LF '$' Vectorscan path.
        {
            SearchQuery dollarQ{"ERROR$", true, true, false, true};
            VectorscanSearchBackend lfBackend;
            const auto lfRes = lfBackend.compile(dollarQ, LineEndingMode::Lf);
            QVERIFY(isOk(lfRes));
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
            QCOMPARE(std::get<CompiledSearchPlan>(lfRes).activeEngine,
                     SearchEngineKind::VectorscanSimd);
            QCOMPARE(std::get<CompiledSearchPlan>(lfRes).fallback, FallbackReason::None);
#endif

            VectorscanSearchBackend crlfBackend;
            const auto crlfRes = crlfBackend.compile(dollarQ, LineEndingMode::CrLf);
            QVERIFY(isOk(crlfRes));
            QCOMPARE(std::get<CompiledSearchPlan>(crlfRes).activeEngine,
                     SearchEngineKind::Pcre2Jit);
            QCOMPARE(std::get<CompiledSearchPlan>(crlfRes).fallback,
                     FallbackReason::UnsupportedVectorscanSyntax);

            VectorscanSearchBackend mixedBackend;
            const auto mixedRes = mixedBackend.compile(dollarQ, LineEndingMode::Mixed);
            QVERIFY(isOk(mixedRes));
            QCOMPARE(std::get<CompiledSearchPlan>(mixedRes).activeEngine,
                     SearchEngineKind::Pcre2Jit);
            QCOMPARE(std::get<CompiledSearchPlan>(mixedRes).fallback,
                     FallbackReason::UnsupportedVectorscanSyntax);

            // Escaped literal \$ is NOT an anchor and stays on Vectorscan even on CrLf.
            SearchQuery escapedDollar{R"(price\$100)", true, true, false, true};
            VectorscanSearchBackend escBackend;
            const auto escRes = escBackend.compile(escapedDollar, LineEndingMode::CrLf);
            QVERIFY(isOk(escRes));
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
            QCOMPARE(std::get<CompiledSearchPlan>(escRes).activeEngine,
                     SearchEngineKind::VectorscanSimd);
#endif
        }

        // 4. JIT blocked during PCRE2 fallback surfaces Pcre2Interpreter + JitBlockedByPolicy.
        {
            ForceJitGuard guard(true);
            VectorscanSearchBackend backend;
            SearchQuery q{R"(foo\s+bar)", true, true, false, true};
            const auto res = backend.compile(q, LineEndingMode::Lf);
            QVERIFY(isOk(res));
            const auto plan = std::get<CompiledSearchPlan>(res);
            QCOMPARE(plan.activeEngine, SearchEngineKind::Pcre2Interpreter);
            QCOMPARE(plan.fallback, FallbackReason::JitBlockedByPolicy);
        }
    }

    void literalModeHsCompileLitFlagsAndMetacharacters() {
        const std::string block = "line0 prefix a[b]+(c)$.* suffix\n"
                                  "line1 prefix A[B]+(C)$.* suffix\n"
                                  "line2 abbc\n"
                                  "line3 日本語[テスト](ok)\n"
                                  "line4 CAFÉ latte\n";
        const auto starts = buildStarts(block);

        // Case-sensitive literal with regex metacharacters: hs_compile_lit(..., 0).
        {
            SearchQuery q{"a[b]+(c)$.*", false, true, false, true};
            VectorscanSearchBackend vs;
            Pcre2SearchBackend pcre;
            const auto vsPlan = vs.compile(q, LineEndingMode::Lf);
            QVERIFY(isOk(vsPlan));
            QVERIFY(isOk(pcre.compile(q)));
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
            QCOMPARE(std::get<CompiledSearchPlan>(vsPlan).activeEngine,
                     SearchEngineKind::VectorscanSimd);
#endif
            const auto vsHits = collectMatches(vs, block, 0, starts);
            const auto pcreHits = collectMatches(pcre, block, 0, starts);
            QCOMPARE(vsHits, pcreHits);
            QCOMPARE(vsHits, std::vector<LineNumber>({0}));
        }

        // Case-insensitive ASCII literal: hs_compile_lit(..., HS_FLAG_CASELESS).
        {
            SearchQuery q{"a[b]+(c)$.*", false, false, false, true};
            VectorscanSearchBackend vs;
            Pcre2SearchBackend pcre;
            const auto vsPlan = vs.compile(q, LineEndingMode::Lf);
            QVERIFY(isOk(vsPlan));
            QVERIFY(isOk(pcre.compile(q)));
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
            QCOMPARE(std::get<CompiledSearchPlan>(vsPlan).activeEngine,
                     SearchEngineKind::VectorscanSimd);
#endif
            const auto vsHits = collectMatches(vs, block, 0, starts);
            const auto pcreHits = collectMatches(pcre, block, 0, starts);
            QCOMPARE(vsHits, pcreHits);
            QCOMPARE(vsHits, std::vector<LineNumber>({0, 1}));
        }

        // Case-sensitive UTF-8 literal: Vectorscan exact byte match.
        {
            SearchQuery q{"日本語[テスト](ok)", false, true, false, true};
            VectorscanSearchBackend vs;
            Pcre2SearchBackend pcre;
            const auto vsPlan = vs.compile(q, LineEndingMode::Lf);
            QVERIFY(isOk(vsPlan));
            QVERIFY(isOk(pcre.compile(q)));
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
            QCOMPARE(std::get<CompiledSearchPlan>(vsPlan).activeEngine,
                     SearchEngineKind::VectorscanSimd);
#endif
            QCOMPARE(collectMatches(vs, block, 0, starts), collectMatches(pcre, block, 0, starts));
            QCOMPARE(collectMatches(vs, block, 0, starts), std::vector<LineNumber>({3}));
        }

        // Case-insensitive non-ASCII literal routes to PCRE2 for Unicode case-folding parity.
        {
            SearchQuery q{"café", false, false, false, true};
            VectorscanSearchBackend vs;
            Pcre2SearchBackend pcre;
            const auto vsPlan = vs.compile(q, LineEndingMode::Lf);
            QVERIFY(isOk(vsPlan));
            QVERIFY(isOk(pcre.compile(q)));
            QCOMPARE(std::get<CompiledSearchPlan>(vsPlan).activeEngine, SearchEngineKind::Pcre2Jit);
            QCOMPARE(std::get<CompiledSearchPlan>(vsPlan).fallback,
                     FallbackReason::UnsupportedVectorscanSyntax);
            QCOMPARE(collectMatches(vs, block, 0, starts), collectMatches(pcre, block, 0, starts));
            QCOMPARE(collectMatches(vs, block, 0, starts), std::vector<LineNumber>({4}));
        }
    }

    void multiHitPerLineTerminateResumeAndOffsetRebasing() {
        std::string block;
        std::vector<LineNumber> expectedLines;
        constexpr LineNumber kBaseLine = 5000000000LL; // 64-bit line addressing check.

        for (LineNumber i = 0; i < 200; ++i) {
            if (i % 7 == 0) {
                // 12 hits on the same line: HS_SCAN_TERMINATED must emit this line exactly once.
                block.append("ERR ");
                for (int k = 0; k < 11; ++k) {
                    block.append("ERR ");
                }
                block.append("END\n");
                expectedLines.push_back(kBaseLine + i);
            } else if (i % 13 == 0) {
                // Empty line between matches.
                block.push_back('\n');
            } else {
                block.append("INFO normal line number ");
                block.append(std::to_string(i));
                block.push_back('\n');
            }
        }
        // Final line without trailing LF containing multiple hits.
        block.append("tail ERR ERR END");
        expectedLines.push_back(kBaseLine + 200);

        const auto starts = buildStarts(block);
        QCOMPARE(starts.size(), static_cast<std::size_t>(201));

        for (const std::string& pat : std::vector<std::string>{"ERR", "^ERR|tail ERR", "END$"}) {
            SearchQuery q{pat, true, true, false, true};
            VectorscanSearchBackend vs;
            Pcre2SearchBackend pcre;
            const auto vsPlan = vs.compile(q, LineEndingMode::Lf);
            QVERIFY(isOk(vsPlan));
            QVERIFY(isOk(pcre.compile(q)));
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
            QCOMPARE(std::get<CompiledSearchPlan>(vsPlan).activeEngine,
                     SearchEngineKind::VectorscanSimd);
#endif
            const auto vsHits = collectMatches(vs, block, kBaseLine, starts);
            const auto pcreHits = collectMatches(pcre, block, kBaseLine, starts);
            QCOMPARE(vsHits, pcreHits);
            QCOMPARE(vsHits, expectedLines);
        }
    }

    void fourMiBBlockScanParityAsciiUtf8InvalidUtf8AndCrLf() {
        // Construct a >= 4.2 MiB log containing ASCII, multi-byte UTF-8, and invalid UTF-8 bytes.
        std::string bigLog;
        bigLog.reserve(4600000U);
        LineNumber lineIdx = 0;
        while (bigLog.size() < (4ULL * 1024ULL * 1024ULL) + (256ULL * 1024ULL)) {
            if (lineIdx % 37 == 0) {
                bigLog.append("2026-12-20 ERROR upstream HTTP/1.1 503 timeout ERROR END\n");
            } else if (lineIdx % 53 == 0) {
                bigLog.append("2026-12-20 FATAL 日本語エラー café 🚀 timeout END\n");
            } else if (lineIdx % 71 == 0) {
                // Invalid UTF-8 bytes interleaved before and after ERROR.
                bigLog.append("2026-12-20 raw\xFF\xFE");
                bigLog.append("ERROR\x80\xE2\x82payload\n");
            } else if (lineIdx % 97 == 0) {
                bigLog.append("2026-12-20 WARN foobar matched lookahead ERROR   spaced\n");
            } else {
                bigLog.append("2026-12-20 INFO steady heartbeat request_id=");
                bigLog.append(std::to_string(lineIdx));
                bigLog.append(" latency_ms=4 ok\n");
            }
            ++lineIdx;
        }

        InMemoryByteSource source(bigLog);
        LineIndexer indexer;
        std::stop_source stop;
        QVERIFY(isOk(indexer.start(source, EncodingId::Utf8, FramingClass::AsciiSuperset, 1, {},
                                   stop.get_token())));
        indexer.markSourceComplete();
        const auto snap = indexer.snapshot();
        QVERIFY(snap != nullptr);
        QCOMPARE(snap->totalLines, lineIdx);

        SearchCoordinatorOptions opts;
        opts.workerThreads = 2;
        SearchCoordinator vsCoord(source, indexer, opts);
        SearchCoordinator pcreCoord(source, indexer, opts);

        struct ParityCase {
            std::string pattern;
            bool isRegex = true;
            bool caseSensitive = true;
            bool expectVectorscan = true;
        };

        const std::vector<ParityCase> cases = {
            {"ERROR|FATAL|timeout", true, true, true},
            {"error|fatal|timeout", true, false, true},
            {"^2026-12-20 FATAL", true, true, true},
            {"END$", true, true, true},
            {R"(HTTP/[12](?:\.\d)? 5\d\d)", true, true, true},
            {"日本語エラー", true, true, true},
            {"ERROR", false, true, true},
            {"timeout", false, false, true},
            {"\xEF\xBF\xBD", false, true, true}, // Matches sanitized U+FFFD from invalid UTF-8.
            {R"(\bHTTP/[12](?:\.\d)?\b)", true, true, false}, // \b unsupported under HS_FLAG_UCP.
            {R"(ERROR\s+spaced)", true, true, false},
            {R"(foo(?=bar))", true, true, false},
            {"a*", true, true, false},
        };

        for (const ParityCase& tc : cases) {
            SearchQuery vsQ{tc.pattern, tc.isRegex, tc.caseSensitive, false, true};
            SearchQuery pcreQ{tc.pattern, tc.isRegex, tc.caseSensitive, false, false};

            const auto vsRes =
                vsCoord.startSearch(*snap, vsQ, LineEndingMode::Lf, {}, stop.get_token());
            const auto pcreRes =
                pcreCoord.startSearch(*snap, pcreQ, LineEndingMode::Lf, {}, stop.get_token());
            QVERIFY2(isOk(vsRes), tc.pattern.c_str());
            QVERIFY2(isOk(pcreRes), tc.pattern.c_str());

#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
            const auto vsPlan = std::get<CompiledSearchPlan>(vsRes);
            if (tc.expectVectorscan) {
                QCOMPARE(vsPlan.activeEngine, SearchEngineKind::VectorscanSimd);
                QCOMPARE(vsPlan.fallback, FallbackReason::None);
            } else {
                QCOMPARE(vsPlan.activeEngine, SearchEngineKind::Pcre2Jit);
                QCOMPARE(vsPlan.fallback, FallbackReason::UnsupportedVectorscanSyntax);
            }
#endif

            const auto vsMs = vsCoord.latestMatchSet();
            const auto pcreMs = pcreCoord.latestMatchSet();
            QVERIFY(vsMs != nullptr);
            QVERIFY(pcreMs != nullptr);
            QCOMPARE(vsMs->scannedLineCount, pcreMs->scannedLineCount);
            QCOMPARE(vsMs->totalMatches(false), pcreMs->totalMatches(false));
            QCOMPARE(vsMs->totalMatches(true), pcreMs->totalMatches(true));
            QCOMPARE(extractAllPositiveLines(*vsMs), extractAllPositiveLines(*pcreMs));
        }

        // Direct scanBlock with raw invalid UTF-8 must sanitize safely without UB.
        {
            const std::string rawInvalid = "ok\nbad\xFF\xFE"
                                           "ERROR\nend\n";
            const auto rawStarts = buildStarts(rawInvalid);
            VectorscanSearchBackend vs;
            SearchQuery q{"ERROR", true, true, false, true};
            QVERIFY(isOk(vs.compile(q, LineEndingMode::Lf)));
            const auto hits = collectMatches(vs, rawInvalid, 0, rawStarts);
            QCOMPARE(hits, std::vector<LineNumber>({1}));
        }

        // CRLF parity: "^foo$", "foo.", and "ERROR|FATAL" across CRLF, double-CR, and EOF-CR lines.
        {
            const std::string crlfBlock = "foo\r\nfoo\r\r\nfooX\r\nERROR bar\r\nfoo\r";
            const auto crlfStarts = buildStarts(crlfBlock);

            for (const std::string& pat :
                 std::vector<std::string>{"^foo$", "foo.", "ERROR|FATAL"}) {
                SearchQuery q{pat, true, true, false, true};
                VectorscanSearchBackend vs;
                Pcre2SearchBackend pcre;
                QVERIFY(isOk(vs.compile(q, LineEndingMode::CrLf)));
                QVERIFY(isOk(pcre.compile(q)));
                QCOMPARE(collectMatches(vs, crlfBlock, 0, crlfStarts),
                         collectMatches(pcre, crlfBlock, 0, crlfStarts));
            }
        }
    }

    void stage2ExtractVisibleSpansDelegatesToPcre2() {
        SearchQuery q{"ERROR|FATAL", true, true, false, true};
        VectorscanSearchBackend vs;
        Pcre2SearchBackend pcre;
        const auto vsPlan = vs.compile(q, LineEndingMode::Lf);
        QVERIFY(isOk(vsPlan));
        QVERIFY(isOk(pcre.compile(q)));
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
        QCOMPARE(std::get<CompiledSearchPlan>(vsPlan).activeEngine,
                 SearchEngineKind::VectorscanSimd);
#endif

        const std::string line = "prefix ERROR middle FATAL suffix\r\n";
        std::vector<HighlightSpan> vsSpans;
        std::vector<HighlightSpan> pcreSpans;
        QVERIFY(isOk(vs.extractVisibleSpans(line, vsSpans)));
        QVERIFY(isOk(pcre.extractVisibleSpans(line, pcreSpans)));
        QCOMPARE(vsSpans, pcreSpans);
        QCOMPARE(vsSpans.size(), static_cast<std::size_t>(2));
        QCOMPARE(vsSpans[0].startByte, std::uint32_t{7});
        QCOMPARE(vsSpans[0].lengthBytes, std::uint32_t{5});
        QCOMPARE(vsSpans[1].startByte, std::uint32_t{20});
        QCOMPARE(vsSpans[1].lengthBytes, std::uint32_t{5});
    }
};

QTEST_GUILESS_MAIN(VectorscanParityTest)
#include "tst_vectorscan_parity.moc"
