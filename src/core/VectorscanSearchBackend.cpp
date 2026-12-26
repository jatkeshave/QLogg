// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/VectorscanSearchBackend.h"

#include <hs/hs.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qlogg::core {

namespace {

std::atomic<std::uint64_t> gNextDatabaseId{1U};
constexpr int kMaxRegexNestingDepth = 64;

struct ThreadScratchSlot {
    std::uint64_t dbId = 0U;
    hs_scratch_t* scratch = nullptr;

    ~ThreadScratchSlot() {
        if (scratch != nullptr) {
            hs_free_scratch(scratch);
        }
    }

    ThreadScratchSlot() = default;
    ThreadScratchSlot(const ThreadScratchSlot&) = delete;
    ThreadScratchSlot& operator=(const ThreadScratchSlot&) = delete;
};

[[nodiscard]] hs_scratch_t* acquireThreadScratch(std::uint64_t dbId,
                                                 const hs_scratch_t* protoScratch) noexcept {
    thread_local ThreadScratchSlot slot;
    if (slot.dbId == dbId && slot.scratch != nullptr) {
        return slot.scratch;
    }
    if (slot.scratch != nullptr) {
        hs_free_scratch(slot.scratch);
        slot.scratch = nullptr;
        slot.dbId = 0U;
    }
    hs_scratch_t* cloned = nullptr;
    if (hs_clone_scratch(protoScratch, &cloned) != HS_SUCCESS || cloned == nullptr) {
        return nullptr;
    }
    slot.dbId = dbId;
    slot.scratch = cloned;
    return slot.scratch;
}

[[nodiscard]] bool containsNonAsciiByte(std::string_view text) noexcept {
    return std::any_of(text.begin(), text.end(),
                       [](char ch) { return static_cast<std::uint8_t>(ch) >= 0x80U; });
}

[[nodiscard]] std::optional<std::uint32_t> parseHexValue(std::string_view hex) noexcept {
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

[[nodiscard]] bool isNewlineMatchingUnicodeProperty(std::string_view propName) noexcept {
    std::array<char, 32> buf{};
    std::size_t len = 0U;
    for (char ch : propName) {
        if (ch == '_' || ch == '-' || ch == ' ') {
            continue;
        }
        if (len >= buf.size()) {
            return true;
        }
        if (ch >= 'a' && ch <= 'z') {
            buf[len++] = static_cast<char>(ch - ('a' - 'A'));
        } else {
            buf[len++] = ch;
        }
    }
    const std::string_view norm(buf.data(), len);
    return norm == "SPACE" || norm == "XPS" || norm == "XSP" || norm == "WHITESPACE" ||
           norm == "WSPACE" || norm == "CNTRL" || norm == "CONTROL" || norm == "CC" ||
           norm == "C" || norm == "OTHER" || norm == "Z" || norm == "ZL" || norm == "ZP" ||
           norm == "SEPARATOR" || norm == "LINESEPARATOR" || norm == "PARAGRAPHSEPARATOR" ||
           norm == "ANY" || norm == "ASCII";
}

[[nodiscard]] bool isNewlineMatchingPosixClass(std::string_view name) noexcept {
    if (name.empty() || name.front() == '^') {
        return true;
    }
    return name == "space" || name == "cntrl" || name == "ascii";
}

[[nodiscard]] bool rangeCoversForbiddenNewline(std::uint32_t low, std::uint32_t high,
                                               LineEndingMode lineEnding) noexcept {
    if (low > high) {
        return true;
    }
    if (low <= 0x0AU && 0x0AU <= high) {
        return true;
    }
    if (lineEnding != LineEndingMode::Lf && low <= 0x0DU && 0x0DU <= high) {
        return true;
    }
    return false;
}

// Consumes a \p{...} or \pX property starting at the 'p' index (pos points at 'p').
// Returns true if the property can match LF/CR or is malformed.
[[nodiscard]] bool consumeUnicodePropertyCheckFallback(std::string_view pattern,
                                                       std::size_t& pos) noexcept {
    ++pos; // past 'p'
    if (pos >= pattern.size()) {
        return true;
    }
    if (pattern[pos] == '{') {
        const std::size_t close = pattern.find('}', pos + 1U);
        if (close == std::string_view::npos) {
            return true;
        }
        std::string_view inner = pattern.substr(pos + 1U, close - pos - 1U);
        pos = close + 1U;
        if (inner.empty() || inner.front() == '^') {
            return true;
        }
        return isNewlineMatchingUnicodeProperty(inner);
    }
    const std::string_view single = pattern.substr(pos, 1U);
    ++pos;
    return isNewlineMatchingUnicodeProperty(single);
}

// Consumes a single escape starting at '\\' inside a character class.
// Sets outCodePoint when the escape represents a single concrete character (for range checks).
// Returns true if this escape requires PCRE2 fallback.
[[nodiscard]] bool consumeCharClassEscape(std::string_view pattern, std::size_t& pos,
                                          std::optional<std::uint32_t>& outCodePoint) noexcept {
    outCodePoint = std::nullopt;
    if (pos + 1U >= pattern.size()) {
        return true;
    }
    const char next = pattern[pos + 1U];
    if (next == 's' || next == 'W' || next == 'D' || next == 'H' || next == 'v' || next == 'R' ||
        next == 'C' || next == 'P' || next == 'c' || next == 'o' || (next >= '0' && next <= '7')) {
        return true;
    }
    if (next == 'p') {
        ++pos; // point at 'p'
        return consumeUnicodePropertyCheckFallback(pattern, pos);
    }
    if (next == 'Q') {
        const std::size_t endQ = pattern.find("\\E", pos + 2U);
        pos = (endQ == std::string_view::npos) ? pattern.size() : (endQ + 2U);
        return false;
    }
    if (next == 'x') {
        if (pos + 2U < pattern.size() && pattern[pos + 2U] == '{') {
            const std::size_t close = pattern.find('}', pos + 3U);
            if (close == std::string_view::npos) {
                return true;
            }
            outCodePoint = parseHexValue(pattern.substr(pos + 3U, close - pos - 3U));
            pos = close + 1U;
            return !outCodePoint.has_value();
        }
        if (pos + 3U < pattern.size()) {
            outCodePoint = parseHexValue(pattern.substr(pos + 2U, 2U));
            pos += 4U;
            return !outCodePoint.has_value();
        }
        return true;
    }
    if (next == 'd' || next == 'w' || next == 'S' || next == 'h' || next == 'V') {
        pos += 2U;
        return false;
    }
    if (next == 't') {
        outCodePoint = 0x09U;
    } else if (next == 'f') {
        outCodePoint = 0x0CU;
    } else if (next == 'a') {
        outCodePoint = 0x07U;
    } else if (next == 'e') {
        outCodePoint = 0x1BU;
    } else if (next == 'b') {
        outCodePoint = 0x08U;
    } else {
        outCodePoint = static_cast<std::uint8_t>(next);
    }
    pos += 2U;
    return false;
}

// Scans a character class [...] starting at '['. Returns true if PCRE2 fallback is required.
[[nodiscard]] bool scanCharClassForFallback(std::string_view pattern, std::size_t& pos,
                                            LineEndingMode lineEnding) noexcept {
    ++pos; // past '['
    if (pos >= pattern.size()) {
        return true;
    }
    if (pattern[pos] == '^') {
        return true;
    }

    std::optional<std::uint32_t> prevCp;
    bool inRange = false;

    if (pattern[pos] == ']') {
        prevCp = static_cast<std::uint32_t>(']');
        ++pos;
    }

    while (pos < pattern.size()) {
        const char ch = pattern[pos];
        if (ch == ']') {
            ++pos;
            return false;
        }
        if (ch == '[' && pos + 1U < pattern.size() && pattern[pos + 1U] == ':') {
            const std::size_t close = pattern.find(":]", pos + 2U);
            if (close == std::string_view::npos) {
                return true;
            }
            if (isNewlineMatchingPosixClass(pattern.substr(pos + 2U, close - pos - 2U))) {
                return true;
            }
            pos = close + 2U;
            prevCp = std::nullopt;
            inRange = false;
            continue;
        }
        if (ch == '\\') {
            std::optional<std::uint32_t> cp;
            if (consumeCharClassEscape(pattern, pos, cp)) {
                return true;
            }
            if (inRange) {
                if (!prevCp.has_value() || !cp.has_value() ||
                    rangeCoversForbiddenNewline(*prevCp, *cp, lineEnding)) {
                    return true;
                }
                inRange = false;
                prevCp = std::nullopt;
            } else {
                prevCp = cp;
            }
            continue;
        }
        if (ch == '-' && prevCp.has_value() && pos + 1U < pattern.size() &&
            pattern[pos + 1U] != ']') {
            inRange = true;
            ++pos;
            continue;
        }
        const std::uint32_t cp = static_cast<std::uint8_t>(ch);
        ++pos;
        if (inRange) {
            if (rangeCoversForbiddenNewline(*prevCp, cp, lineEnding)) {
                return true;
            }
            inRange = false;
            prevCp = std::nullopt;
        } else {
            prevCp = cp;
        }
    }
    return true;
}

// Inspects a (?...) or (*...) group header starting at '('. Advances pos past the group header
// (or entire comment/flag token) and returns true if PCRE2 fallback is required.
[[nodiscard]] bool scanSpecialGroupForFallback(std::string_view pattern,
                                               std::size_t& pos) noexcept {
    if (pos + 1U >= pattern.size()) {
        ++pos;
        return false;
    }
    if (pattern[pos + 1U] == '*') {
        return true; // PCRE control verbs (*...)
    }
    if (pattern[pos + 1U] != '?') {
        ++pos;
        return false;
    }

    pos += 2U; // past "(?"
    if (pos >= pattern.size()) {
        return true;
    }
    const char next = pattern[pos];
    if (next == ':') {
        ++pos;
        return false;
    }
    if (next == '#') {
        const std::size_t close = pattern.find(')', pos + 1U);
        if (close == std::string_view::npos) {
            return true;
        }
        pos = close + 1U;
        return false;
    }
    if (next == '=' || next == '!' || next == '>' || next == '(' || next == 'R' || next == '&' ||
        next == '|' || next == 'C' || next == '+' || (next >= '0' && next <= '9')) {
        return true;
    }
    if (next == '<') {
        if (pos + 1U >= pattern.size() || pattern[pos + 1U] == '=' || pattern[pos + 1U] == '!') {
            return true; // lookbehind
        }
        const std::size_t close = pattern.find('>', pos + 1U);
        if (close == std::string_view::npos) {
            return true;
        }
        pos = close + 1U;
        return false;
    }
    if (next == 'P') {
        if (pos + 1U >= pattern.size() || pattern[pos + 1U] != '<') {
            return true; // (?P=name) or (?P>name)
        }
        const std::size_t close = pattern.find('>', pos + 2U);
        if (close == std::string_view::npos) {
            return true;
        }
        pos = close + 1U;
        return false;
    }

    // Inline flag group: (?flags) or (?flags:...)
    bool negated = false;
    while (pos < pattern.size()) {
        const char f = pattern[pos];
        if (f == ')' || f == ':') {
            ++pos;
            return false;
        }
        if (f == '-') {
            negated = true;
            ++pos;
            if (pos < pattern.size() && pattern[pos] >= '0' && pattern[pos] <= '9') {
                return true; // relative subroutine call (?-1)
            }
            continue;
        }
        if (f == '^') {
            return true; // resets multiline flag
        }
        if (!negated && (f == 's' || f == 'x')) {
            return true; // DOTALL or EXTENDED
        }
        if (negated && f == 'm') {
            return true; // disables MULTILINE
        }
        if (f == 'i' || f == 'm' || f == 's' || f == 'x' || f == 'U' || f == 'J' || f == 'n') {
            ++pos;
            continue;
        }
        return true;
    }
    return true;
}

[[nodiscard]] bool scanPatternSyntaxForFallback(std::string_view pattern, LineEndingMode lineEnding,
                                                bool& mayMatchCr) noexcept {
    mayMatchCr = false;
    if (pattern.find('\0') != std::string_view::npos) {
        return true;
    }

    std::size_t i = 0U;
    while (i < pattern.size()) {
        const char ch = pattern[i];
        if (ch == '\\') {
            if (i + 1U >= pattern.size()) {
                return true;
            }
            const char next = pattern[i + 1U];
            if (next == 'Q') {
                const std::size_t endQ = pattern.find("\\E", i + 2U);
                i = (endQ == std::string_view::npos) ? pattern.size() : (endQ + 2U);
                continue;
            }
            // Vectorscan does not support \b/\B word boundaries when HS_FLAG_UCP is active.
            if (next == 's' || next == 'W' || next == 'D' || next == 'H' || next == 'v' ||
                next == 'R' || next == 'C' || next == 'A' || next == 'z' || next == 'Z' ||
                next == 'G' || next == 'K' || next == 'X' || next == 'P' || next == 'g' ||
                next == 'k' || next == 'c' || next == 'o' || next == 'b' || next == 'B' ||
                (next >= '0' && next <= '9')) {
                return true;
            }
            if (next == 'p') {
                ++i; // point at 'p'
                if (consumeUnicodePropertyCheckFallback(pattern, i)) {
                    return true;
                }
                continue;
            }
            i += 2U;
            continue;
        }
        if (ch == '[') {
            if (scanCharClassForFallback(pattern, i, lineEnding)) {
                return true;
            }
            continue;
        }
        if (ch == '(') {
            if (scanSpecialGroupForFallback(pattern, i)) {
                return true;
            }
            continue;
        }
        if (ch == '$') {
            if (lineEnding != LineEndingMode::Lf) {
                return true;
            }
            ++i;
            continue;
        }
        if (ch == '.') {
            mayMatchCr = true;
            ++i;
            continue;
        }
        if ((ch == '*' || ch == '+' || ch == '?' || ch == '}') && i + 1U < pattern.size() &&
            pattern[i + 1U] == '+') {
            return true; // possessive quantifier
        }
        ++i;
    }
    return false;
}

// Recursive-descent nullable-expression checker for empty-matching patterns (a*, ^$, foo|, a?,
// a{0,3}, etc.). Conservatively returns true when depth exceeds kMaxRegexNestingDepth.
class EmptyMatchChecker {
public:
    explicit EmptyMatchChecker(std::string_view pattern) noexcept : pattern_(pattern) {}

    [[nodiscard]] bool canMatchEmpty() noexcept {
        std::size_t pos = 0U;
        const bool result = parseAlternation(pos, 0);
        return hitDepthLimit_ || result;
    }

private:
    [[nodiscard]] bool parseAlternation(std::size_t& pos, int depth) noexcept {
        if (hitDepthLimit_ || depth > kMaxRegexNestingDepth) {
            hitDepthLimit_ = true;
            pos = pattern_.size();
            return true;
        }
        bool anyNullable = parseConcat(pos, depth);
        while (!hitDepthLimit_ && pos < pattern_.size() && pattern_[pos] == '|') {
            ++pos;
            const bool branchNullable = parseConcat(pos, depth);
            anyNullable = anyNullable || branchNullable;
        }
        return hitDepthLimit_ || anyNullable;
    }

    [[nodiscard]] bool parseConcat(std::size_t& pos, int depth) noexcept {
        if (hitDepthLimit_) {
            return true;
        }
        bool allNullable = true;
        while (!hitDepthLimit_ && pos < pattern_.size() && pattern_[pos] != '|' &&
               pattern_[pos] != ')') {
            bool atomNullable = parseAtom(pos, depth);
            if (hitDepthLimit_) {
                return true;
            }
            if (parseQuantifierIsZeroMin(pos)) {
                atomNullable = true;
            }
            allNullable = allNullable && atomNullable;
        }
        return allNullable;
    }

    void skipCharClass(std::size_t& pos) noexcept {
        ++pos; // past '['
        if (pos < pattern_.size() && pattern_[pos] == '^') {
            ++pos;
        }
        if (pos < pattern_.size() && pattern_[pos] == ']') {
            ++pos;
        }
        while (pos < pattern_.size()) {
            if (pattern_[pos] == '\\') {
                pos = std::min(pattern_.size(), pos + 2U);
                continue;
            }
            if (pattern_[pos] == '[' && pos + 1U < pattern_.size() && pattern_[pos + 1U] == ':') {
                const std::size_t close = pattern_.find(":]", pos + 2U);
                pos = (close == std::string_view::npos) ? pattern_.size() : (close + 2U);
                continue;
            }
            if (pattern_[pos] == ']') {
                ++pos;
                return;
            }
            ++pos;
        }
    }

    [[nodiscard]] bool parseAtom(std::size_t& pos, int depth) noexcept {
        const char ch = pattern_[pos];
        if (ch == '(') {
            return parseGroup(pos, depth);
        }
        if (ch == '[') {
            skipCharClass(pos);
            return false;
        }
        if (ch == '^' || ch == '$') {
            ++pos;
            return true;
        }
        if (ch == '\\') {
            return parseEscapeAtom(pos);
        }
        ++pos;
        return false;
    }

    [[nodiscard]] bool parseGroup(std::size_t& pos, int depth) noexcept {
        ++pos; // past '('
        if (pos < pattern_.size() && pattern_[pos] == '?') {
            ++pos;
            if (pos >= pattern_.size()) {
                return true;
            }
            const char tag = pattern_[pos];
            if (tag == '#') {
                const std::size_t close = pattern_.find(')', pos + 1U);
                pos = (close == std::string_view::npos) ? pattern_.size() : (close + 1U);
                return true;
            }
            if (tag == ':') {
                ++pos;
            } else if (tag == 'P' && pos + 1U < pattern_.size() && pattern_[pos + 1U] == '<') {
                const std::size_t close = pattern_.find('>', pos + 2U);
                pos = (close == std::string_view::npos) ? pattern_.size() : (close + 1U);
            } else if (tag == '<') {
                const std::size_t close = pattern_.find('>', pos + 1U);
                pos = (close == std::string_view::npos) ? pattern_.size() : (close + 1U);
            } else {
                // Inline flags (?i) or (?i:...)
                while (pos < pattern_.size() && pattern_[pos] != ')' && pattern_[pos] != ':') {
                    ++pos;
                }
                if (pos < pattern_.size() && pattern_[pos] == ')') {
                    ++pos;
                    return true;
                }
                if (pos < pattern_.size() && pattern_[pos] == ':') {
                    ++pos;
                }
            }
        }

        const bool inner = parseAlternation(pos, depth + 1);
        if (pos < pattern_.size() && pattern_[pos] == ')') {
            ++pos;
        }
        return inner;
    }

    [[nodiscard]] bool parseEscapeAtom(std::size_t& pos) noexcept {
        if (pos + 1U >= pattern_.size()) {
            ++pos;
            return false;
        }
        const char next = pattern_[pos + 1U];
        if (next == 'b' || next == 'B' || next == 'A' || next == 'z' || next == 'Z' ||
            next == 'G') {
            pos += 2U;
            return true;
        }
        if (next == 'Q') {
            const std::size_t endQ = pattern_.find("\\E", pos + 2U);
            const std::size_t bodyLen = (endQ == std::string_view::npos)
                                            ? (pattern_.size() - (pos + 2U))
                                            : (endQ - pos - 2U);
            pos = (endQ == std::string_view::npos) ? pattern_.size() : (endQ + 2U);
            return bodyLen == 0U;
        }
        if (next == 'p' || next == 'P') {
            pos += 2U;
            if (pos < pattern_.size() && pattern_[pos] == '{') {
                const std::size_t close = pattern_.find('}', pos + 1U);
                pos = (close == std::string_view::npos) ? pattern_.size() : (close + 1U);
            } else if (pos < pattern_.size()) {
                ++pos;
            }
            return false;
        }
        if (next == 'x') {
            pos += 2U;
            if (pos < pattern_.size() && pattern_[pos] == '{') {
                const std::size_t close = pattern_.find('}', pos + 1U);
                pos = (close == std::string_view::npos) ? pattern_.size() : (close + 1U);
            } else {
                pos = std::min(pattern_.size(), pos + 2U);
            }
            return false;
        }
        pos += 2U;
        return false;
    }

    [[nodiscard]] bool parseQuantifierIsZeroMin(std::size_t& pos) noexcept {
        bool zeroMin = false;
        while (pos < pattern_.size()) {
            const char q = pattern_[pos];
            if (q == '*' || q == '?') {
                zeroMin = true;
                ++pos;
                if (pos < pattern_.size() && (pattern_[pos] == '?' || pattern_[pos] == '+')) {
                    ++pos;
                }
                continue;
            }
            if (q == '+') {
                ++pos;
                if (pos < pattern_.size() && (pattern_[pos] == '?' || pattern_[pos] == '+')) {
                    ++pos;
                }
                continue;
            }
            if (q == '{') {
                std::size_t k = pos + 1U;
                std::size_t digits = 0U;
                std::uint64_t minCount = 0U;
                while (k < pattern_.size() && pattern_[k] >= '0' && pattern_[k] <= '9') {
                    if (minCount < std::uint64_t{1000000}) {
                        const auto digit = static_cast<std::uint64_t>(
                            static_cast<unsigned int>(static_cast<unsigned char>(pattern_[k])) -
                            static_cast<unsigned int>('0'));
                        minCount = (minCount * std::uint64_t{10}) + digit;
                    }
                    ++k;
                    ++digits;
                }
                if (digits == 0U) {
                    break;
                }
                if (k < pattern_.size() && pattern_[k] == ',') {
                    ++k;
                    while (k < pattern_.size() && pattern_[k] >= '0' && pattern_[k] <= '9') {
                        ++k;
                    }
                }
                if (k < pattern_.size() && pattern_[k] == '}') {
                    pos = k + 1U;
                    if (minCount == 0ULL) {
                        zeroMin = true;
                    }
                    if (pos < pattern_.size() && (pattern_[pos] == '?' || pattern_[pos] == '+')) {
                        ++pos;
                    }
                    continue;
                }
                break;
            }
            break;
        }
        return zeroMin;
    }

    std::string_view pattern_;
    bool hitDepthLimit_ = false;
};

void appendReplacementUtf8(std::string& out) {
    out.push_back(static_cast<char>(0xEF));
    out.push_back(static_cast<char>(0xBF));
    out.push_back(static_cast<char>(0xBD));
}

void sanitizeLineUtf8(std::string_view input, std::string& out) {
    const std::size_t len = input.size();
    std::size_t i = 0U;
    while (i < len) {
        const std::uint8_t b0 = static_cast<std::uint8_t>(input[i]);
        if (b0 < 0x80U) {
            out.push_back(static_cast<char>(b0));
            ++i;
            continue;
        }
        if (b0 >= 0xC2U && b0 <= 0xDFU) {
            if (i + 1U < len) {
                const std::uint8_t b1 = static_cast<std::uint8_t>(input[i + 1U]);
                if ((b1 & 0xC0U) == 0x80U) {
                    out.push_back(static_cast<char>(b0));
                    out.push_back(static_cast<char>(b1));
                    i += 2U;
                    continue;
                }
            }
            appendReplacementUtf8(out);
            ++i;
            continue;
        }
        if (b0 >= 0xE0U && b0 <= 0xEFU) {
            if (i + 2U < len) {
                const std::uint8_t b1 = static_cast<std::uint8_t>(input[i + 1U]);
                const bool validB1 = (b0 == 0xE0U) ? (b1 >= 0xA0U && b1 <= 0xBFU)
                                                   : ((b0 == 0xEDU) ? (b1 >= 0x80U && b1 <= 0x9FU)
                                                                    : (b1 >= 0x80U && b1 <= 0xBFU));
                const std::uint8_t b2 = static_cast<std::uint8_t>(input[i + 2U]);
                if (validB1 && (b2 & 0xC0U) == 0x80U) {
                    out.push_back(static_cast<char>(b0));
                    out.push_back(static_cast<char>(b1));
                    out.push_back(static_cast<char>(b2));
                    i += 3U;
                    continue;
                }
            }
            appendReplacementUtf8(out);
            ++i;
            continue;
        }
        if (b0 >= 0xF0U && b0 <= 0xF4U) {
            if (i + 3U < len) {
                const std::uint8_t b1 = static_cast<std::uint8_t>(input[i + 1U]);
                const bool validB1 = (b0 == 0xF0U) ? (b1 >= 0x90U && b1 <= 0xBFU)
                                                   : ((b0 == 0xF4U) ? (b1 >= 0x80U && b1 <= 0x8FU)
                                                                    : (b1 >= 0x80U && b1 <= 0xBFU));
                const std::uint8_t b2 = static_cast<std::uint8_t>(input[i + 2U]);
                const std::uint8_t b3 = static_cast<std::uint8_t>(input[i + 3U]);
                if (validB1 && (b2 & 0xC0U) == 0x80U && (b3 & 0xC0U) == 0x80U) {
                    out.push_back(static_cast<char>(b0));
                    out.push_back(static_cast<char>(b1));
                    out.push_back(static_cast<char>(b2));
                    out.push_back(static_cast<char>(b3));
                    i += 4U;
                    continue;
                }
            }
            appendReplacementUtf8(out);
            ++i;
            continue;
        }
        appendReplacementUtf8(out);
        ++i;
    }
}

void stripSingleTrailingCrPerLine(std::string_view utf8Block,
                                  const std::vector<std::uint32_t>& lineStarts,
                                  std::string& outBlock,
                                  std::vector<std::uint32_t>& outLineStarts) {
    outBlock.clear();
    outBlock.reserve(utf8Block.size());
    outLineStarts.clear();
    outLineStarts.reserve(lineStarts.size());

    const std::size_t lineCount = lineStarts.size();
    for (std::size_t i = 0U; i < lineCount; ++i) {
        const std::size_t start = lineStarts[i];
        const std::size_t end = (i + 1U < lineCount) ? lineStarts[i + 1U] : utf8Block.size();
        outLineStarts.push_back(static_cast<std::uint32_t>(outBlock.size()));
        std::string_view line = utf8Block.substr(start, end - start);
        const bool hadLf = !line.empty() && line.back() == '\n';
        if (hadLf) {
            line.remove_suffix(1U);
        }
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1U);
        }
        outBlock.append(line);
        if (hadLf) {
            outBlock.push_back('\n');
        }
    }
}

constexpr std::uint32_t kMaxCallbacksPerLineBeforeTerminate = 4U;
constexpr std::size_t kMinRemainingBytesToTerminate = 256U;

struct ScanCallbackContext {
    const std::vector<std::uint32_t>* lineStarts = nullptr;
    std::size_t blockSize = 0U;
    LineNumber firstLine = 0;
    std::size_t resumeOffset = 0U;
    std::size_t lineIdx = 0U;
    std::size_t lastMatchedLineIdx = std::numeric_limits<std::size_t>::max();
    std::uint32_t sameLineHitCount = 0U;
    std::size_t nextResumeOffset = 0U;
    bool matchedInCall = false;
    const MatchSinkFn* sink = nullptr;
};

int onVectorscanMatch(unsigned int /*id*/, unsigned long long /*from*/, unsigned long long to,
                      unsigned int /*flags*/, void* context) {
    auto* ctx = static_cast<ScanCallbackContext*>(context);
    const std::size_t relEnd = static_cast<std::size_t>(to);
    const std::size_t absEnd = ctx->resumeOffset + relEnd;
    const std::size_t absPos = (absEnd > ctx->resumeOffset) ? (absEnd - 1U) : ctx->resumeOffset;

    const auto& starts = *ctx->lineStarts;
    std::size_t idx = ctx->lineIdx;
    if (idx + 1U < starts.size() && starts[idx + 1U] <= absPos) {
        if (idx + 2U < starts.size() && starts[idx + 2U] <= absPos) {
            const auto it = std::upper_bound(starts.begin() + static_cast<std::ptrdiff_t>(idx + 1U),
                                             starts.end(), static_cast<std::uint32_t>(absPos));
            idx = static_cast<std::size_t>(it - starts.begin()) - 1U;
        } else {
            ++idx;
        }
    }

    if (idx != ctx->lastMatchedLineIdx) {
        if (ctx->sink != nullptr && *ctx->sink) {
            (*ctx->sink)(ctx->firstLine + static_cast<LineNumber>(idx), MatchOutcome::Matched);
        }
        ctx->lastMatchedLineIdx = idx;
        ctx->sameLineHitCount = 1U;
        ctx->lineIdx = idx;
        return 0;
    }

    ++ctx->sameLineHitCount;
    const std::size_t lineEnd =
        (idx + 1U < starts.size()) ? static_cast<std::size_t>(starts[idx + 1U]) : ctx->blockSize;
    if (ctx->sameLineHitCount >= kMaxCallbacksPerLineBeforeTerminate && lineEnd > absEnd &&
        (lineEnd - absEnd) > kMinRemainingBytesToTerminate) {
        ctx->lineIdx = idx + 1U;
        ctx->nextResumeOffset = lineEnd;
        ctx->matchedInCall = true;
        ctx->sameLineHitCount = 0U;
        return HS_SCAN_TERMINATED;
    }
    return 0;
}

[[nodiscard]] bool validateLineStarts(std::string_view utf8Block,
                                      const std::vector<std::uint32_t>& lineStarts) noexcept {
    for (std::size_t i = 0U; i < lineStarts.size(); ++i) {
        if (lineStarts[i] > utf8Block.size() || (i > 0U && lineStarts[i] < lineStarts[i - 1U])) {
            return false;
        }
    }
    return true;
}

} // namespace

struct VectorscanSearchBackend::Impl {
    hs_database_t* db = nullptr;
    hs_scratch_t* protoScratch = nullptr;
    std::uint64_t dbId = 0U;
    LineEndingMode lineEnding = LineEndingMode::Lf;
    bool patternMayMatchCr = false;

    ~Impl() {
        if (protoScratch != nullptr) {
            hs_free_scratch(protoScratch);
        }
        if (db != nullptr) {
            hs_free_database(db);
        }
    }
};

VectorscanSearchBackend::VectorscanSearchBackend() = default;
VectorscanSearchBackend::~VectorscanSearchBackend() = default;
VectorscanSearchBackend::VectorscanSearchBackend(VectorscanSearchBackend&&) noexcept = default;
VectorscanSearchBackend&
VectorscanSearchBackend::operator=(VectorscanSearchBackend&&) noexcept = default;

std::string VectorscanSearchBackend::vectorscanVersion() {
    const char* ver = hs_version();
    return (ver != nullptr) ? std::string(ver) : std::string("unknown");
}

bool VectorscanSearchBackend::isPlatformSupported() noexcept {
    return hs_valid_platform() == HS_SUCCESS;
}

bool VectorscanSearchBackend::requiresPcre2Fallback(std::string_view pattern, bool isRegex,
                                                    LineEndingMode lineEnding) {
    if (pattern.empty()) {
        return true;
    }
    if (!isRegex) {
        return false;
    }
    bool mayMatchCr = false;
    if (scanPatternSyntaxForFallback(pattern, lineEnding, mayMatchCr)) {
        return true;
    }
    EmptyMatchChecker emptyChecker(pattern);
    return emptyChecker.canMatchEmpty();
}

Result<CompiledSearchPlan> VectorscanSearchBackend::compile(const SearchQuery& query) {
    return compile(query, LineEndingMode::Lf);
}

Result<CompiledSearchPlan> VectorscanSearchBackend::compile(const SearchQuery& query,
                                                            LineEndingMode lineEnding) {
    const Result<> validation =
        Pcre2SearchBackend::validateSingleLinePattern(query.pattern, query.isRegex);
    if (!isOk(validation)) {
        return getError(validation);
    }

    // Always compile the internal Pcre2SearchBackend first:
    // - Validates full PCRE2 regex syntax (returning ErrorCode::InvalidRegex on bad syntax).
    // - Powers Stage 2 extractVisibleSpans(), 4-16 MiB lines, and all Stage 1 fallbacks.
    Result<CompiledSearchPlan> pcre2Res = pcre2Backend_.compile(query);
    if (!isOk(pcre2Res)) {
        return getError(pcre2Res);
    }
    const CompiledSearchPlan pcre2Plan = std::get<CompiledSearchPlan>(pcre2Res);

    auto makeFallbackPlan = [&](FallbackReason reason) -> CompiledSearchPlan {
        CompiledSearchPlan result = pcre2Plan;
        if (result.activeEngine == SearchEngineKind::Pcre2Jit) {
            result.fallback = reason;
        }
        return result;
    };

    impl_.reset();
    usingVectorscan_ = false;

    if (!query.preferVectorscan) {
        plan_ = makeFallbackPlan(FallbackReason::DisabledByUser);
        return plan_;
    }

    if (!isPlatformSupported()) {
        plan_ = makeFallbackPlan(FallbackReason::UnsupportedVectorscanSyntax);
        return plan_;
    }

    // hs_compile_lit() does not support Unicode case folding (HS_FLAG_UTF8/HS_FLAG_UCP are
    // forbidden for literal mode), so route case-insensitive non-ASCII literals to PCRE2.
    if (!query.isRegex && !query.caseSensitive && containsNonAsciiByte(query.pattern)) {
        plan_ = makeFallbackPlan(FallbackReason::UnsupportedVectorscanSyntax);
        return plan_;
    }

    bool mayMatchCr = false;
    if (query.isRegex) {
        if (scanPatternSyntaxForFallback(query.pattern, lineEnding, mayMatchCr) ||
            EmptyMatchChecker(query.pattern).canMatchEmpty()) {
            plan_ = makeFallbackPlan(FallbackReason::UnsupportedVectorscanSyntax);
            return plan_;
        }
    }

    hs_database_t* db = nullptr;
    hs_compile_error_t* compileErr = nullptr;
    hs_error_t rc = HS_SUCCESS;

    if (query.isRegex) {
        // Never set HS_FLAG_SINGLEMATCH: we scan multi-line blocks with stop-and-resume per line.
        unsigned int flags = HS_FLAG_MULTILINE | HS_FLAG_UTF8 | HS_FLAG_UCP;
        if (!query.caseSensitive) {
            flags |= HS_FLAG_CASELESS;
        }
        rc = hs_compile(query.pattern.c_str(), flags, HS_MODE_BLOCK, nullptr, &db, &compileErr);
    } else {
        // Literal mode passes ONLY {0} or {HS_FLAG_CASELESS} (never MULTILINE/UTF8/UCP).
        const unsigned int flags = query.caseSensitive ? 0U : HS_FLAG_CASELESS;
        rc = hs_compile_lit(query.pattern.data(), flags, query.pattern.size(), HS_MODE_BLOCK,
                            nullptr, &db, &compileErr);
    }

    if (compileErr != nullptr) {
        hs_free_compile_error(compileErr);
    }

    if (rc != HS_SUCCESS || db == nullptr) {
        if (db != nullptr) {
            hs_free_database(db);
        }
        plan_ = makeFallbackPlan(FallbackReason::UnsupportedVectorscanSyntax);
        return plan_;
    }

    hs_scratch_t* protoScratch = nullptr;
    const hs_error_t scratchRc = hs_alloc_scratch(db, &protoScratch);
    if (scratchRc != HS_SUCCESS || protoScratch == nullptr) {
        if (protoScratch != nullptr) {
            hs_free_scratch(protoScratch);
        }
        hs_free_database(db);
        return makeError(ErrorCode::IoError, "Failed to allocate Vectorscan scratch space.");
    }

    auto newImpl = std::make_unique<Impl>();
    newImpl->db = db;
    newImpl->protoScratch = protoScratch;
    newImpl->dbId = gNextDatabaseId.fetch_add(1U, std::memory_order_relaxed);
    newImpl->lineEnding = lineEnding;
    newImpl->patternMayMatchCr = mayMatchCr;

    impl_ = std::move(newImpl);
    usingVectorscan_ = true;
    plan_ = CompiledSearchPlan{SearchEngineKind::VectorscanSimd, FallbackReason::None};
    return plan_;
}

Result<>
VectorscanSearchBackend::scanValidatedUtf8Block(std::string_view utf8Block, LineNumber firstLine,
                                                const std::vector<std::uint32_t>& lineStarts,
                                                MatchSinkFn sink) const {
    if (!isCompiled()) {
        return makeError(ErrorCode::InvalidRegex, "Search backend is not compiled.");
    }
    if (!usingVectorscan_ || impl_ == nullptr || impl_->db == nullptr) {
        return pcre2Backend_.scanValidatedUtf8Block(utf8Block, firstLine, lineStarts,
                                                    std::move(sink));
    }
    if (lineStarts.empty()) {
        return std::monostate{};
    }
    if (!validateLineStarts(utf8Block, lineStarts)) {
        return makeError(ErrorCode::InvalidInput, "Invalid lineStarts offset in scanBlock.");
    }

    std::string_view activeBlock = utf8Block;
    const std::vector<std::uint32_t>* activeStarts = &lineStarts;

    thread_local std::string crStrippedBlock;
    thread_local std::vector<std::uint32_t> crStrippedStarts;
    if (impl_->lineEnding != LineEndingMode::Lf && impl_->patternMayMatchCr) {
        stripSingleTrailingCrPerLine(utf8Block, lineStarts, crStrippedBlock, crStrippedStarts);
        activeBlock = crStrippedBlock;
        activeStarts = &crStrippedStarts;
    }

    hs_scratch_t* scratch = acquireThreadScratch(impl_->dbId, impl_->protoScratch);
    if (scratch == nullptr) {
        return makeError(ErrorCode::IoError, "Failed to clone thread-local Vectorscan scratch.");
    }

    ScanCallbackContext ctx;
    ctx.lineStarts = activeStarts;
    ctx.blockSize = activeBlock.size();
    ctx.firstLine = firstLine;
    ctx.resumeOffset = static_cast<std::size_t>((*activeStarts)[0]);
    ctx.lineIdx = 0U;
    ctx.sink = &sink;

    while (ctx.resumeOffset < activeBlock.size() && ctx.lineIdx < activeStarts->size()) {
        const std::size_t remaining = activeBlock.size() - ctx.resumeOffset;
        if (remaining > static_cast<std::size_t>(std::numeric_limits<unsigned int>::max())) {
            return makeError(ErrorCode::InvalidInput,
                             "Block exceeds Vectorscan 32-bit scan length limit.");
        }
        ctx.matchedInCall = false;
        ctx.nextResumeOffset = activeBlock.size();

        const hs_error_t rc =
            hs_scan(impl_->db, activeBlock.data() + ctx.resumeOffset,
                    static_cast<unsigned int>(remaining), 0U, scratch, &onVectorscanMatch, &ctx);
        if (rc == HS_SUCCESS) {
            break;
        }
        if (rc == HS_SCAN_TERMINATED) {
            if (!ctx.matchedInCall || ctx.nextResumeOffset <= ctx.resumeOffset) {
                break;
            }
            ctx.resumeOffset = ctx.nextResumeOffset;
            continue;
        }
        return makeError(ErrorCode::IoError,
                         "Vectorscan hs_scan failed with error " + std::to_string(rc));
    }

    return std::monostate{};
}

Result<> VectorscanSearchBackend::scanBlock(std::string_view utf8Block, LineNumber firstLine,
                                            const std::vector<std::uint32_t>& lineStarts,
                                            MatchSinkFn sink) const {
    if (!isCompiled()) {
        return makeError(ErrorCode::InvalidRegex, "Search backend is not compiled.");
    }
    if (lineStarts.empty()) {
        return std::monostate{};
    }
    if (!validateLineStarts(utf8Block, lineStarts)) {
        return makeError(ErrorCode::InvalidInput, "Invalid lineStarts offset in scanBlock.");
    }

    if (Pcre2SearchBackend::isValidUtf8(utf8Block)) {
        return scanValidatedUtf8Block(utf8Block, firstLine, lineStarts, std::move(sink));
    }

    // HS_FLAG_UTF8 has undefined behavior on invalid UTF-8 bytes; sanitize to U+FFFD per line
    // while keeping lineStarts aligned (also ensures parity when PCRE2 fallback is active).
    thread_local std::string sanitizedBlock;
    thread_local std::vector<std::uint32_t> sanitizedStarts;
    sanitizedBlock.clear();
    sanitizedBlock.reserve(utf8Block.size() + 16U);
    sanitizedStarts.clear();
    sanitizedStarts.reserve(lineStarts.size());

    const std::size_t lineCount = lineStarts.size();
    for (std::size_t i = 0U; i < lineCount; ++i) {
        const std::size_t start = lineStarts[i];
        const std::size_t end = (i + 1U < lineCount) ? lineStarts[i + 1U] : utf8Block.size();
        sanitizedStarts.push_back(static_cast<std::uint32_t>(sanitizedBlock.size()));
        sanitizeLineUtf8(utf8Block.substr(start, end - start), sanitizedBlock);
    }

    return scanValidatedUtf8Block(sanitizedBlock, firstLine, sanitizedStarts, std::move(sink));
}

Result<> VectorscanSearchBackend::extractVisibleSpans(std::string_view lineUtf8,
                                                      std::vector<HighlightSpan>& out) const {
    return pcre2Backend_.extractVisibleSpans(lineUtf8, out);
}

} // namespace qlogg::core
