// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <mutex>
#include <optional>
#include <vector>

namespace qlogg::core {

// Thread-safe sorted bookmark store per open document.
class LineMarks {
public:
    LineMarks() = default;

    // Toggles bookmark state for line. Returns true if line is now bookmarked.
    bool toggle(LineNumber line);

    [[nodiscard]] bool contains(LineNumber line) const;
    [[nodiscard]] std::optional<LineNumber> nextAfter(LineNumber line) const;
    [[nodiscard]] std::optional<LineNumber> prevBefore(LineNumber line) const;
    [[nodiscard]] bool empty() const;
    [[nodiscard]] std::vector<LineNumber> all() const;

    // Removes all bookmarks at or beyond totalLines.
    void pruneBeyond(LineNumber totalLines);

    void clear();

private:
    mutable std::mutex mutex_;
    std::vector<LineNumber> lines_;
};

} // namespace qlogg::core
