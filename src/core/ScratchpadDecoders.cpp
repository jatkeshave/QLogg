// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/ScratchpadDecoders.h"

#define ZLIB_CONST
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <limits>
#include <numeric>
#include <vector>

namespace qlogg::core {
namespace {

constexpr std::size_t kStopCheckStrideBytes = 4096U;
constexpr std::size_t kInflateChunkBytes = 64U * 1024U;

[[nodiscard]] Error capExceededError() {
    return makeError(ErrorCode::StageCapExceeded,
                     "Decoder output exceeds the 16 MiB per-stage cap.");
}

[[nodiscard]] Error cancelledError() {
    return makeError(ErrorCode::Cancelled, "Decoder stage cancelled.");
}

// Streaming output buffer enforcing kMaxScratchpadStageBytes on every write.
class BoundedWriter {
public:
    explicit BoundedWriter(std::size_t reserveHint = 0U) {
        out_.reserve(std::min(reserveHint, kMaxScratchpadStageBytes));
    }

    [[nodiscard]] bool push(char ch) {
        if (out_.size() >= kMaxScratchpadStageBytes) {
            return false;
        }
        out_.push_back(ch);
        return true;
    }

    [[nodiscard]] bool append(std::string_view data) {
        if (data.size() > kMaxScratchpadStageBytes - out_.size()) {
            return false;
        }
        out_.append(data);
        return true;
    }

    [[nodiscard]] std::size_t size() const noexcept {
        return out_.size();
    }

    void clear() noexcept {
        out_.clear();
    }

    [[nodiscard]] std::string take() noexcept {
        return std::move(out_);
    }

private:
    std::string out_;
};

[[nodiscard]] bool isAsciiSpace(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' || ch == '\v';
}

[[nodiscard]] bool isDigit(char ch) noexcept {
    return ch >= '0' && ch <= '9';
}

[[nodiscard]] int hexValue(char ch) noexcept {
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

[[nodiscard]] std::string_view trimAscii(std::string_view text) noexcept {
    while (!text.empty() && isAsciiSpace(text.front())) {
        text.remove_prefix(1U);
    }
    while (!text.empty() && isAsciiSpace(text.back())) {
        text.remove_suffix(1U);
    }
    return text;
}

[[nodiscard]] bool shouldStop(const std::stop_token& stopToken, std::size_t index) noexcept {
    return (index % kStopCheckStrideBytes) == 0U && stopToken.stop_requested();
}

[[nodiscard]] int base64Value(char ch) noexcept {
    if (ch >= 'A' && ch <= 'Z') {
        return ch - 'A';
    }
    if (ch >= 'a' && ch <= 'z') {
        return 26 + (ch - 'a');
    }
    if (ch >= '0' && ch <= '9') {
        return 52 + (ch - '0');
    }
    if (ch == '+' || ch == '-') {
        return 62;
    }
    if (ch == '/' || ch == '_') {
        return 63;
    }
    return -1;
}

// Decodes standard or URL-safe Base64 (whitespace-tolerant; optional padding validated).
Result<std::string> decodeBase64(std::string_view input, const std::stop_token& stopToken) {
    BoundedWriter writer((input.size() / 4U) * 3U + 3U);
    std::uint32_t accum = 0U;
    std::size_t bitCount = 0U;
    std::size_t dataChars = 0U;
    std::size_t padChars = 0U;

    for (std::size_t i = 0; i < input.size(); ++i) {
        if (shouldStop(stopToken, i)) {
            return cancelledError();
        }
        const char ch = input[i];
        if (isAsciiSpace(ch)) {
            continue;
        }
        if (ch == '=') {
            ++padChars;
            if (padChars > 2U) {
                return makeError(ErrorCode::DecodeError, "Base64 input has excess '=' padding.");
            }
            continue;
        }
        if (padChars > 0U) {
            return makeError(ErrorCode::DecodeError,
                             "Base64 input has data characters after '=' padding.");
        }
        const int value = base64Value(ch);
        if (value < 0) {
            return makeError(ErrorCode::DecodeError,
                             "Base64 input contains an invalid character at offset " +
                                 std::to_string(i) + ".");
        }
        ++dataChars;
        accum = ((accum << 6U) | static_cast<std::uint32_t>(value)) & 0xFFFFFFU;
        bitCount += 6U;
        if (bitCount >= 8U) {
            bitCount -= 8U;
            if (!writer.push(static_cast<char>((accum >> bitCount) & 0xFFU))) {
                return capExceededError();
            }
        }
    }

    const std::size_t remainder = dataChars % 4U;
    if (remainder == 1U) {
        return makeError(ErrorCode::DecodeError, "Base64 input has an invalid length.");
    }
    if (padChars > 0U) {
        if (remainder == 0U || (remainder + padChars) != 4U) {
            return makeError(ErrorCode::DecodeError, "Base64 input has invalid '=' padding.");
        }
    }
    return writer.take();
}

Result<std::string> decodeUrl(std::string_view input, const std::stop_token& stopToken) {
    BoundedWriter writer(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (shouldStop(stopToken, i)) {
            return cancelledError();
        }
        const char ch = input[i];
        char outCh = ch;
        if (ch == '+') {
            outCh = ' ';
        } else if (ch == '%') {
            if (i + 2U >= input.size()) {
                return makeError(ErrorCode::DecodeError,
                                 "URL input has a truncated '%' escape at offset " +
                                     std::to_string(i) + ".");
            }
            const int hi = hexValue(input[i + 1U]);
            const int lo = hexValue(input[i + 2U]);
            if (hi < 0 || lo < 0) {
                return makeError(ErrorCode::DecodeError,
                                 "URL input has an invalid '%XX' escape at offset " +
                                     std::to_string(i) + ".");
            }
            outCh = static_cast<char>((hi << 4) | lo);
            i += 2U;
        }
        if (!writer.push(outCh)) {
            return capExceededError();
        }
    }
    return writer.take();
}

Result<std::string> decodeHex(std::string_view input, const std::stop_token& stopToken) {
    BoundedWriter writer(input.size() / 2U);
    bool atTokenStart = true;
    bool prefixNeedsDigits = false;
    int pendingNybble = -1;
    std::size_t i = 0;
    while (i < input.size()) {
        if (shouldStop(stopToken, i)) {
            return cancelledError();
        }
        const char ch = input[i];
        if (isAsciiSpace(ch) || ch == ':') {
            if (pendingNybble >= 0) {
                return makeError(ErrorCode::DecodeError,
                                 "Hex input has an odd nybble before a separator.");
            }
            if (prefixNeedsDigits) {
                return makeError(ErrorCode::DecodeError,
                                 "Hex input has a '0x' prefix without hex digits.");
            }
            atTokenStart = true;
            ++i;
            continue;
        }
        if (atTokenStart && ch == '0' && i + 1U < input.size() &&
            (input[i + 1U] == 'x' || input[i + 1U] == 'X')) {
            i += 2U;
            atTokenStart = false;
            prefixNeedsDigits = true;
            continue;
        }
        atTokenStart = false;
        prefixNeedsDigits = false;
        const int value = hexValue(ch);
        if (value < 0) {
            return makeError(ErrorCode::DecodeError,
                             "Hex input contains an invalid character at offset " +
                                 std::to_string(i) + ".");
        }
        if (pendingNybble < 0) {
            pendingNybble = value;
        } else {
            if (!writer.push(static_cast<char>((pendingNybble << 4) | value))) {
                return capExceededError();
            }
            pendingNybble = -1;
        }
        ++i;
    }
    if (pendingNybble >= 0) {
        return makeError(ErrorCode::DecodeError, "Hex input has an odd number of nybbles.");
    }
    if (prefixNeedsDigits) {
        return makeError(ErrorCode::DecodeError, "Hex input has a '0x' prefix without hex digits.");
    }
    return writer.take();
}

[[nodiscard]] bool isBase64UrlSegment(std::string_view segment) noexcept {
    return std::all_of(segment.begin(), segment.end(), [](char ch) {
        return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || isDigit(ch) || ch == '-' ||
               ch == '_' || ch == '=';
    });
}

struct JwtParts {
    std::string_view header;
    std::string_view payload;
    std::string_view signature;
    bool hasSignature = false;
};

[[nodiscard]] std::optional<JwtParts> splitJwt(std::string_view token) noexcept {
    token = trimAscii(token);
    constexpr std::string_view kBearer = "Bearer ";
    if (token.size() > kBearer.size() && token.substr(0, kBearer.size()) == kBearer) {
        token = trimAscii(token.substr(kBearer.size()));
    }
    const std::size_t dot1 = token.find('.');
    if (dot1 == std::string_view::npos || dot1 == 0U) {
        return std::nullopt;
    }
    JwtParts parts;
    parts.header = token.substr(0, dot1);
    const std::string_view rest = token.substr(dot1 + 1U);
    const std::size_t dot2 = rest.find('.');
    if (dot2 == std::string_view::npos) {
        parts.payload = rest;
    } else {
        parts.payload = rest.substr(0, dot2);
        parts.signature = rest.substr(dot2 + 1U);
        parts.hasSignature = true;
        if (parts.signature.find('.') != std::string_view::npos) {
            return std::nullopt;
        }
    }
    if (parts.payload.empty() || !isBase64UrlSegment(parts.header) ||
        !isBase64UrlSegment(parts.payload) || !isBase64UrlSegment(parts.signature)) {
        return std::nullopt;
    }
    return parts;
}

Result<std::string> decodeJwt(std::string_view input, const std::stop_token& stopToken) {
    const std::optional<JwtParts> parts = splitJwt(input);
    if (!parts.has_value()) {
        return makeError(ErrorCode::DecodeError,
                         "Input is not a 2- or 3-part Base64URL JWT (header.payload[.signature]).");
    }
    Result<std::string> header = decodeBase64(parts->header, stopToken);
    if (!isOk(header)) {
        return makeError(ErrorCode::DecodeError,
                         "JWT header is not valid Base64URL: " + getError(header).message);
    }
    const std::string& headerText = std::get<std::string>(header);
    if (trimAscii(headerText).empty() || trimAscii(headerText).front() != '{') {
        return makeError(ErrorCode::DecodeError, "JWT header does not decode to a JSON object.");
    }
    Result<std::string> payload = decodeBase64(parts->payload, stopToken);
    if (!isOk(payload)) {
        return makeError(ErrorCode::DecodeError,
                         "JWT payload is not valid Base64URL: " + getError(payload).message);
    }

    BoundedWriter writer;
    if (!writer.append("HEADER:\n") || !writer.append(headerText) ||
        !writer.append("\nPAYLOAD:\n") || !writer.append(std::get<std::string>(payload))) {
        return capExceededError();
    }
    if (parts->hasSignature) {
        if (!writer.append("\nSIGNATURE (UNVERIFIED):\n") || !writer.append(parts->signature)) {
            return capExceededError();
        }
    }
    return writer.take();
}

[[nodiscard]] bool appendUtf8CodePoint(BoundedWriter& writer, std::uint32_t cp) {
    std::array<char, 4> buf{};
    std::size_t len = 0U;
    if (cp < 0x80U) {
        buf[0] = static_cast<char>(cp);
        len = 1U;
    } else if (cp < 0x800U) {
        buf[0] = static_cast<char>(0xC0U | (cp >> 6U));
        buf[1] = static_cast<char>(0x80U | (cp & 0x3FU));
        len = 2U;
    } else if (cp < 0x10000U) {
        buf[0] = static_cast<char>(0xE0U | (cp >> 12U));
        buf[1] = static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU));
        buf[2] = static_cast<char>(0x80U | (cp & 0x3FU));
        len = 3U;
    } else {
        buf[0] = static_cast<char>(0xF0U | (cp >> 18U));
        buf[1] = static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU));
        buf[2] = static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU));
        buf[3] = static_cast<char>(0x80U | (cp & 0x3FU));
        len = 4U;
    }
    return writer.append(std::string_view(buf.data(), len));
}

[[nodiscard]] bool isValidUnicodeScalar(std::uint64_t cp) noexcept {
    return cp > 0U && cp <= 0x10FFFFU && (cp < 0xD800U || cp > 0xDFFFU);
}

// Parses the numeric body of "&#N;" or "&#xH;" (without '&#' and ';').
[[nodiscard]] std::optional<std::uint32_t> parseNumericEntity(std::string_view body) noexcept {
    if (body.empty()) {
        return std::nullopt;
    }
    std::uint64_t value = 0U;
    if (body.front() == 'x' || body.front() == 'X') {
        body.remove_prefix(1U);
        if (body.empty() || body.size() > 8U) {
            return std::nullopt;
        }
        for (const char ch : body) {
            const int v = hexValue(ch);
            if (v < 0) {
                return std::nullopt;
            }
            value = (value << 4U) | static_cast<std::uint64_t>(v);
        }
    } else {
        if (body.size() > 10U) {
            return std::nullopt;
        }
        for (const char ch : body) {
            if (!isDigit(ch)) {
                return std::nullopt;
            }
            value = (value * 10U) + static_cast<std::uint64_t>(ch - '0');
        }
    }
    if (!isValidUnicodeScalar(value)) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(value);
}

struct NamedEntity {
    std::string_view name;
    std::string_view replacement;
};

constexpr std::array<NamedEntity, 6> kNamedEntities = {{
    {"amp", "&"},
    {"lt", "<"},
    {"gt", ">"},
    {"quot", "\""},
    {"apos", "'"},
    {"nbsp", "\xC2\xA0"},
}};

constexpr std::size_t kMaxEntityBodyChars = 12U;

Result<std::string> decodeHtmlEntities(std::string_view input, const std::stop_token& stopToken) {
    BoundedWriter writer(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        if (shouldStop(stopToken, i)) {
            return cancelledError();
        }
        const char ch = input[i];
        if (ch != '&') {
            if (!writer.push(ch)) {
                return capExceededError();
            }
            ++i;
            continue;
        }
        const std::size_t limit = std::min(input.size(), i + 2U + kMaxEntityBodyChars);
        const std::size_t semi = input.substr(0, limit).find(';', i + 1U);
        if (semi != std::string_view::npos) {
            bool decoded = false;
            const std::string_view body = input.substr(i + 1U, semi - i - 1U);
            if (!body.empty() && body.front() == '#') {
                const std::optional<std::uint32_t> cp = parseNumericEntity(body.substr(1U));
                if (cp.has_value()) {
                    if (!appendUtf8CodePoint(writer, *cp)) {
                        return capExceededError();
                    }
                    decoded = true;
                }
            } else {
                for (const NamedEntity& entity : kNamedEntities) {
                    if (body == entity.name) {
                        if (!writer.append(entity.replacement)) {
                            return capExceededError();
                        }
                        decoded = true;
                        break;
                    }
                }
            }
            if (decoded) {
                i = semi + 1U;
                continue;
            }
        }
        if (!writer.push(ch)) {
            return capExceededError();
        }
        ++i;
    }
    return writer.take();
}

[[nodiscard]] std::string formatTwoDigits(int value) {
    std::array<char, 8> buf{};
    std::snprintf(buf.data(), buf.size(), "%02d", value);
    return std::string(buf.data());
}

[[nodiscard]] std::string formatDateTime(const std::tm& tmValue) {
    std::array<char, 64> buf{};
    std::snprintf(buf.data(), buf.size(), "%04d-%02d-%02dT%02d:%02d:%02d", tmValue.tm_year + 1900,
                  tmValue.tm_mon + 1, tmValue.tm_mday, tmValue.tm_hour, tmValue.tm_min,
                  tmValue.tm_sec);
    return std::string(buf.data());
}

Result<std::string> formatUnixTimestamp(std::string_view input) {
    const std::string_view digits = trimAscii(input);
    if (digits.empty() || !std::all_of(digits.begin(), digits.end(), isDigit)) {
        return makeError(ErrorCode::DecodeError,
                         "Unix timestamp must contain only 10, 13, 16, or 19 decimal digits.");
    }
    std::size_t fractionDigits = 0U;
    switch (digits.size()) {
    case 10U:
        fractionDigits = 0U;
        break;
    case 13U:
        fractionDigits = 3U;
        break;
    case 16U:
        fractionDigits = 6U;
        break;
    case 19U:
        fractionDigits = 9U;
        break;
    default:
        return makeError(ErrorCode::DecodeError,
                         "Unix timestamp must have 10 (s), 13 (ms), 16 (us), or 19 (ns) digits.");
    }

    const std::string_view secondsPart = digits.substr(0, 10U);
    const std::string_view fractionPart = digits.substr(10U);
    const std::int64_t seconds = std::accumulate(
        secondsPart.begin(), secondsPart.end(), std::int64_t{0},
        [](std::int64_t acc, char ch) { return (acc * 10) + static_cast<std::int64_t>(ch - '0'); });

    const auto timeValue = static_cast<std::time_t>(seconds);
    std::tm utcTm{};
    std::tm localTm{};
    if (::gmtime_r(&timeValue, &utcTm) == nullptr ||
        ::localtime_r(&timeValue, &localTm) == nullptr) {
        return makeError(ErrorCode::DecodeError,
                         "Unix timestamp is out of the representable range.");
    }

    std::string fraction;
    if (fractionDigits > 0U) {
        fraction.reserve(fractionDigits + 1U);
        fraction.push_back('.');
        fraction.append(fractionPart);
    }

    const long offsetSeconds = localTm.tm_gmtoff;
    const char sign = offsetSeconds < 0 ? '-' : '+';
    const long absOffset = offsetSeconds < 0 ? -offsetSeconds : offsetSeconds;
    const int offsetHours = static_cast<int>(absOffset / 3600);
    const int offsetMinutes = static_cast<int>((absOffset % 3600) / 60);

    std::string out = formatDateTime(utcTm);
    out += fraction;
    out += "Z (";
    out += formatDateTime(localTm);
    out += fraction;
    out.push_back(sign);
    out += formatTwoDigits(offsetHours);
    out.push_back(':');
    out += formatTwoDigits(offsetMinutes);
    out.push_back(')');
    return out;
}

enum class InflateOutcome : std::uint8_t {
    Ok,
    DataError,
    Truncated,
    CapExceeded,
    Cancelled,
    InternalError,
};

[[nodiscard]] bool looksLikeGzipMember(std::string_view rest) noexcept {
    return rest.size() >= 2U && static_cast<unsigned char>(rest[0]) == 0x1FU &&
           static_cast<unsigned char>(rest[1]) == 0x8BU;
}

InflateOutcome runInflate(std::string_view input, int windowBits, BoundedWriter& writer,
                          const std::stop_token& stopToken) {
    z_stream strm{};
    if (inflateInit2(&strm, windowBits) != Z_OK) {
        return InflateOutcome::InternalError;
    }
    std::vector<unsigned char> chunk(kInflateChunkBytes);
    std::size_t consumed = 0U;
    InflateOutcome outcome = InflateOutcome::Truncated;
    bool done = false;

    while (!done) {
        if (stopToken.stop_requested()) {
            outcome = InflateOutcome::Cancelled;
            break;
        }
        if (strm.avail_in == 0U && consumed < input.size()) {
            const std::size_t take = std::min<std::size_t>(input.size() - consumed,
                                                           std::numeric_limits<uInt>::max() / 2U);
            strm.next_in = reinterpret_cast<const Bytef*>(input.data() + consumed);
            strm.avail_in = static_cast<uInt>(take);
            consumed += take;
        }
        strm.next_out = chunk.data();
        strm.avail_out = static_cast<uInt>(chunk.size());
        const int rc = inflate(&strm, Z_NO_FLUSH);
        const std::size_t produced = chunk.size() - strm.avail_out;
        if (produced > 0U && !writer.append(std::string_view(
                                 reinterpret_cast<const char*>(chunk.data()), produced))) {
            outcome = InflateOutcome::CapExceeded;
            break;
        }
        switch (rc) {
        case Z_OK:
            break;
        case Z_STREAM_END: {
            const std::size_t remainingIn = strm.avail_in + (input.size() - consumed);
            const std::string_view rest = input.substr(input.size() - remainingIn);
            if (windowBits > 0 && looksLikeGzipMember(rest)) {
                // Concatenated gzip members (RFC 1952 §2.2).
                if (inflateReset(&strm) != Z_OK) {
                    outcome = InflateOutcome::InternalError;
                    done = true;
                }
                break;
            }
            outcome = InflateOutcome::Ok;
            done = true;
            break;
        }
        case Z_BUF_ERROR:
            if (strm.avail_in == 0U && consumed >= input.size() && produced == 0U) {
                outcome = InflateOutcome::Truncated;
                done = true;
            }
            break;
        case Z_NEED_DICT:
        case Z_DATA_ERROR:
            outcome = InflateOutcome::DataError;
            done = true;
            break;
        default:
            outcome = InflateOutcome::InternalError;
            done = true;
            break;
        }
    }
    inflateEnd(&strm);
    return outcome;
}

Result<std::string> inflateGzipZlib(std::string_view input, const std::stop_token& stopToken) {
    if (input.empty()) {
        return makeError(ErrorCode::DecodeError, "Gzip/zlib input is empty.");
    }
    BoundedWriter writer(input.size() * 4U);
    InflateOutcome outcome = runInflate(input, 15 + 32, writer, stopToken);
    if (outcome == InflateOutcome::DataError) {
        writer.clear();
        outcome = runInflate(input, -15, writer, stopToken);
    }
    switch (outcome) {
    case InflateOutcome::Ok:
        return writer.take();
    case InflateOutcome::CapExceeded:
        return capExceededError();
    case InflateOutcome::Cancelled:
        return cancelledError();
    case InflateOutcome::Truncated:
        return makeError(ErrorCode::DecodeError, "Gzip/zlib/deflate stream is truncated.");
    case InflateOutcome::DataError:
        return makeError(ErrorCode::DecodeError,
                         "Input is not a valid gzip, zlib, or raw deflate stream.");
    case InflateOutcome::InternalError:
        break;
    }
    return makeError(ErrorCode::DecodeError, "zlib inflate failed.");
}

// ---- Detection helpers ----------------------------------------------------------------------

[[nodiscard]] bool looksLikeJwt(std::string_view text) noexcept {
    const std::optional<JwtParts> parts = splitJwt(text);
    return parts.has_value() && parts->header.size() >= 3U && parts->header.substr(0, 3U) == "eyJ";
}

[[nodiscard]] bool looksLikeJson(std::string_view text) noexcept {
    if (text.size() < 2U) {
        return false;
    }
    return (text.front() == '{' && text.back() == '}') ||
           (text.front() == '[' && text.back() == ']');
}

[[nodiscard]] bool looksLikeXml(std::string_view text) noexcept {
    return text.size() >= 3U && text.front() == '<' && text.back() == '>' &&
           (std::isalpha(static_cast<unsigned char>(text[1])) != 0 || text[1] == '?' ||
            text[1] == '!' || text[1] == '_');
}

[[nodiscard]] bool looksLikeGzipOrZlib(std::string_view raw) noexcept {
    if (raw.size() < 2U) {
        return false;
    }
    const auto b0 = static_cast<unsigned char>(raw[0]);
    const auto b1 = static_cast<unsigned char>(raw[1]);
    if (b0 == 0x1FU && b1 == 0x8BU) {
        return true;
    }
    const bool zlibHeader = (b0 & 0x0FU) == 0x08U && (b0 >> 4U) <= 7U &&
                            ((static_cast<unsigned>(b0) << 8U) | b1) % 31U == 0U;
    if (!zlibHeader) {
        return false;
    }
    // Avoid flagging printable text such as "x^2" as zlib: require a non-printable byte.
    const std::size_t probe = std::min<std::size_t>(raw.size(), 64U);
    for (std::size_t i = 2; i < probe; ++i) {
        const auto ch = static_cast<unsigned char>(raw[i]);
        if (ch < 0x09U || (ch > 0x0DU && ch < 0x20U) || ch >= 0x7FU) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool looksLikeUnixTimestamp(std::string_view text) noexcept {
    const std::size_t n = text.size();
    return (n == 10U || n == 13U || n == 16U || n == 19U) &&
           std::all_of(text.begin(), text.end(), isDigit);
}

[[nodiscard]] bool looksLikeHex(std::string_view text) noexcept {
    std::size_t nybbles = 0U;
    bool atTokenStart = true;
    std::size_t i = 0;
    while (i < text.size()) {
        const char ch = text[i];
        if (isAsciiSpace(ch) || ch == ':') {
            if (nybbles % 2U != 0U) {
                return false;
            }
            atTokenStart = true;
            ++i;
            continue;
        }
        if (atTokenStart && ch == '0' && i + 1U < text.size() &&
            (text[i + 1U] == 'x' || text[i + 1U] == 'X')) {
            atTokenStart = false;
            i += 2U;
            continue;
        }
        atTokenStart = false;
        if (hexValue(ch) < 0) {
            return false;
        }
        ++nybbles;
        ++i;
    }
    return nybbles >= 4U && nybbles % 2U == 0U;
}

[[nodiscard]] bool looksLikeBase64(std::string_view text) noexcept {
    std::size_t dataChars = 0U;
    std::size_t padChars = 0U;
    for (const char ch : text) {
        if (isAsciiSpace(ch)) {
            continue;
        }
        if (ch == '=') {
            ++padChars;
            continue;
        }
        if (padChars > 0U || base64Value(ch) < 0) {
            return false;
        }
        ++dataChars;
    }
    if (dataChars < 4U || (dataChars < 8U && padChars == 0U) || padChars > 2U) {
        return false;
    }
    const std::size_t remainder = dataChars % 4U;
    if (remainder == 1U) {
        return false;
    }
    return padChars == 0U || (remainder != 0U && remainder + padChars == 4U);
}

[[nodiscard]] bool looksLikeUrlEncoded(std::string_view text) noexcept {
    bool hasEscape = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%') {
            if (i + 2U >= text.size() || hexValue(text[i + 1U]) < 0 || hexValue(text[i + 2U]) < 0) {
                return false;
            }
            hasEscape = true;
            i += 2U;
        }
    }
    return hasEscape;
}

[[nodiscard]] bool looksLikeHtmlEntities(std::string_view text) noexcept {
    std::size_t pos = text.find('&');
    while (pos != std::string_view::npos) {
        const std::size_t semi = text.find(';', pos + 1U);
        if (semi == std::string_view::npos) {
            return false;
        }
        if (semi - pos - 1U <= kMaxEntityBodyChars) {
            const std::string_view body = text.substr(pos + 1U, semi - pos - 1U);
            if (!body.empty() && body.front() == '#' &&
                parseNumericEntity(body.substr(1U)).has_value()) {
                return true;
            }
            if (std::any_of(kNamedEntities.begin(), kNamedEntities.end(),
                            [body](const NamedEntity& entity) { return body == entity.name; })) {
                return true;
            }
        }
        pos = text.find('&', pos + 1U);
    }
    return false;
}

} // namespace

std::string_view decoderStepName(DecoderStepKind kind) noexcept {
    switch (kind) {
    case DecoderStepKind::JsonFormat:
        return "JSON";
    case DecoderStepKind::XmlFormat:
        return "XML";
    case DecoderStepKind::Base64Decode:
        return "Base64";
    case DecoderStepKind::UrlDecode:
        return "URL";
    case DecoderStepKind::HexToUtf8:
        return "Hex/UTF-8";
    case DecoderStepKind::JwtSplit:
        return "JWT";
    case DecoderStepKind::HtmlEntityDecode:
        return "HTML Entities";
    case DecoderStepKind::UnixTimestampFormat:
        return "Unix Timestamp";
    case DecoderStepKind::GzipZlibInflate:
        return "Gzip/Zlib";
    }
    return "Unknown";
}

bool isCoreDecoderStep(DecoderStepKind kind) noexcept {
    return kind != DecoderStepKind::JsonFormat && kind != DecoderStepKind::XmlFormat;
}

Result<std::string> applyTransform(DecoderStepKind kind, std::string_view input,
                                   std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return cancelledError();
    }
    switch (kind) {
    case DecoderStepKind::Base64Decode:
        return decodeBase64(input, stopToken);
    case DecoderStepKind::UrlDecode:
        return decodeUrl(input, stopToken);
    case DecoderStepKind::HexToUtf8:
        return decodeHex(input, stopToken);
    case DecoderStepKind::JwtSplit:
        return decodeJwt(input, stopToken);
    case DecoderStepKind::HtmlEntityDecode:
        return decodeHtmlEntities(input, stopToken);
    case DecoderStepKind::UnixTimestampFormat:
        return formatUnixTimestamp(input);
    case DecoderStepKind::GzipZlibInflate:
        return inflateGzipZlib(input, stopToken);
    case DecoderStepKind::JsonFormat:
    case DecoderStepKind::XmlFormat:
        break;
    }
    return makeError(ErrorCode::UnsupportedFormat,
                     std::string(decoderStepName(kind)) +
                         " formatting is implemented by qlogg_app, not qlogg_core.");
}

std::optional<DecoderStepKind> detectLikelyFormat(std::string_view input) noexcept {
    const std::string_view text = trimAscii(input);
    if (text.empty()) {
        return std::nullopt;
    }
    if (looksLikeJwt(text)) {
        return DecoderStepKind::JwtSplit;
    }
    if (looksLikeJson(text)) {
        return DecoderStepKind::JsonFormat;
    }
    if (looksLikeXml(text)) {
        return DecoderStepKind::XmlFormat;
    }
    if (looksLikeGzipOrZlib(input)) {
        return DecoderStepKind::GzipZlibInflate;
    }
    if (looksLikeUnixTimestamp(text)) {
        return DecoderStepKind::UnixTimestampFormat;
    }
    if (looksLikeHex(text)) {
        return DecoderStepKind::HexToUtf8;
    }
    if (looksLikeBase64(text)) {
        return DecoderStepKind::Base64Decode;
    }
    if (looksLikeUrlEncoded(text)) {
        return DecoderStepKind::UrlDecode;
    }
    if (looksLikeHtmlEntities(text)) {
        return DecoderStepKind::HtmlEntityDecode;
    }
    return std::nullopt;
}

} // namespace qlogg::core
