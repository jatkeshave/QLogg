// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/Pcre2SearchBackend.h"

#include <pcre2.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace qlogg::core {

namespace {

std::atomic<bool> gForceJitFailure{false};

constexpr PCRE2_SIZE kJitStackMinBytes = 32ULL * 1024ULL;
constexpr PCRE2_SIZE kJitStackMaxBytes = 1024ULL * 1024ULL;

struct ThreadMatchContext {
    pcre2_match_context_8* matchCtx = nullptr;
    pcre2_jit_stack_8* jitStack = nullptr;
    pcre2_match_data_8* matchData = nullptr;
    std::uint32_t matchDataOvectorPairs = 0U;

    ThreadMatchContext() {
        matchCtx = pcre2_match_context_create_8(nullptr);
        jitStack = pcre2_jit_stack_create_8(kJitStackMinBytes, kJitStackMaxBytes, nullptr);
        if (matchCtx != nullptr && jitStack != nullptr) {
            pcre2_jit_stack_assign_8(matchCtx, nullptr, jitStack);
        }
    }

    ~ThreadMatchContext() {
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

    [[nodiscard]] pcre2_match_data_8* ensureMatchData(std::uint32_t requiredPairs) noexcept {
        const std::uint32_t pairs = std::max(1U, requiredPairs);
        if (matchData != nullptr && matchDataOvectorPairs >= pairs) {
            return matchData;
        }
        pcre2_match_data_8* next = pcre2_match_data_create_8(pairs, nullptr);
        if (next == nullptr) {
            return nullptr;
        }
        if (matchData != nullptr) {
            pcre2_match_data_free_8(matchData);
        }
        matchData = next;
        matchDataOvectorPairs = pairs;
        return matchData;
    }

    ThreadMatchContext(const ThreadMatchContext&) = delete;
    ThreadMatchContext& operator=(const ThreadMatchContext&) = delete;
};

ThreadMatchContext& threadMatchContext() {
    thread_local ThreadMatchContext ctx;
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

[[nodiscard]] std::string_view stripSingleTrailingCr(std::string_view line) noexcept {
    if (!line.empty() && line.back() == '\n') {
        line.remove_suffix(1U);
    }
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1U);
    }
    return line;
}

[[nodiscard]] std::optional<std::uint32_t> parseHexDigits(std::string_view hex) noexcept {
    if (hex.empty() || hex.size() > 8U) {
        return std::nullopt;
    }
    std::uint32_t value = 0U;
    for (char ch : hex) {
        std::uint32_t digit = 0U;
        if (ch >= '0' && ch <= '9') {
            digit = static_cast<std::uint32_t>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            digit = static_cast<std::uint32_t>(10 + (ch - 'a'));
        } else if (ch >= 'A' && ch <= 'F') {
            digit = static_cast<std::uint32_t>(10 + (ch - 'A'));
        } else {
            return std::nullopt;
        }
        value = (value << 4U) | digit;
    }
    return value;
}

[[nodiscard]] bool isNewlineCodePoint(std::uint32_t cp) noexcept {
    return cp == 0x0AU || cp == 0x0DU;
}

[[nodiscard]] bool containsNewlineEscapeAt(std::string_view pattern, std::size_t slashPos,
                                           std::size_t& consumed) noexcept {
    if (slashPos + 1U >= pattern.size()) {
        consumed = 1U;
        return false;
    }
    const char next = pattern[slashPos + 1U];
    if (next == 'n' || next == 'r') {
        consumed = 2U;
        return true;
    }
    if (next == 'x') {
        if (slashPos + 2U < pattern.size() && pattern[slashPos + 2U] == '{') {
            const std::size_t close = pattern.find('}', slashPos + 3U);
            if (close != std::string_view::npos) {
                const auto cp =
                    parseHexDigits(pattern.substr(slashPos + 3U, close - slashPos - 3U));
                if (cp.has_value() && isNewlineCodePoint(*cp)) {
                    consumed = (close - slashPos) + 1U;
                    return true;
                }
            }
        } else if (slashPos + 3U < pattern.size()) {
            const auto cp = parseHexDigits(pattern.substr(slashPos + 2U, 2U));
            if (cp.has_value() && isNewlineCodePoint(*cp)) {
                consumed = 4U;
                return true;
            }
        }
        consumed = 2U;
        return false;
    }
    if (next == 'u') {
        if (slashPos + 2U < pattern.size() && pattern[slashPos + 2U] == '{') {
            const std::size_t close = pattern.find('}', slashPos + 3U);
            if (close != std::string_view::npos) {
                const auto cp =
                    parseHexDigits(pattern.substr(slashPos + 3U, close - slashPos - 3U));
                if (cp.has_value() && isNewlineCodePoint(*cp)) {
                    consumed = (close - slashPos) + 1U;
                    return true;
                }
            }
        } else if (slashPos + 5U < pattern.size()) {
            const auto cp = parseHexDigits(pattern.substr(slashPos + 2U, 4U));
            if (cp.has_value() && isNewlineCodePoint(*cp)) {
                consumed = 6U;
                return true;
            }
        }
        consumed = 2U;
        return false;
    }
    consumed = 2U;
    return false;
}

[[nodiscard]] std::size_t advanceUtf8CodePoint(std::string_view text, std::size_t pos) noexcept {
    if (pos >= text.size()) {
        return text.size();
    }
    ++pos;
    while (pos < text.size() && (static_cast<std::uint8_t>(text[pos]) & 0xC0U) == 0x80U) {
        ++pos;
    }
    return pos;
}

[[nodiscard]] bool isLimitError(int rc) noexcept {
    return rc == PCRE2_ERROR_MATCHLIMIT || rc == PCRE2_ERROR_DEPTHLIMIT ||
           rc == PCRE2_ERROR_HEAPLIMIT || rc == PCRE2_ERROR_JIT_STACKLIMIT;
}

} // namespace

namespace detail {

void setForceJitFailureForTesting(bool force) noexcept {
    gForceJitFailure.store(force, std::memory_order_release);
}

bool isForceJitFailureForTesting() noexcept {
    return gForceJitFailure.load(std::memory_order_acquire);
}

} // namespace detail

struct Pcre2SearchBackend::Impl {
    pcre2_code_8* code = nullptr;
    bool jitCompiled = false;
    bool isLiteral = false;
    std::uint32_t ovectorPairs = 1U;

    ~Impl() {
        if (code != nullptr) {
            pcre2_code_free_8(code);
        }
    }
};

Pcre2SearchBackend::Pcre2SearchBackend() = default;
Pcre2SearchBackend::~Pcre2SearchBackend() = default;
Pcre2SearchBackend::Pcre2SearchBackend(Pcre2SearchBackend&&) noexcept = default;
Pcre2SearchBackend& Pcre2SearchBackend::operator=(Pcre2SearchBackend&&) noexcept = default;

Result<> Pcre2SearchBackend::validateSingleLinePattern(std::string_view pattern, bool isRegex) {
    if (pattern.empty()) {
        return makeError(ErrorCode::InvalidRegex, "Search pattern must not be empty.");
    }

    if (std::any_of(pattern.begin(), pattern.end(),
                    [](char ch) { return ch == '\n' || ch == '\r'; })) {
        return makeError(ErrorCode::InvalidRegex,
                         "Multiline search patterns containing LF or CR are not supported.");
    }

    if (!isRegex) {
        return std::monostate{};
    }

    std::size_t i = 0;
    while (i < pattern.size()) {
        if (pattern[i] == '\\') {
            // Even inside \Q...\E, explicitly reject newline escape tokens (e.g. \Q\n\E).
            if (i + 1U < pattern.size() && pattern[i + 1U] == 'Q') {
                const std::size_t endQuote = pattern.find("\\E", i + 2U);
                const std::size_t quoteLimit =
                    (endQuote == std::string_view::npos) ? pattern.size() : endQuote;
                std::size_t q = i + 2U;
                while (q < quoteLimit) {
                    if (pattern[q] == '\\') {
                        std::size_t consumed = 1U;
                        if (containsNewlineEscapeAt(pattern, q, consumed)) {
                            return makeError(
                                ErrorCode::InvalidRegex,
                                "Newline escape sequences inside \\Q...\\E are not supported.");
                        }
                        q += consumed;
                    } else {
                        ++q;
                    }
                }
                i = (endQuote == std::string_view::npos) ? pattern.size() : (endQuote + 2U);
                continue;
            }

            std::size_t consumed = 1U;
            if (containsNewlineEscapeAt(pattern, i, consumed)) {
                return makeError(ErrorCode::InvalidRegex,
                                 "Single-line search rejects newline escape sequences.");
            }
            i += consumed;
            continue;
        }
        ++i;
    }

    return std::monostate{};
}

bool Pcre2SearchBackend::isValidUtf8(std::string_view text) noexcept {
    const std::size_t len = text.size();
    std::size_t i = 0;
    while (i < len) {
        const std::uint8_t b0 = static_cast<std::uint8_t>(text[i]);
        if (b0 < 0x80U) {
            ++i;
            continue;
        }
        if (b0 >= 0xC2U && b0 <= 0xDFU) {
            if (i + 1U >= len) {
                return false;
            }
            const std::uint8_t b1 = static_cast<std::uint8_t>(text[i + 1U]);
            if ((b1 & 0xC0U) != 0x80U) {
                return false;
            }
            i += 2U;
            continue;
        }
        if (b0 >= 0xE0U && b0 <= 0xEFU) {
            if (i + 2U >= len) {
                return false;
            }
            const std::uint8_t b1 = static_cast<std::uint8_t>(text[i + 1U]);
            const bool validB1 = (b0 == 0xE0U) ? (b1 >= 0xA0U && b1 <= 0xBFU)
                                               : ((b0 == 0xEDU) ? (b1 >= 0x80U && b1 <= 0x9FU)
                                                                : (b1 >= 0x80U && b1 <= 0xBFU));
            if (!validB1) {
                return false;
            }
            const std::uint8_t b2 = static_cast<std::uint8_t>(text[i + 2U]);
            if ((b2 & 0xC0U) != 0x80U) {
                return false;
            }
            i += 3U;
            continue;
        }
        if (b0 >= 0xF0U && b0 <= 0xF4U) {
            if (i + 3U >= len) {
                return false;
            }
            const std::uint8_t b1 = static_cast<std::uint8_t>(text[i + 1U]);
            const bool validB1 = (b0 == 0xF0U) ? (b1 >= 0x90U && b1 <= 0xBFU)
                                               : ((b0 == 0xF4U) ? (b1 >= 0x80U && b1 <= 0x8FU)
                                                                : (b1 >= 0x80U && b1 <= 0xBFU));
            if (!validB1) {
                return false;
            }
            const std::uint8_t b2 = static_cast<std::uint8_t>(text[i + 2U]);
            const std::uint8_t b3 = static_cast<std::uint8_t>(text[i + 3U]);
            if ((b2 & 0xC0U) != 0x80U || (b3 & 0xC0U) != 0x80U) {
                return false;
            }
            i += 4U;
            continue;
        }
        return false;
    }
    return true;
}

Result<CompiledSearchPlan> Pcre2SearchBackend::compile(const SearchQuery& query) {
    const Result<> validation = validateSingleLinePattern(query.pattern, query.isRegex);
    if (!isOk(validation)) {
        return getError(validation);
    }

    pcre2_compile_context_8* compileCtx = pcre2_compile_context_create_8(nullptr);
    if (compileCtx == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to allocate PCRE2 compile context.");
    }
    // Always configure PCRE2_NEWLINE_LF via compile context — never in pcre2_compile() options.
    pcre2_set_newline_8(compileCtx, PCRE2_NEWLINE_LF);

    std::uint32_t options = PCRE2_UTF;
    if (!query.isRegex) {
        // Omit PCRE2_UCP whenever PCRE2_LITERAL is set (avoids PCRE2_ERROR_BADOPTION).
        options |= PCRE2_LITERAL;
    } else {
        options |= PCRE2_UCP;
    }
    if (!query.caseSensitive) {
        options |= PCRE2_CASELESS;
    }

    int errorNumber = 0;
    PCRE2_SIZE errorOffset = 0;
    pcre2_code_8* code =
        pcre2_compile_8(reinterpret_cast<PCRE2_SPTR8>(query.pattern.data()), query.pattern.size(),
                        options, &errorNumber, &errorOffset, compileCtx);
    pcre2_compile_context_free_8(compileCtx);

    if (code == nullptr) {
        return makeError(ErrorCode::InvalidRegex, formatPcre2Error(errorNumber) + " at offset " +
                                                      std::to_string(errorOffset));
    }

    std::uint32_t captureCount = 0U;
    pcre2_pattern_info_8(code, PCRE2_INFO_CAPTURECOUNT, &captureCount);

    auto newImpl = std::make_unique<Impl>();
    newImpl->code = code;
    newImpl->isLiteral = !query.isRegex;
    newImpl->ovectorPairs = std::max(1U, captureCount + 1U);

    CompiledSearchPlan plan;
    if (detail::isForceJitFailureForTesting()) {
        newImpl->jitCompiled = false;
        plan.activeEngine = SearchEngineKind::Pcre2Interpreter;
        plan.fallback = FallbackReason::JitBlockedByPolicy;
    } else {
        const int jitRc = pcre2_jit_compile_8(code, PCRE2_JIT_COMPLETE);
        if (jitRc == 0) {
            newImpl->jitCompiled = true;
            plan.activeEngine = SearchEngineKind::Pcre2Jit;
            plan.fallback =
                query.preferVectorscan ? FallbackReason::None : FallbackReason::DisabledByUser;
        } else {
            newImpl->jitCompiled = false;
            plan.activeEngine = SearchEngineKind::Pcre2Interpreter;
            plan.fallback = FallbackReason::JitBlockedByPolicy;
        }
    }

    impl_ = std::move(newImpl);
    plan_ = plan;
    return plan_;
}

Result<> Pcre2SearchBackend::scanSingleLine(std::string_view lineUtf8, LineNumber lineNumber,
                                            bool utf8Validated, const MatchSinkFn& sink) const {
    if (impl_ == nullptr || impl_->code == nullptr) {
        return makeError(ErrorCode::InvalidRegex, "Search backend is not compiled.");
    }

    ThreadMatchContext& tctx = threadMatchContext();
    if (tctx.matchCtx == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to allocate thread-local PCRE2 context.");
    }
    pcre2_set_match_limit_8(tctx.matchCtx, kStage1MatchLimit);
    pcre2_set_depth_limit_8(tctx.matchCtx, kStage1DepthLimit);
    pcre2_set_heap_limit_8(tctx.matchCtx, kStage1HeapLimitKiB);

    pcre2_match_data_8* matchData = tctx.ensureMatchData(impl_->ovectorPairs);
    if (matchData == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to allocate PCRE2 match data.");
    }

    const std::string_view cleanLine = stripSingleTrailingCr(lineUtf8);
    const std::uint32_t matchOptions = utf8Validated ? PCRE2_NO_UTF_CHECK : 0U;

    const int rc = pcre2_match_8(impl_->code, reinterpret_cast<PCRE2_SPTR8>(cleanLine.data()),
                                 cleanLine.size(), 0U, matchOptions, matchData, tctx.matchCtx);
    if (rc >= 0) {
        if (sink) {
            sink(lineNumber, MatchOutcome::Matched);
        }
        return std::monostate{};
    }
    if (rc == PCRE2_ERROR_NOMATCH) {
        return std::monostate{};
    }
    if (isLimitError(rc)) {
        if (sink) {
            sink(lineNumber, MatchOutcome::LimitExceeded);
        }
        return std::monostate{};
    }
    return makeError(ErrorCode::InvalidRegex, formatPcre2Error(rc));
}

Result<> Pcre2SearchBackend::scanValidatedUtf8Block(std::string_view utf8Block,
                                                    LineNumber firstLine,
                                                    const std::vector<std::uint32_t>& lineStarts,
                                                    MatchSinkFn sink) const {
    if (impl_ == nullptr || impl_->code == nullptr) {
        return makeError(ErrorCode::InvalidRegex, "Search backend is not compiled.");
    }

    ThreadMatchContext& tctx = threadMatchContext();
    if (tctx.matchCtx == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to allocate thread-local PCRE2 context.");
    }
    pcre2_set_match_limit_8(tctx.matchCtx, kStage1MatchLimit);
    pcre2_set_depth_limit_8(tctx.matchCtx, kStage1DepthLimit);
    pcre2_set_heap_limit_8(tctx.matchCtx, kStage1HeapLimitKiB);

    pcre2_match_data_8* matchData = tctx.ensureMatchData(impl_->ovectorPairs);
    if (matchData == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to allocate PCRE2 match data.");
    }

    const std::size_t lineCount = lineStarts.size();
    for (std::size_t i = 0; i < lineCount; ++i) {
        const std::size_t start = lineStarts[i];
        const std::size_t end = (i + 1U < lineCount) ? lineStarts[i + 1U] : utf8Block.size();
        if (start > utf8Block.size() || end < start || end > utf8Block.size()) {
            return makeError(ErrorCode::InvalidInput, "Invalid lineStarts offset in scanBlock.");
        }
        const std::string_view cleanLine =
            stripSingleTrailingCr(utf8Block.substr(start, end - start));
        const LineNumber lineNum = firstLine + static_cast<LineNumber>(i);

        const int rc =
            pcre2_match_8(impl_->code, reinterpret_cast<PCRE2_SPTR8>(cleanLine.data()),
                          cleanLine.size(), 0U, PCRE2_NO_UTF_CHECK, matchData, tctx.matchCtx);
        if (rc >= 0) {
            if (sink) {
                sink(lineNum, MatchOutcome::Matched);
            }
        } else if (isLimitError(rc)) {
            if (sink) {
                sink(lineNum, MatchOutcome::LimitExceeded);
            }
        } else if (rc != PCRE2_ERROR_NOMATCH) {
            return makeError(ErrorCode::InvalidRegex, formatPcre2Error(rc));
        }
    }
    return std::monostate{};
}

Result<> Pcre2SearchBackend::scanBlock(std::string_view utf8Block, LineNumber firstLine,
                                       const std::vector<std::uint32_t>& lineStarts,
                                       MatchSinkFn sink) const {
    if (impl_ == nullptr || impl_->code == nullptr) {
        return makeError(ErrorCode::InvalidRegex, "Search backend is not compiled.");
    }

    if (isValidUtf8(utf8Block)) {
        return scanValidatedUtf8Block(utf8Block, firstLine, lineStarts, std::move(sink));
    }

    ThreadMatchContext& tctx = threadMatchContext();
    if (tctx.matchCtx == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to allocate thread-local PCRE2 context.");
    }
    pcre2_set_match_limit_8(tctx.matchCtx, kStage1MatchLimit);
    pcre2_set_depth_limit_8(tctx.matchCtx, kStage1DepthLimit);
    pcre2_set_heap_limit_8(tctx.matchCtx, kStage1HeapLimitKiB);

    pcre2_match_data_8* matchData = tctx.ensureMatchData(impl_->ovectorPairs);
    if (matchData == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to allocate PCRE2 match data.");
    }

    const std::size_t lineCount = lineStarts.size();
    for (std::size_t i = 0; i < lineCount; ++i) {
        const std::size_t start = lineStarts[i];
        const std::size_t end = (i + 1U < lineCount) ? lineStarts[i + 1U] : utf8Block.size();
        if (start > utf8Block.size() || end < start || end > utf8Block.size()) {
            return makeError(ErrorCode::InvalidInput, "Invalid lineStarts offset in scanBlock.");
        }
        const std::string_view cleanLine =
            stripSingleTrailingCr(utf8Block.substr(start, end - start));
        const LineNumber lineNum = firstLine + static_cast<LineNumber>(i);

        const int rc = pcre2_match_8(impl_->code, reinterpret_cast<PCRE2_SPTR8>(cleanLine.data()),
                                     cleanLine.size(), 0U, 0U, matchData, tctx.matchCtx);
        if (rc >= 0) {
            if (sink) {
                sink(lineNum, MatchOutcome::Matched);
            }
        } else if (isLimitError(rc)) {
            if (sink) {
                sink(lineNum, MatchOutcome::LimitExceeded);
            }
        } else if (rc != PCRE2_ERROR_NOMATCH) {
            return makeError(ErrorCode::InvalidRegex, formatPcre2Error(rc));
        }
    }
    return std::monostate{};
}

Result<> Pcre2SearchBackend::extractVisibleSpans(std::string_view lineUtf8,
                                                 std::vector<HighlightSpan>& out) const {
    out.clear();
    if (impl_ == nullptr || impl_->code == nullptr) {
        return makeError(ErrorCode::InvalidRegex, "Search backend is not compiled.");
    }

    ThreadMatchContext& tctx = threadMatchContext();
    if (tctx.matchCtx == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to allocate thread-local PCRE2 context.");
    }
    pcre2_set_match_limit_8(tctx.matchCtx, kStage2MatchLimit);
    pcre2_set_depth_limit_8(tctx.matchCtx, kStage2DepthLimit);
    pcre2_set_heap_limit_8(tctx.matchCtx, kStage2HeapLimitKiB);

    pcre2_match_data_8* matchData = tctx.ensureMatchData(impl_->ovectorPairs);
    if (matchData == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to allocate PCRE2 match data.");
    }

    const std::string_view cleanLine = stripSingleTrailingCr(lineUtf8);
    const std::uint32_t matchOptions = isValidUtf8(cleanLine) ? PCRE2_NO_UTF_CHECK : 0U;

    std::size_t startOffset = 0U;
    while (startOffset <= cleanLine.size()) {
        const int rc =
            pcre2_match_8(impl_->code, reinterpret_cast<PCRE2_SPTR8>(cleanLine.data()),
                          cleanLine.size(), startOffset, matchOptions, matchData, tctx.matchCtx);
        if (rc == PCRE2_ERROR_NOMATCH) {
            break;
        }
        if (isLimitError(rc)) {
            return makeError(ErrorCode::DepthLimitExceeded, formatPcre2Error(rc));
        }
        if (rc < 0) {
            return makeError(ErrorCode::InvalidRegex, formatPcre2Error(rc));
        }

        const PCRE2_SIZE* ovector = pcre2_get_ovector_pointer_8(matchData);
        const std::size_t matchStart = ovector[0];
        const std::size_t matchEnd = ovector[1];
        if (matchEnd > matchStart) {
            HighlightSpan span;
            span.startByte = static_cast<std::uint32_t>(matchStart);
            span.lengthBytes = static_cast<std::uint32_t>(matchEnd - matchStart);
            span.source = SpanSource::SearchMatch;
            out.push_back(span);
            startOffset = matchEnd;
        } else {
            if (startOffset >= cleanLine.size()) {
                break;
            }
            startOffset = advanceUtf8CodePoint(cleanLine, matchEnd);
        }
    }

    return std::monostate{};
}

} // namespace qlogg::core
