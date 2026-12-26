// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/LineMarks.h"

#include <algorithm>
#include <iterator>

namespace qlogg::core {

bool LineMarks::toggle(LineNumber line) {
    if (line < 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::lower_bound(lines_.begin(), lines_.end(), line);
    if (it != lines_.end() && *it == line) {
        lines_.erase(it);
        return false;
    }
    lines_.insert(it, line);
    return true;
}

bool LineMarks::contains(LineNumber line) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::binary_search(lines_.begin(), lines_.end(), line);
}

std::optional<LineNumber> LineMarks::nextAfter(LineNumber line) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::upper_bound(lines_.begin(), lines_.end(), line);
    if (it == lines_.end()) {
        return std::nullopt;
    }
    return *it;
}

std::optional<LineNumber> LineMarks::prevBefore(LineNumber line) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::lower_bound(lines_.begin(), lines_.end(), line);
    if (it == lines_.begin()) {
        return std::nullopt;
    }
    return *std::prev(it);
}

bool LineMarks::empty() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lines_.empty();
}

std::vector<LineNumber> LineMarks::all() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lines_;
}

void LineMarks::pruneBeyond(LineNumber totalLines) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (totalLines <= 0) {
        lines_.clear();
        return;
    }
    auto it = std::lower_bound(lines_.begin(), lines_.end(), totalLines);
    lines_.erase(it, lines_.end());
}

void LineMarks::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    lines_.clear();
}

} // namespace qlogg::core
