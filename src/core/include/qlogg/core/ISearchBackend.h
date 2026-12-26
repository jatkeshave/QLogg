// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace qlogg::core {

struct SearchQuery {
    std::string pattern;
    bool isRegex = true;
    bool caseSensitive = true;
    bool invertMatch = false;
    bool preferVectorscan = true;
};

struct CompiledSearchPlan {
    SearchEngineKind activeEngine = SearchEngineKind::Pcre2Jit;
    FallbackReason fallback = FallbackReason::None;
};

using MatchSinkFn = std::function<void(LineNumber, MatchOutcome)>;

class ISearchBackend {
public:
    virtual ~ISearchBackend() = default;

    virtual Result<CompiledSearchPlan> compile(const SearchQuery& query) = 0;

    // Scans lines within utf8Block using lineStarts byte offsets (one entry per line starting at
    // firstLine). Strips a single trailing '\r' on CRLF lines before matching.
    virtual Result<> scanBlock(std::string_view utf8Block, LineNumber firstLine,
                               const std::vector<std::uint32_t>& lineStarts,
                               MatchSinkFn sink) const = 0;

    // Extracts non-overlapping match spans for a single visible UTF-8 line using Stage 2
    // interactive PCRE2 limits. Strips a single trailing '\r' on CRLF lines before matching.
    // Returns ErrorCode::DepthLimitExceeded if Stage 2 evaluation limits are exceeded.
    virtual Result<> extractVisibleSpans(std::string_view lineUtf8,
                                         std::vector<HighlightSpan>& out) const = 0;
};

} // namespace qlogg::core
