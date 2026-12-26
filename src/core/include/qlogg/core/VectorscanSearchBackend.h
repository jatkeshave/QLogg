// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/ISearchBackend.h"
#include "qlogg/core/Pcre2SearchBackend.h"
#include "qlogg/core/Types.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace qlogg::core {

// Vectorscan SIMD Stage 1 search backend with automatic fallback to Pcre2SearchBackend.
// - Validates single-line pattern constraints (rejecting raw/escaped LF and CR with
//   ErrorCode::InvalidRegex).
// - Routes to internal Pcre2SearchBackend when !query.preferVectorscan
//   (FallbackReason::DisabledByUser), when Vectorscan is unavailable or unsupported on
//   the host CPU, when the pattern uses PCRE-only syntax, \n-matching classes, empty-
//   matching expressions, or unescaped $/\z/\Z on CrLf/Mixed files, or when hs_compile /
//   hs_compile_lit rejects the expression (FallbackReason::UnsupportedVectorscanSyntax).
// - Stage 2 extractVisibleSpans() always delegates to the internal Pcre2SearchBackend.
class VectorscanSearchBackend final : public ISearchBackend {
public:
    VectorscanSearchBackend();
    ~VectorscanSearchBackend() override;

    VectorscanSearchBackend(const VectorscanSearchBackend&) = delete;
    VectorscanSearchBackend& operator=(const VectorscanSearchBackend&) = delete;
    VectorscanSearchBackend(VectorscanSearchBackend&&) noexcept;
    VectorscanSearchBackend& operator=(VectorscanSearchBackend&&) noexcept;

    [[nodiscard]] static constexpr bool isCompiledIn() noexcept {
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
        return true;
#else
        return false;
#endif
    }

    // Returns Vectorscan runtime version (hs_version()), or "unavailable" when compiled
    // without Vectorscan support.
    [[nodiscard]] static std::string vectorscanVersion();

    // Returns true when Vectorscan is compiled in and hs_valid_platform() == HS_SUCCESS.
    [[nodiscard]] static bool isPlatformSupported() noexcept;

    // Returns true when a validated pattern must route to Pcre2SearchBackend rather than
    // Vectorscan for semantic parity (e.g. \n-matching classes, empty-matching patterns,
    // unescaped $/\z/\Z on CrLf/Mixed files, or PCRE-only syntax).
    [[nodiscard]] static bool requiresPcre2Fallback(std::string_view pattern, bool isRegex,
                                                    LineEndingMode lineEnding);

    Result<CompiledSearchPlan> compile(const SearchQuery& query) override;
    Result<CompiledSearchPlan> compile(const SearchQuery& query, LineEndingMode lineEnding);

    Result<> scanBlock(std::string_view utf8Block, LineNumber firstLine,
                       const std::vector<std::uint32_t>& lineStarts,
                       MatchSinkFn sink) const override;

    // Scans a block whose UTF-8 validity has already been verified/sanitized.
    Result<> scanValidatedUtf8Block(std::string_view utf8Block, LineNumber firstLine,
                                    const std::vector<std::uint32_t>& lineStarts,
                                    MatchSinkFn sink) const;

    // Stage 2 span extraction always delegates to internal Pcre2SearchBackend.
    Result<> extractVisibleSpans(std::string_view lineUtf8,
                                 std::vector<HighlightSpan>& out) const override;

    [[nodiscard]] const Pcre2SearchBackend& pcre2Backend() const noexcept {
        return pcre2Backend_;
    }

    [[nodiscard]] CompiledSearchPlan activePlan() const noexcept {
        return plan_;
    }

    [[nodiscard]] bool isCompiled() const noexcept {
        return pcre2Backend_.isCompiled();
    }

    [[nodiscard]] bool usingVectorscan() const noexcept {
        return usingVectorscan_;
    }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    Pcre2SearchBackend pcre2Backend_;
    CompiledSearchPlan plan_{};
    bool usingVectorscan_ = false;
};

#if !defined(QLOGG_HAS_VECTORSCAN) || !QLOGG_HAS_VECTORSCAN

struct VectorscanSearchBackend::Impl {};

inline VectorscanSearchBackend::VectorscanSearchBackend() = default;
inline VectorscanSearchBackend::~VectorscanSearchBackend() = default;
inline VectorscanSearchBackend::VectorscanSearchBackend(VectorscanSearchBackend&&) noexcept =
    default;
inline VectorscanSearchBackend&
VectorscanSearchBackend::operator=(VectorscanSearchBackend&&) noexcept = default;

inline std::string VectorscanSearchBackend::vectorscanVersion() {
    return "unavailable";
}

inline bool VectorscanSearchBackend::isPlatformSupported() noexcept {
    return false;
}

inline bool VectorscanSearchBackend::requiresPcre2Fallback(std::string_view /*pattern*/,
                                                           bool /*isRegex*/,
                                                           LineEndingMode /*lineEnding*/) {
    return true;
}

inline Result<CompiledSearchPlan> VectorscanSearchBackend::compile(const SearchQuery& query) {
    return compile(query, LineEndingMode::Lf);
}

inline Result<CompiledSearchPlan> VectorscanSearchBackend::compile(const SearchQuery& query,
                                                                   LineEndingMode /*lineEnding*/) {
    usingVectorscan_ = false;
    Result<CompiledSearchPlan> pcre2Res = pcre2Backend_.compile(query);
    if (!isOk(pcre2Res)) {
        return getError(pcre2Res);
    }
    plan_ = std::get<CompiledSearchPlan>(pcre2Res);
    if (plan_.activeEngine == SearchEngineKind::Pcre2Jit && !query.preferVectorscan) {
        plan_.fallback = FallbackReason::DisabledByUser;
    }
    return plan_;
}

inline Result<> VectorscanSearchBackend::scanBlock(std::string_view utf8Block, LineNumber firstLine,
                                                   const std::vector<std::uint32_t>& lineStarts,
                                                   MatchSinkFn sink) const {
    return pcre2Backend_.scanBlock(utf8Block, firstLine, lineStarts, std::move(sink));
}

inline Result<>
VectorscanSearchBackend::scanValidatedUtf8Block(std::string_view utf8Block, LineNumber firstLine,
                                                const std::vector<std::uint32_t>& lineStarts,
                                                MatchSinkFn sink) const {
    return pcre2Backend_.scanValidatedUtf8Block(utf8Block, firstLine, lineStarts, std::move(sink));
}

inline Result<>
VectorscanSearchBackend::extractVisibleSpans(std::string_view lineUtf8,
                                             std::vector<HighlightSpan>& out) const {
    return pcre2Backend_.extractVisibleSpans(lineUtf8, out);
}

#endif

} // namespace qlogg::core
