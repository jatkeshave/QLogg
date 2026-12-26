// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/ISearchBackend.h"
#include "qlogg/core/Types.h"

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace qlogg::core {

namespace detail {

// Internal test hook simulating OS W^X / SELinux denial of PCRE2 JIT mappings.
void setForceJitFailureForTesting(bool force) noexcept;
[[nodiscard]] bool isForceJitFailureForTesting() noexcept;

} // namespace detail

// Directly linked libpcre2-8 backend enforcing:
// - Single-line pattern validation (rejects newline escapes/literals with ErrorCode::InvalidRegex).
// - PCRE2_NEWLINE_LF configured via pcre2_set_newline() on a compile context (never in options).
// - PCRE2_UCP omitted whenever PCRE2_LITERAL (!isRegex) is set.
// - Single trailing '\r' stripping for CRLF lines in both scanBlock() and extractVisibleSpans().
// - JIT compilation with fallback to interpreter (FallbackReason::JitBlockedByPolicy).
// - Per-thread match context + JIT stack (32 KiB .. 1 MiB).
// - Stage 1 limits (match_limit=100000, depth_limit=2500, heap_limit=16384 KiB) in scanBlock().
// - Stage 2 limits (match_limit=10000, depth_limit=500, heap_limit=4096 KiB) in
//   extractVisibleSpans().
class Pcre2SearchBackend final : public ISearchBackend {
public:
    static constexpr std::uint32_t kStage1MatchLimit = 100000U;
    static constexpr std::uint32_t kStage1DepthLimit = 2500U;
    static constexpr std::uint32_t kStage1HeapLimitKiB = 16384U;

    static constexpr std::uint32_t kStage2MatchLimit = 10000U;
    static constexpr std::uint32_t kStage2DepthLimit = 500U;
    static constexpr std::uint32_t kStage2HeapLimitKiB = 4096U;

    Pcre2SearchBackend();
    ~Pcre2SearchBackend() override;

    Pcre2SearchBackend(const Pcre2SearchBackend&) = delete;
    Pcre2SearchBackend& operator=(const Pcre2SearchBackend&) = delete;
    Pcre2SearchBackend(Pcre2SearchBackend&&) noexcept;
    Pcre2SearchBackend& operator=(Pcre2SearchBackend&&) noexcept;

    // Validates v1 single-line search query constraints.
    [[nodiscard]] static Result<> validateSingleLinePattern(std::string_view pattern, bool isRegex);

    // Fast UTF-8 byte sequence validator.
    [[nodiscard]] static bool isValidUtf8(std::string_view text) noexcept;

    Result<CompiledSearchPlan> compile(const SearchQuery& query) override;

    Result<> scanBlock(std::string_view utf8Block, LineNumber firstLine,
                       const std::vector<std::uint32_t>& lineStarts,
                       MatchSinkFn sink) const override;

    // Scans a block whose UTF-8 validity has already been verified/sanitized, enabling
    // PCRE2_NO_UTF_CHECK for the fast path.
    Result<> scanValidatedUtf8Block(std::string_view utf8Block, LineNumber firstLine,
                                    const std::vector<std::uint32_t>& lineStarts,
                                    MatchSinkFn sink) const;

    // Scans a single line using Stage 1 limits. When utf8Validated is true, sets
    // PCRE2_NO_UTF_CHECK.
    Result<> scanSingleLine(std::string_view lineUtf8, LineNumber lineNumber, bool utf8Validated,
                            const MatchSinkFn& sink) const;

    Result<> extractVisibleSpans(std::string_view lineUtf8,
                                 std::vector<HighlightSpan>& out) const override;

    [[nodiscard]] CompiledSearchPlan activePlan() const noexcept {
        return plan_;
    }

    [[nodiscard]] bool isCompiled() const noexcept {
        return impl_ != nullptr;
    }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    CompiledSearchPlan plan_{};
};

} // namespace qlogg::core
