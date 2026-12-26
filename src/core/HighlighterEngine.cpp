// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/HighlighterEngine.h"

#include "qlogg/core/Pcre2SearchBackend.h"

#include <pcre2.h>

#include <algorithm>
#include <set>
#include <unordered_set>
#include <utility>

namespace qlogg::core {
namespace {

constexpr PCRE2_SIZE kJitStackMinBytes = 32ULL * 1024ULL;
constexpr PCRE2_SIZE kJitStackMaxBytes = 512ULL * 1024ULL;
// Upper bound on raw MatchSpan hits collected per line (bounds sweep work on huge lines).
constexpr std::size_t kMaxRawSpansPerLine = 4096U;

struct HighlightThreadContext {
    pcre2_match_context_8* matchCtx = nullptr;
    pcre2_jit_stack_8* jitStack = nullptr;
    pcre2_match_data_8* matchData = nullptr;

    HighlightThreadContext() {
        matchCtx = pcre2_match_context_create_8(nullptr);
        jitStack = pcre2_jit_stack_create_8(kJitStackMinBytes, kJitStackMaxBytes, nullptr);
        matchData = pcre2_match_data_create_8(1U, nullptr);
        if (matchCtx != nullptr) {
            if (jitStack != nullptr) {
                pcre2_jit_stack_assign_8(matchCtx, nullptr, jitStack);
            }
            pcre2_set_match_limit_8(matchCtx, HighlighterEngine::kStage2MatchLimit);
            pcre2_set_depth_limit_8(matchCtx, HighlighterEngine::kStage2DepthLimit);
            pcre2_set_heap_limit_8(matchCtx, HighlighterEngine::kStage2HeapLimitKiB);
        }
    }

    ~HighlightThreadContext() {
        if (matchData != nullptr) {
            pcre2_match_data_free_8(matchData);
        }
        if (matchCtx != nullptr) {
            pcre2_match_context_free_8(matchCtx);
        }
        if (jitStack != nullptr) {
            pcre2_jit_stack_free_8(jitStack);
        }
    }

    HighlightThreadContext(const HighlightThreadContext&) = delete;
    HighlightThreadContext& operator=(const HighlightThreadContext&) = delete;
    HighlightThreadContext(HighlightThreadContext&&) = delete;
    HighlightThreadContext& operator=(HighlightThreadContext&&) = delete;

    [[nodiscard]] bool isValid() const noexcept {
        return matchCtx != nullptr && matchData != nullptr;
    }
};

HighlightThreadContext& highlightThreadContext() {
    thread_local HighlightThreadContext ctx;
    return ctx;
}

[[nodiscard]] std::string formatPcre2Error(int errorCode) {
    std::string buf(256, '\0');
    const int written = pcre2_get_error_message_8(
        errorCode, reinterpret_cast<PCRE2_UCHAR8*>(buf.data()), buf.size());
    if (written > 0) {
        buf.resize(static_cast<std::size_t>(written));
        return buf;
    }
    return "PCRE2 error " + std::to_string(errorCode);
}

[[nodiscard]] bool isLimitError(int rc) noexcept {
    return rc == PCRE2_ERROR_MATCHLIMIT || rc == PCRE2_ERROR_DEPTHLIMIT ||
           rc == PCRE2_ERROR_HEAPLIMIT || rc == PCRE2_ERROR_JIT_STACKLIMIT;
}

[[nodiscard]] std::string_view stripLineTerminator(std::string_view line) noexcept {
    if (!line.empty() && line.back() == '\n') {
        line.remove_suffix(1U);
    }
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1U);
    }
    return line;
}

[[nodiscard]] std::size_t advanceOneCodePoint(std::string_view text, std::size_t pos) noexcept {
    if (pos >= text.size()) {
        return text.size() + 1U;
    }
    ++pos;
    while (pos < text.size() && (static_cast<std::uint8_t>(text[pos]) & 0xC0U) == 0x80U) {
        ++pos;
    }
    return pos;
}

[[nodiscard]] int hexNybble(char ch) noexcept {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return 10 + (ch - 'a');
    }
    if (ch >= 'A' && ch <= 'F') {
        return 10 + (ch - 'A');
    }
    return -1;
}

struct CompiledPattern {
    pcre2_code_8* code = nullptr;
    bool jitCompiled = false;
};

[[nodiscard]] Result<CompiledPattern> compilePattern(std::string_view pattern, bool isRegex,
                                                     bool caseSensitive, bool allowJit) {
    pcre2_compile_context_8* compileCtx = pcre2_compile_context_create_8(nullptr);
    if (compileCtx == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to allocate PCRE2 compile context.");
    }
    pcre2_set_newline_8(compileCtx, PCRE2_NEWLINE_LF);

    std::uint32_t options = PCRE2_UTF | PCRE2_MATCH_INVALID_UTF;
    if (isRegex) {
        options |= PCRE2_UCP;
    } else {
        // PCRE2_UCP is intentionally omitted with PCRE2_LITERAL (avoids PCRE2_ERROR_BADOPTION).
        options |= PCRE2_LITERAL;
    }
    if (!caseSensitive) {
        options |= PCRE2_CASELESS;
    }

    int errorNumber = 0;
    PCRE2_SIZE errorOffset = 0;
    pcre2_code_8* code =
        pcre2_compile_8(reinterpret_cast<PCRE2_SPTR8>(pattern.data()), pattern.size(), options,
                        &errorNumber, &errorOffset, compileCtx);
    pcre2_compile_context_free_8(compileCtx);
    if (code == nullptr) {
        return makeError(ErrorCode::InvalidRegex, formatPcre2Error(errorNumber) + " at offset " +
                                                      std::to_string(errorOffset));
    }

    CompiledPattern compiled;
    compiled.code = code;
    if (allowJit) {
        compiled.jitCompiled = (pcre2_jit_compile_8(code, PCRE2_JIT_COMPLETE) == 0);
    }
    return compiled;
}

struct RawSpan {
    std::size_t start = 0;
    std::size_t end = 0;
    std::uint32_t fg = 0;
    std::uint32_t bg = 0;
};

// Flattens ordered (possibly overlapping) raw spans into non-overlapping spans where the
// span with the highest order index (last matching rule / last hit) wins.
std::vector<HighlightSpan> flattenLastWins(const std::vector<RawSpan>& raw) {
    std::vector<HighlightSpan> out;
    if (raw.empty()) {
        return out;
    }

    struct Event {
        std::size_t pos = 0;
        bool isStart = false;
        std::size_t index = 0;
    };
    std::vector<Event> events;
    events.reserve(raw.size() * 2U);
    for (std::size_t i = 0; i < raw.size(); ++i) {
        events.push_back(Event{raw[i].start, true, i});
        events.push_back(Event{raw[i].end, false, i});
    }
    std::sort(events.begin(), events.end(),
              [](const Event& a, const Event& b) { return a.pos < b.pos; });

    std::set<std::size_t> active;
    std::size_t idx = 0;
    while (idx < events.size()) {
        const std::size_t pos = events[idx].pos;
        while (idx < events.size() && events[idx].pos == pos) {
            if (events[idx].isStart) {
                active.insert(events[idx].index);
            } else {
                active.erase(events[idx].index);
            }
            ++idx;
        }
        if (active.empty() || idx >= events.size()) {
            continue;
        }
        const std::size_t nextPos = events[idx].pos;
        if (nextPos <= pos) {
            continue;
        }
        std::uint32_t fg = 0U;
        std::uint32_t bg = 0U;
        for (auto it = active.rbegin(); it != active.rend() && (fg == 0U || bg == 0U); ++it) {
            if (fg == 0U && raw[*it].fg != 0U) {
                fg = raw[*it].fg;
            }
            if (bg == 0U && raw[*it].bg != 0U) {
                bg = raw[*it].bg;
            }
        }
        if (pos > UINT32_MAX || nextPos > UINT32_MAX) {
            break;
        }
        const auto start = static_cast<std::uint32_t>(pos);
        const auto length = static_cast<std::uint32_t>(nextPos - pos);
        if (!out.empty()) {
            HighlightSpan& prev = out.back();
            if (prev.startByte + prev.lengthBytes == start && prev.fgRgba == fg &&
                prev.bgRgba == bg) {
                prev.lengthBytes += length;
                continue;
            }
        }
        HighlightSpan span;
        span.startByte = start;
        span.lengthBytes = length;
        span.source = SpanSource::MatchSpanRule;
        span.fgRgba = fg;
        span.bgRgba = bg;
        out.push_back(span);
    }
    return out;
}

} // namespace

struct HighlighterEngine::Impl {
    struct Rule {
        HighlighterScope scope = HighlighterScope::MatchSpan;
        std::uint32_t fg = 0;
        std::uint32_t bg = 0;
        pcre2_code_8* code = nullptr;
        bool jitCompiled = false;
    };

    std::string id;
    std::string name;
    std::vector<Rule> rules;
    bool jitFallback = false;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    ~Impl() {
        for (Rule& rule : rules) {
            if (rule.code != nullptr) {
                pcre2_code_free_8(rule.code);
                rule.code = nullptr;
            }
        }
    }
};

HighlighterEngine::HighlighterEngine() : impl_(std::make_unique<Impl>()) {}
HighlighterEngine::~HighlighterEngine() = default;
HighlighterEngine::HighlighterEngine(HighlighterEngine&&) noexcept = default;
HighlighterEngine& HighlighterEngine::operator=(HighlighterEngine&&) noexcept = default;

Result<std::uint32_t> HighlighterEngine::parseHexColor(std::string_view hex) {
    if (hex.empty()) {
        return std::uint32_t{0};
    }
    if (hex.size() != 7U || hex.front() != '#') {
        return makeError(ErrorCode::InvalidInput,
                         "Color must be empty or use #RRGGBB hex format: '" + std::string(hex) +
                             "'.");
    }
    std::uint32_t rgb = 0;
    for (std::size_t i = 1; i < hex.size(); ++i) {
        const int nybble = hexNybble(hex[i]);
        if (nybble < 0) {
            return makeError(ErrorCode::InvalidInput,
                             "Color contains a non-hex digit: '" + std::string(hex) + "'.");
        }
        rgb = (rgb << 4U) | static_cast<std::uint32_t>(nybble);
    }
    return 0xFF000000U | rgb;
}

Result<> HighlighterEngine::validatePattern(std::string_view pattern, bool isRegex) {
    if (pattern.empty()) {
        return makeError(ErrorCode::InvalidRegex, "Highlighter pattern must not be empty.");
    }
    if (pattern.size() > kMaxPatternBytes) {
        return makeError(ErrorCode::InvalidInput,
                         "Highlighter pattern exceeds the 512-byte limit.");
    }
    const Result<> singleLine = Pcre2SearchBackend::validateSingleLinePattern(pattern, isRegex);
    if (!isOk(singleLine)) {
        return getError(singleLine);
    }
    Result<CompiledPattern> compiled = compilePattern(pattern, isRegex, true, false);
    if (!isOk(compiled)) {
        return getError(compiled);
    }
    pcre2_code_free_8(std::get<CompiledPattern>(compiled).code);
    return std::monostate{};
}

Result<> HighlighterEngine::validateRule(const HighlighterRule& rule) {
    const Result<> patternRes = validatePattern(rule.pattern, rule.isRegex);
    if (!isOk(patternRes)) {
        return getError(patternRes);
    }
    const Result<std::uint32_t> fgRes = parseHexColor(rule.fgColorHex);
    if (!isOk(fgRes)) {
        return getError(fgRes);
    }
    const Result<std::uint32_t> bgRes = parseHexColor(rule.bgColorHex);
    if (!isOk(bgRes)) {
        return getError(bgRes);
    }
    return std::monostate{};
}

Result<> HighlighterEngine::validateRuleSet(const HighlighterRuleSet& ruleSet) {
    if (ruleSet.rules.size() > kMaxRulesPerSet) {
        return makeError(ErrorCode::InvalidInput,
                         "Highlighter rule set exceeds the 16-rule limit.");
    }
    std::unordered_set<std::string> seenIds;
    for (const HighlighterRule& rule : ruleSet.rules) {
        if (!rule.id.empty() && !seenIds.insert(rule.id).second) {
            return makeError(ErrorCode::InvalidInput,
                             "Duplicate highlighter rule ID: '" + rule.id + "'.");
        }
        const Result<> ruleRes = validateRule(rule);
        if (!isOk(ruleRes)) {
            return getError(ruleRes);
        }
    }
    return std::monostate{};
}

Result<> HighlighterEngine::validateRuleSets(const std::vector<HighlighterRuleSet>& ruleSets) {
    if (ruleSets.size() > kMaxRuleSets) {
        return makeError(ErrorCode::InvalidInput,
                         "Highlighter configuration exceeds the 16-rule-set limit.");
    }
    std::unordered_set<std::string> seenIds;
    for (const HighlighterRuleSet& set : ruleSets) {
        if (!set.id.empty() && !seenIds.insert(set.id).second) {
            return makeError(ErrorCode::InvalidInput,
                             "Duplicate highlighter rule set ID: '" + set.id + "'.");
        }
        const Result<> setRes = validateRuleSet(set);
        if (!isOk(setRes)) {
            return getError(setRes);
        }
    }
    return std::monostate{};
}

Result<HighlighterEngine> HighlighterEngine::compile(const HighlighterRuleSet& ruleSet) {
    if (ruleSet.rules.size() > kMaxRulesPerSet) {
        return makeError(ErrorCode::InvalidInput,
                         "Highlighter rule set exceeds the 16-rule limit.");
    }

    HighlighterEngine engine;
    engine.impl_->id = ruleSet.id;
    engine.impl_->name = ruleSet.name;
    engine.impl_->rules.reserve(ruleSet.rules.size());
    const bool allowJit = !detail::isForceJitFailureForTesting();

    for (const HighlighterRule& rule : ruleSet.rules) {
        if (!rule.enabled) {
            continue;
        }
        const Result<> ruleRes = validateRule(rule);
        if (!isOk(ruleRes)) {
            return getError(ruleRes);
        }
        Result<CompiledPattern> compiled =
            compilePattern(rule.pattern, rule.isRegex, rule.caseSensitive, allowJit);
        if (!isOk(compiled)) {
            return getError(compiled);
        }
        const CompiledPattern cp = std::get<CompiledPattern>(compiled);

        Impl::Rule compiledRule;
        compiledRule.scope = rule.scope;
        compiledRule.fg = std::get<std::uint32_t>(parseHexColor(rule.fgColorHex));
        compiledRule.bg = std::get<std::uint32_t>(parseHexColor(rule.bgColorHex));
        compiledRule.code = cp.code;
        compiledRule.jitCompiled = cp.jitCompiled;
        if (!cp.jitCompiled) {
            engine.impl_->jitFallback = true;
        }
        engine.impl_->rules.push_back(compiledRule);
    }
    return engine;
}

Result<std::shared_ptr<const HighlighterEngine>>
HighlighterEngine::compileShared(const HighlighterRuleSet& ruleSet) {
    Result<HighlighterEngine> res = compile(ruleSet);
    if (!isOk(res)) {
        return getError(res);
    }
    return std::shared_ptr<const HighlighterEngine>(
        std::make_shared<HighlighterEngine>(std::get<HighlighterEngine>(std::move(res))));
}

LineHighlightResult HighlighterEngine::evaluateLine(std::string_view lineUtf8) const {
    LineHighlightResult result;
    if (impl_ == nullptr || impl_->rules.empty()) {
        return result;
    }
    HighlightThreadContext& tctx = highlightThreadContext();
    if (!tctx.isValid()) {
        return result;
    }

    const std::string_view line = stripLineTerminator(lineUtf8);
    const auto* subject = reinterpret_cast<PCRE2_SPTR8>(line.data());
    bool wholeLineResolved = false;
    std::vector<RawSpan> raw;

    for (const Impl::Rule& rule : impl_->rules) {
        if (rule.scope == HighlighterScope::WholeLine) {
            if (wholeLineResolved) {
                continue;
            }
            const int rc = pcre2_match_8(rule.code, subject, line.size(), 0U, 0U, tctx.matchData,
                                         tctx.matchCtx);
            if (rc >= 0) {
                wholeLineResolved = true;
                if (rule.fg != 0U) {
                    result.baseFgRgba = rule.fg;
                }
                if (rule.bg != 0U) {
                    result.baseBgRgba = rule.bg;
                }
            } else if (isLimitError(rc)) {
                result.limitExceeded = true;
            }
            continue;
        }

        std::size_t offset = 0U;
        while (offset <= line.size() && raw.size() < kMaxRawSpansPerLine) {
            const int rc = pcre2_match_8(rule.code, subject, line.size(), offset, 0U,
                                         tctx.matchData, tctx.matchCtx);
            if (rc < 0) {
                if (isLimitError(rc)) {
                    result.limitExceeded = true;
                }
                break;
            }
            const PCRE2_SIZE* ovector = pcre2_get_ovector_pointer_8(tctx.matchData);
            const std::size_t matchStart = ovector[0];
            const std::size_t matchEnd = ovector[1];
            if (matchEnd > matchStart) {
                raw.push_back(RawSpan{matchStart, matchEnd, rule.fg, rule.bg});
                offset = matchEnd;
            } else {
                offset = advanceOneCodePoint(line, std::max(offset, matchEnd));
            }
        }
    }

    result.spans = flattenLastWins(raw);
    return result;
}

bool HighlighterEngine::isJitFallbackActive() const noexcept {
    return impl_ != nullptr && impl_->jitFallback;
}

const std::string& HighlighterEngine::ruleSetId() const noexcept {
    static const std::string kEmpty;
    return impl_ != nullptr ? impl_->id : kEmpty;
}

const std::string& HighlighterEngine::ruleSetName() const noexcept {
    static const std::string kEmpty;
    return impl_ != nullptr ? impl_->name : kEmpty;
}

std::size_t HighlighterEngine::compiledRuleCount() const noexcept {
    return impl_ != nullptr ? impl_->rules.size() : 0U;
}

} // namespace qlogg::core
