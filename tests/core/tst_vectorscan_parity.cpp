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

    void analyzerEscapesPropertiesPosixRangesAndSpecialGroups() {
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
        // Empty and literal direct checks on requiresPcre2Fallback().
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("", true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("", false, LineEndingMode::Lf));
        QVERIFY(
            !VectorscanSearchBackend::requiresPcre2Fallback("plain", false, LineEndingMode::Lf));
        QVERIFY(
            !VectorscanSearchBackend::requiresPcre2Fallback("plain", false, LineEndingMode::CrLf));

        // NUL byte and trailing backslash in regex require fallback.
        const std::string withNul = std::string("abc") + std::string(1U, '\0') + std::string("def");
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback(withNul, true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback(R"(\)", true, LineEndingMode::Lf));

        // \Q...\E quoting (closed and unclosed) and empty \Q\E (nullable).
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback(R"(\Qfoo$bar\E)", true,
                                                                LineEndingMode::CrLf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback(R"(\Qfoo$bar)", true,
                                                                LineEndingMode::CrLf));
        QVERIFY(
            VectorscanSearchBackend::requiresPcre2Fallback(R"(\Q\E)", true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback(R"(\Q)", true, LineEndingMode::Lf));

        // Top-level escapes that require fallback.
        const std::vector<std::string> topFallbackEscapes = {
            R"(\s)",  R"(\W)",     R"(\D)", R"(\H)", R"(\v)", R"(\R)",    R"(\C)",    R"(\A)",
            R"(\z)",  R"(\Z)",     R"(\G)", R"(\K)", R"(\X)", R"(\P{L})", R"(\g{1})", R"(\k<n>)",
            R"(\cJ)", R"(\o{12})", R"(\b)", R"(\B)", R"(\0)", R"(\1)",    R"(\9)",
        };
        for (const std::string& pat : topFallbackEscapes) {
            QVERIFY2(VectorscanSearchBackend::requiresPcre2Fallback(pat, true, LineEndingMode::Lf),
                     pat.c_str());
        }

        // Safe top-level escapes stay eligible for Vectorscan.
        const std::vector<std::string> topSafeEscapes = {
            R"(\d)", R"(\w)", R"(\S)", R"(\h)",   R"(\V)",
            R"(\t)", R"(\.)", R"(\\)", R"(\x41)", R"(\x{41})",
        };
        for (const std::string& pat : topSafeEscapes) {
            QVERIFY2(!VectorscanSearchBackend::requiresPcre2Fallback(pat, true, LineEndingMode::Lf),
                     pat.c_str());
        }

        // Unicode property normalization: every newline-matching property + malformed forms.
        const std::vector<std::string> fallbackProps = {
            R"(\p)",
            R"(\p{L)",
            R"(\p{})",
            R"(\p{^L})",
            R"(\p{space})",
            R"(\p{Xps})",
            R"(\p{xsp})",
            R"(\p{White_Space})",
            R"(\p{W-Space})",
            R"(\p{Cntrl})",
            R"(\p{Control})",
            R"(\p{Cc})",
            R"(\p{C})",
            R"(\p{Other})",
            R"(\p{Z})",
            R"(\p{Zl})",
            R"(\p{Zp})",
            R"(\p{Separator})",
            R"(\p{Line_Separator})",
            R"(\p{Paragraph-Separator})",
            R"(\p{Any})",
            R"(\p{Ascii})",
            R"(\p{White Space})",
            R"(\p{AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA})", // > 32 normalized chars
            R"(\pZ)",
            R"(\pC)",
        };
        for (const std::string& pat : fallbackProps) {
            QVERIFY2(VectorscanSearchBackend::requiresPcre2Fallback(pat, true, LineEndingMode::Lf),
                     pat.c_str());
        }

        // Safe Unicode properties (braced and single-letter).
        QVERIFY(
            !VectorscanSearchBackend::requiresPcre2Fallback(R"(\p{L})", true, LineEndingMode::Lf));
        QVERIFY(
            !VectorscanSearchBackend::requiresPcre2Fallback(R"(\p{Lu})", true, LineEndingMode::Lf));
        QVERIFY(
            !VectorscanSearchBackend::requiresPcre2Fallback(R"(\pL)", true, LineEndingMode::Lf));

        // Character class branches: unclosed, negated, leading ']', POSIX classes, escapes, ranges.
        const std::vector<std::string> fallbackCharClasses = {
            "[",
            "[abc",
            "[^a-z]",
            R"([\)",
            R"([\s])",
            R"([\W])",
            R"([\D])",
            R"([\H])",
            R"([\v])",
            R"([\R])",
            R"([\C])",
            R"([\P{L}])",
            R"([\cJ])",
            R"([\o{12}])",
            R"([\012])",
            R"([\7])",
            R"([\p{Space}])",
            R"([\pZ])",
            R"([\Qabc)",
            R"([\x{41)",
            R"([\x{}])",
            R"([\x{123456789}])",
            R"([\x{4G}])",
            R"([\x4Z])",
            R"([\x4)",
            R"([\x])",
            "[[:alpha",
            "[[:]]",
            "[[:^alpha:]]",
            "[[:space:]]",
            "[[:cntrl:]]",
            "[[:ascii:]]",
            R"([a-\d])",
            R"([\t-\f])", // 0x09..0x0C covers 0x0A
            R"([z-a])",   // inverted range low > high
            R"([a-)",     // unclosed after dash
            std::string("[\x09-\x0b]"),
        };
        for (const std::string& pat : fallbackCharClasses) {
            QVERIFY2(VectorscanSearchBackend::requiresPcre2Fallback(pat, true, LineEndingMode::Lf),
                     pat.c_str());
        }

        // CR range [\x0b-\x0f] is safe on Lf, fallback on CrLf and Mixed.
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback(R"([\x0b-\x0f])", true,
                                                                LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback(R"([\x0b-\x0f])", true,
                                                               LineEndingMode::CrLf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback(R"([\x0b-\x0f])", true,
                                                               LineEndingMode::Mixed));
        // Non-CR ranges on CrLf remain eligible.
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback(R"([\x01-\x09])", true,
                                                                LineEndingMode::CrLf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback(R"([\x0b-\x0c])", true,
                                                                LineEndingMode::CrLf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback(R"([\x0e-\x1f])", true,
                                                                LineEndingMode::CrLf));

        // Safe character classes exercising all non-fallback escapes and range states.
        const std::vector<std::string> safeCharClasses = {
            "[]a]",
            "[-a]",
            "[a-]",
            "[a-zA-Z0-9]",
            "[[:alpha:][:digit:]a-z]",
            R"([\d\w\S\h\V])",
            R"([\t\f\a\e\b\]\\\-])",
            R"([\a-\t])",
            R"([\b-\t])",
            R"([\x41-\x5a\x6a-\x7F])",
            R"([\x{41}-\x{5a}\x{6a}-\x{7F}])",
            R"([\p{L}\pL])",
            R"([\Qabc\E])",
        };
        for (const std::string& pat : safeCharClasses) {
            QVERIFY2(!VectorscanSearchBackend::requiresPcre2Fallback(pat, true, LineEndingMode::Lf),
                     pat.c_str());
        }

        // Special group headers: (*...), (?...), lookarounds, flags, named captures, comments.
        const std::vector<std::string> fallbackGroups = {
            "(*UTF)a",   "(?",        "(?#unclosed",  "(?=a)a",  "(?!a)a",      "(?>a)",
            "(?(1)a|b)", "(?R)",      "(?&foo)",      "(?|a|b)", "(?C1)a",      "(?+1)a",
            "(?1)a",     "(?<",       "(?<=a)b",      "(?<!a)b", "(?<unclosed", "(?P",
            "(?P=name)", "(?P>name)", "(?P<unclosed", "(?-1)",   "(?^a)",       "(?s)a",
            "(?x)a",     "(?-m)a",    "(?i-m:a)",     "(?q)a",   "(?i",
        };
        for (const std::string& pat : fallbackGroups) {
            QVERIFY2(VectorscanSearchBackend::requiresPcre2Fallback(pat, true, LineEndingMode::Lf),
                     pat.c_str());
        }

        // Safe group headers (non-empty body).
        const std::vector<std::string> safeGroups = {
            "a(", // trailing '(' exercises scanSpecialGroupForFallback end-of-pattern guard
            "(abc)",   "(?:abc)",        "(?#comment)abc", "(?<name>abc)", "(?P<name>abc)",
            "(?i)abc", "(?im-sxUJ:abc)", "(?n:abc)",
        };
        for (const std::string& pat : safeGroups) {
            QVERIFY2(!VectorscanSearchBackend::requiresPcre2Fallback(pat, true, LineEndingMode::Lf),
                     pat.c_str());
        }

        // Possessive quantifiers require fallback; greedy/lazy non-empty quantifiers stay eligible.
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("a*+", true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("a++", true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("a?+", true, LineEndingMode::Lf));
        QVERIFY(
            VectorscanSearchBackend::requiresPcre2Fallback("a{1,3}+", true, LineEndingMode::Lf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback("a+?", true, LineEndingMode::Lf));
        QVERIFY(
            !VectorscanSearchBackend::requiresPcre2Fallback("a{1,3}?", true, LineEndingMode::Lf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback("a{1,}", true, LineEndingMode::Lf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback("a{2}", true, LineEndingMode::Lf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback("a{10000000}", true,
                                                                LineEndingMode::Lf));
        QVERIFY(
            !VectorscanSearchBackend::requiresPcre2Fallback("a{abc}", true, LineEndingMode::Lf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback("a{1,2", true, LineEndingMode::Lf));

        // EmptyMatchChecker branches: nesting depth > 64, nullable groups, quantifiers, escapes.
        std::string deepPat(66U, '(');
        deepPat.push_back('a');
        deepPat.append(66U, ')');
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback(deepPat, true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("(?#only comment)", true,
                                                               LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("(?i)", true, LineEndingMode::Lf));
        QVERIFY(
            VectorscanSearchBackend::requiresPcre2Fallback("(?i:a*)", true, LineEndingMode::Lf));
        QVERIFY(
            VectorscanSearchBackend::requiresPcre2Fallback("(?<g>a?)", true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("(?P<g>a{0,2})", true,
                                                               LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("a*?", true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("a??", true, LineEndingMode::Lf));
        QVERIFY(
            VectorscanSearchBackend::requiresPcre2Fallback("a{0,3}?", true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("a{0}", true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("^$", true, LineEndingMode::Lf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback("^abc$", true, LineEndingMode::Lf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback("a|b|c", true, LineEndingMode::Lf));
        QVERIFY(VectorscanSearchBackend::requiresPcre2Fallback("a||c", true, LineEndingMode::Lf));
        QVERIFY(!VectorscanSearchBackend::requiresPcre2Fallback(R"([a\d[:alpha:]]+)", true,
                                                                LineEndingMode::Lf));
#endif
    }

    void hsCompileFallbackErrorPathsMoveAndSanitizerCoverage() {
        // 1. Uncompiled backend rejects scanBlock and scanValidatedUtf8Block.
        {
            VectorscanSearchBackend uncompiled;
            QVERIFY(!uncompiled.isCompiled());
            QVERIFY(!uncompiled.usingVectorscan());
            const std::vector<std::uint32_t> starts = {0U};
            const auto r1 = uncompiled.scanBlock("abc\n", 0, starts, {});
            QVERIFY(!isOk(r1));
            QCOMPARE(getError(r1).code, ErrorCode::InvalidRegex);

            const auto r2 = uncompiled.scanValidatedUtf8Block("abc\n", 0, starts, {});
            QVERIFY(!isOk(r2));
            QCOMPARE(getError(r2).code, ErrorCode::InvalidRegex);
        }

        // 2. Single-arg compile(), empty lineStarts, invalid lineStarts, empty sink, move ops,
        //    and switching thread-local scratch across multiple compiled databases.
        {
            VectorscanSearchBackend b1;
            const auto p1 = b1.compile(SearchQuery{"ERR", true, true, false, true});
            QVERIFY(isOk(p1));
            QVERIFY(b1.isCompiled());
            QCOMPARE(b1.activePlan().activeEngine, std::get<CompiledSearchPlan>(p1).activeEngine);

            // Empty lineStarts returns Ok immediately.
            QVERIFY(isOk(b1.scanBlock("", 0, {}, {})));
            QVERIFY(isOk(b1.scanValidatedUtf8Block("", 0, {}, {})));

            // Invalid lineStarts (out of range and non-monotonic) return InvalidInput.
            const auto badOob = b1.scanBlock("abc\n", 0, {10U}, {});
            QVERIFY(!isOk(badOob));
            QCOMPARE(getError(badOob).code, ErrorCode::InvalidInput);

            const auto badOrder = b1.scanBlock("abc\ndef\n", 0, {4U, 2U}, {});
            QVERIFY(!isOk(badOrder));
            QCOMPARE(getError(badOrder).code, ErrorCode::InvalidInput);

            const auto badValidated = b1.scanValidatedUtf8Block("abc\n", 0, {99U}, {});
            QVERIFY(!isOk(badValidated));
            QCOMPARE(getError(badValidated).code, ErrorCode::InvalidInput);

            // Scan twice on same DB (thread-local scratch cache hit), with null sink & multi-line
            // skip (hits idx+1 increment AND upper_bound jump in onVectorscanMatch).
            const std::string multiLine = "ok0\nERR1\nERR2\nok3\nok4\nok5\nERR6";
            const auto multiStarts = buildStarts(multiLine);
            QVERIFY(isOk(b1.scanValidatedUtf8Block(multiLine, 0, multiStarts, {})));
            const auto hits1 = collectMatches(b1, multiLine, 0, multiStarts);
            QCOMPARE(hits1, std::vector<LineNumber>({1, 2, 6}));

            // Move construct & move assign.
            VectorscanSearchBackend b2(std::move(b1));
            VectorscanSearchBackend b3;
            b3 = std::move(b2);
            QVERIFY(b3.isCompiled());
            QCOMPARE(collectMatches(b3, multiLine, 0, multiStarts), hits1);

            // Second distinct compiled DB triggers thread-local scratch re-clone + old free.
            VectorscanSearchBackend b4;
            QVERIFY(isOk(b4.compile(SearchQuery{"ok5", true, true, false, true})));
            QCOMPARE(collectMatches(b4, multiLine, 0, multiStarts), std::vector<LineNumber>({5}));
        }

        // 3. Fallback scanValidatedUtf8Block delegation when usingVectorscan_ is false.
        {
            VectorscanSearchBackend fb;
            QVERIFY(isOk(fb.compile(SearchQuery{"ERR", true, true, false, false})));
            QVERIFY(!fb.usingVectorscan());
            std::vector<LineNumber> hits;
            const std::string blk = "no\nERR yes\n";
            QVERIFY(isOk(fb.scanValidatedUtf8Block(blk, 0, buildStarts(blk),
                                                   [&](LineNumber ln, MatchOutcome o) {
                                                       if (o == MatchOutcome::Matched) {
                                                           hits.push_back(ln);
                                                       }
                                                   })));
            QCOMPARE(hits, std::vector<LineNumber>({1}));
        }

        // 4. Patterns accepted by PCRE2 and our pre-scan analyzer yet rejected by hs_compile()
        //    must gracefully fall back to PCRE2 with UnsupportedVectorscanSyntax.
        {
            bool sawHsCompileFallback = false;
            for (const std::string& pat :
                 std::vector<std::string>{R"(\N)", R"(\p{Greek})", "a{50000}"}) {
                VectorscanSearchBackend backend;
                SearchQuery q{pat, true, true, false, true};
                const auto res = backend.compile(q, LineEndingMode::Lf);
                QVERIFY2(isOk(res), pat.c_str());
                const auto plan = std::get<CompiledSearchPlan>(res);
                if (plan.activeEngine == SearchEngineKind::Pcre2Jit &&
                    plan.fallback == FallbackReason::UnsupportedVectorscanSyntax) {
                    sawHsCompileFallback = true;
                    QVERIFY(!backend.usingVectorscan());
                }
            }
            QVERIFY(sawHsCompileFallback);
        }

        // 5. Thorough UTF-8 sanitization coverage in VectorscanSearchBackend::scanBlock:
        //    valid & invalid 2-, 3- (E0/ED/other), and 4-byte (F0/F4/other) sequences + truncs.
        {
            std::string raw;
            // Line 0: valid 2-, 3-, and 4-byte UTF-8 + MATCH
            raw.append("A\xC2\xA9\xE0\xA0\x80\xED\x80\x80\xE2\x82\xAC\xF0\x90\x80\x80"
                       "\xF1\x80\x80\x80\xF4\x80\x80\x80MATCH\n");
            // Line 1: invalid 2-byte (bad b1), invalid 3-byte (E0 bad b1, ED surrogate, E2 bad b1,
            //         E2 bad b2), invalid 4-byte (F0 bad b1, F4 bad b1, F1 bad b1/b2/b3), lone 0x80
            raw.append("\xC2X\xE0\x80\x80\xED\xA0\x80\xE2X\x80\xE2\x82X"
                       "\xF0\x80\x80\x80\xF4\x90\x80\x80\xF1X\x80\x80\xF1\x80X\x80\xF1\x80\x80X"
                       "\x80\xFFMATCH\n");
            // Line 2: truncated 2-byte before LF
            raw.append("t2\xC2\n");
            // Line 3: truncated 3-byte before LF
            raw.append("t3\xE2\x82\n");
            // Line 4: truncated 4-byte at EOF (no trailing LF)
            raw.append("t4MATCH\xF0\x90\x80");

            const auto starts = buildStarts(raw);
            VectorscanSearchBackend vs;
            QVERIFY(isOk(
                vs.compile(SearchQuery{"MATCH", true, true, false, true}, LineEndingMode::Lf)));
            const auto hits = collectMatches(vs, raw, 0, starts);
            QCOMPARE(hits, std::vector<LineNumber>({0, 1, 4}));

            // Also exercise exact truncated 2-byte at EOF and 3-byte at EOF.
            const std::string eof2 = "MATCH\xC2";
            QCOMPARE(collectMatches(vs, eof2, 0, buildStarts(eof2)), std::vector<LineNumber>({0}));
            const std::string eof3 = "MATCH\xE2\x82";
            QCOMPARE(collectMatches(vs, eof3, 0, buildStarts(eof3)), std::vector<LineNumber>({0}));
        }

        // 6. stripSingleTrailingCrPerLine with Mixed line endings (empty line, LF, CRLF, EOF CR,
        //    EOF without CR/LF).
        {
            const std::string mixed = "\n\r\nfoo\r\nfoo\nfoo\r";
            const auto starts = buildStarts(mixed);
            VectorscanSearchBackend vs;
            Pcre2SearchBackend pcre;
            SearchQuery q{"foo.", true, true, false, true};
            QVERIFY(isOk(vs.compile(q, LineEndingMode::Mixed)));
            QVERIFY(isOk(pcre.compile(q)));
            QCOMPARE(collectMatches(vs, mixed, 0, starts), collectMatches(pcre, mixed, 0, starts));
            QVERIFY(collectMatches(vs, mixed, 0, starts).empty());
        }
    }

    void denseMultiMatchAndLongLineEscapeHatchParity() {
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
        std::string block;
        block.reserve(128U * 1024U);
        // 400 lines: 50% contain 32-char hex IDs and multiple digit runs.
        for (int i = 0; i < 400; ++i) {
            if (i % 2 == 0) {
                block.append("id=0123456789abcdef0123456789abcdef a=12 b=34 c=56 d=78\n");
            } else {
                block.append("INFO heartbeat ok\n");
            }
        }
        // Line 400: > 64 KiB single line matching 'a' at every byte (triggers adaptive escape
        // hatch).
        block.append(70U * 1024U, 'a');
        block.push_back('\n');
        // Line 401: trailing line after the long line must still be scanned cleanly!
        block.append("id=fedcba9876543210fedcba9876543210 tail=99 a\n");

        const auto starts = buildStarts(block);
        const std::vector<std::string> patterns = {
            "[0-9a-f]{32}",
            "[0-9]+",
            "a",
        };
        for (const std::string& pat : patterns) {
            VectorscanSearchBackend vs;
            Pcre2SearchBackend pcre;
            SearchQuery q{pat, true, true, false, true};
            const auto vsPlanRes = vs.compile(q, LineEndingMode::Lf);
            QVERIFY2(isOk(vsPlanRes), pat.c_str());
            QVERIFY2(vs.usingVectorscan(), pat.c_str());
            QVERIFY2(isOk(pcre.compile(q)), pat.c_str());

            const auto vsHits = collectMatches(vs, block, 100, starts);
            const auto pcreHits = collectMatches(pcre, block, 100, starts);
            QCOMPARE(vsHits, pcreHits);
        }
#else
        QSKIP("Vectorscan not compiled in");
#endif
    }
};

QTEST_GUILESS_MAIN(VectorscanParityTest)
#include "tst_vectorscan_parity.moc"
