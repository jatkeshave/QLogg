// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qlogg::core {

enum class HighlighterScope : std::uint8_t {
    WholeLine,
    MatchSpan,
};

struct HighlighterRule {
    std::string id;
    bool enabled = true;
    std::string pattern;
    bool isRegex = false;
    bool caseSensitive = true;
    HighlighterScope scope = HighlighterScope::MatchSpan;
    std::string fgColorHex;
    std::string bgColorHex;

    bool operator==(const HighlighterRule&) const = default;
};

struct HighlighterRuleSet {
    std::string id;
    std::string name;
    std::vector<HighlighterRule> rules;

    bool operator==(const HighlighterRuleSet&) const = default;
};

struct LineHighlightResult {
    std::optional<std::uint32_t> baseFgRgba;
    std::optional<std::uint32_t> baseBgRgba;
    std::vector<HighlightSpan> spans;
    bool limitExceeded = false;

    bool operator==(const LineHighlightResult&) const = default;
};

// Stage 2 visible-line highlighter evaluator compiled with libpcre2-8.
// Enforces interactive Stage 2 PCRE2 limits (match_limit=10000, depth_limit=500,
// heap_limit=4096 KiB) and falls back to the PCRE2 interpreter when JIT is blocked.
// Precedence:
//   1. First matching enabled WholeLine rule sets baseFgRgba / baseBgRgba.
//   2. Matching enabled MatchSpan rules append spans top-to-bottom (last wins on overlap).
//   3. LogViewportItem applies search match highlights topmost.
class HighlighterEngine {
public:
    static constexpr std::size_t kMaxRuleSets = 16U;
    static constexpr std::size_t kMaxRulesPerSet = 16U;
    static constexpr std::size_t kMaxPatternBytes = 512U;

    static constexpr std::uint32_t kStage2MatchLimit = 10000U;
    static constexpr std::uint32_t kStage2DepthLimit = 500U;
    static constexpr std::uint32_t kStage2HeapLimitKiB = 4096U;

    HighlighterEngine();
    ~HighlighterEngine();

    HighlighterEngine(const HighlighterEngine&) = delete;
    HighlighterEngine& operator=(const HighlighterEngine&) = delete;
    HighlighterEngine(HighlighterEngine&&) noexcept;
    HighlighterEngine& operator=(HighlighterEngine&&) noexcept;

    // Parses an empty string (returns 0x00000000 unset channel) or a strict #RRGGBB hex string
    // (returns QRgb-compatible 0xFFRRGGBB). Returns ErrorCode::InvalidInput otherwise.
    [[nodiscard]] static Result<std::uint32_t> parseHexColor(std::string_view hex);

    // Validates a single highlighter pattern: non-empty, <= kMaxPatternBytes (512 B),
    // single-line (no CR/LF), and valid libpcre2-8 syntax.
    [[nodiscard]] static Result<> validatePattern(std::string_view pattern, bool isRegex);

    // Validates a single rule's pattern and foreground/background hex colors.
    [[nodiscard]] static Result<> validateRule(const HighlighterRule& rule);

    // Validates a rule set's rule count cap (<= kMaxRulesPerSet), unique non-empty rule IDs, and
    // every rule (including disabled rules).
    [[nodiscard]] static Result<> validateRuleSet(const HighlighterRuleSet& ruleSet);

    // Validates the set count cap (<= kMaxRuleSets), unique non-empty set IDs, and every set.
    [[nodiscard]] static Result<> validateRuleSets(const std::vector<HighlighterRuleSet>& ruleSets);

    // Compiles the enabled rules of a rule set into an immutable thread-safe evaluator.
    // Disabled rules are skipped (not validated). Honors
    // detail::setForceJitFailureForTesting() to simulate a JIT-blocked policy.
    [[nodiscard]] static Result<HighlighterEngine> compile(const HighlighterRuleSet& ruleSet);

    // Convenience helper returning a shared immutable snapshot for viewport rendering.
    [[nodiscard]] static Result<std::shared_ptr<const HighlighterEngine>>
    compileShared(const HighlighterRuleSet& ruleSet);

    // Evaluates all compiled enabled rules against a single UTF-8 line (a single trailing LF and
    // CR are stripped). Thread-safe. Returned spans are non-overlapping, sorted by startByte, use
    // SpanSource::MatchSpanRule, and already resolve overlaps with last-matching-rule-wins.
    // limitExceeded is true when any rule hit a Stage 2 PCRE2 limit (treated as no match).
    [[nodiscard]] LineHighlightResult evaluateLine(std::string_view lineUtf8) const;

    [[nodiscard]] bool isJitFallbackActive() const noexcept;
    [[nodiscard]] const std::string& ruleSetId() const noexcept;
    [[nodiscard]] const std::string& ruleSetName() const noexcept;
    [[nodiscard]] std::size_t compiledRuleCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace qlogg::core
