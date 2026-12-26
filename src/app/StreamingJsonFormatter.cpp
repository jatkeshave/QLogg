// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "StreamingJsonFormatter.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace qlogg::app {

namespace {

constexpr std::size_t kFlushThresholdBytes = 64U * 1024U;

[[nodiscard]] constexpr unsigned char byteAt(std::string_view text, std::size_t pos) noexcept {
    return static_cast<unsigned char>(text[pos]);
}

// Returns the length of the valid UTF-8 sequence starting at pos, or 0 when it is invalid.
[[nodiscard]] std::size_t utf8SequenceLength(std::string_view text, std::size_t pos) noexcept {
    const unsigned char lead = byteAt(text, pos);
    if (lead < 0x80U) {
        return 1;
    }
    std::size_t length = 0;
    unsigned char low = 0x80U;
    unsigned char high = 0xBFU;
    if (lead >= 0xC2U && lead <= 0xDFU) {
        length = 2;
    } else if (lead == 0xE0U) {
        length = 3;
        low = 0xA0U;
    } else if ((lead >= 0xE1U && lead <= 0xECU) || lead == 0xEEU || lead == 0xEFU) {
        length = 3;
    } else if (lead == 0xEDU) {
        length = 3;
        high = 0x9FU;
    } else if (lead == 0xF0U) {
        length = 4;
        low = 0x90U;
    } else if (lead >= 0xF1U && lead <= 0xF3U) {
        length = 4;
    } else if (lead == 0xF4U) {
        length = 4;
        high = 0x8FU;
    } else {
        return 0;
    }
    if (length > text.size() - pos) {
        return 0;
    }
    const unsigned char second = byteAt(text, pos + 1);
    if (second < low || second > high) {
        return 0;
    }
    for (std::size_t i = 2; i < length; ++i) {
        if ((byteAt(text, pos + i) & 0xC0U) != 0x80U) {
            return 0;
        }
    }
    return length;
}

[[nodiscard]] int hexValue(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

// Parses 4 hex digits at pos; returns -1 when missing or invalid.
[[nodiscard]] int parseHex4(std::string_view text, std::size_t pos) noexcept {
    if (pos > text.size() || text.size() - pos < 4) {
        return -1;
    }
    int value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const int digit = hexValue(text[pos + i]);
        if (digit < 0) {
            return -1;
        }
        value = (value << 4) | digit;
    }
    return value;
}

[[nodiscard]] constexpr bool isJsonWhitespace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

[[nodiscard]] constexpr bool isDigit(char c) noexcept {
    return c >= '0' && c <= '9';
}

class JsonPrettyPrinter {
public:
    JsonPrettyPrinter(std::string_view input, BoundedBufferDevice& device,
                      std::stop_token stopToken)
        : m_in(input), m_device(device), m_stop(std::move(stopToken)) {}

    bool run(std::string& error);

private:
    enum class Container : std::uint8_t { Array, Object };
    enum class State : std::uint8_t {
        Value,      // any value expected
        ValueOrEnd, // just after '['
        KeyOrEnd,   // just after '{'
        Key,        // after ',' inside an object
        Colon,      // after an object key
        CommaOrEnd, // after a value inside a container
        Done,       // top-level value complete
    };

    bool fail(std::string_view message) {
        m_error.assign(message);
        m_error += " at byte ";
        m_error += std::to_string(m_pos);
        return false;
    }

    bool failOutputCap() {
        m_error = "Output exceeds 16 MiB limit";
        return false;
    }

    bool pollStop() {
        if (m_pos < m_nextStopCheck) {
            return true;
        }
        m_nextStopCheck = m_pos + StreamingJsonFormatter::kStopCheckIntervalBytes;
        if (m_stop.stop_requested()) {
            m_error = "Cancelled";
            return false;
        }
        return true;
    }

    bool skipWhitespace() {
        while (m_pos < m_in.size() && isJsonWhitespace(m_in[m_pos])) {
            ++m_pos;
            if (!pollStop()) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] State afterValue() const noexcept {
        return m_stack.empty() ? State::Done : State::CommaOrEnd;
    }

    bool flush() {
        if (m_buffer.empty()) {
            return true;
        }
        const auto length = static_cast<qint64>(m_buffer.size());
        if (m_device.write(m_buffer.data(), length) != length) {
            return failOutputCap();
        }
        m_buffer.clear();
        return true;
    }

    bool put(std::string_view piece) {
        if (piece.size() >= kFlushThresholdBytes) {
            if (!flush()) {
                return false;
            }
            const auto length = static_cast<qint64>(piece.size());
            if (m_device.write(piece.data(), length) != length) {
                return failOutputCap();
            }
            return true;
        }
        m_buffer.append(piece);
        if (m_buffer.size() >= kFlushThresholdBytes) {
            return flush();
        }
        return true;
    }

    bool putChar(char c) {
        return put(std::string_view(&c, 1));
    }

    bool putNewlineIndent() {
        m_buffer.push_back('\n');
        m_buffer.append(m_stack.size() * StreamingJsonFormatter::kIndentWidth, ' ');
        if (m_buffer.size() >= kFlushThresholdBytes) {
            return flush();
        }
        return true;
    }

    bool openContainer(char c) {
        if (m_stack.size() >= StreamingJsonFormatter::kMaxDepth) {
            return fail("Nesting depth exceeds 512");
        }
        m_stack.push_back(c == '{' ? Container::Object : Container::Array);
        ++m_pos;
        return putChar(c);
    }

    bool parseScalar();
    bool parseString();
    bool parseNumber();
    bool parseLiteral();

    std::string_view m_in;
    BoundedBufferDevice& m_device;
    std::stop_token m_stop;
    std::size_t m_pos = 0;
    std::size_t m_nextStopCheck = 0;
    std::vector<Container> m_stack;
    std::string m_buffer;
    std::string m_error;
};

bool JsonPrettyPrinter::run(std::string& error) {
    m_buffer.reserve(kFlushThresholdBytes + 2048U);
    // RFC 8259 section 8.1: parsers may ignore a leading UTF-8 byte order mark.
    if (m_in.size() >= 3 && byteAt(m_in, 0) == 0xEFU && byteAt(m_in, 1) == 0xBBU &&
        byteAt(m_in, 2) == 0xBFU) {
        m_pos = 3;
    }
    if (!skipWhitespace()) {
        error = std::move(m_error);
        return false;
    }
    if (m_pos >= m_in.size()) {
        fail("Empty input");
        error = std::move(m_error);
        return false;
    }

    State state = State::Value;
    bool ok = true;
    while (ok) {
        if (!pollStop() || !skipWhitespace()) {
            ok = false;
            break;
        }
        if (state == State::Done) {
            if (m_pos != m_in.size()) {
                ok = fail("Unexpected trailing data");
            }
            break;
        }
        if (m_pos >= m_in.size()) {
            ok = fail("Unexpected end of input");
            break;
        }
        const char c = m_in[m_pos];
        switch (state) {
        case State::ValueOrEnd:
            if (c == ']') {
                m_stack.pop_back();
                ++m_pos;
                ok = putChar(']');
                state = afterValue();
                break;
            }
            ok = putNewlineIndent();
            state = State::Value;
            [[fallthrough]];
        case State::Value:
            if (!ok) {
                break;
            }
            if (c == '{' || c == '[') {
                ok = openContainer(c);
                state = c == '{' ? State::KeyOrEnd : State::ValueOrEnd;
            } else {
                ok = parseScalar();
                state = afterValue();
            }
            break;
        case State::KeyOrEnd:
            if (c == '}') {
                m_stack.pop_back();
                ++m_pos;
                ok = putChar('}');
                state = afterValue();
                break;
            }
            ok = putNewlineIndent();
            state = State::Key;
            [[fallthrough]];
        case State::Key:
            if (!ok) {
                break;
            }
            if (c != '"') {
                ok = fail("Expected string object key");
                break;
            }
            ok = parseString() && put(": ");
            state = State::Colon;
            break;
        case State::Colon:
            if (c != ':') {
                ok = fail("Expected ':' after object key");
                break;
            }
            ++m_pos;
            state = State::Value;
            break;
        case State::CommaOrEnd: {
            const Container top = m_stack.back();
            if (c == ',') {
                ++m_pos;
                ok = putChar(',') && putNewlineIndent();
                state = top == Container::Object ? State::Key : State::Value;
            } else if ((c == ']' && top == Container::Array) ||
                       (c == '}' && top == Container::Object)) {
                m_stack.pop_back();
                ++m_pos;
                ok = putNewlineIndent() && putChar(c);
                state = afterValue();
            } else {
                ok = fail(top == Container::Object ? "Expected ',' or '}'" : "Expected ',' or ']'");
            }
            break;
        }
        case State::Done:
            break;
        }
    }

    if (ok) {
        ok = flush();
    }
    if (!ok) {
        error = std::move(m_error);
    }
    return ok;
}

bool JsonPrettyPrinter::parseScalar() {
    const char c = m_in[m_pos];
    if (c == '"') {
        return parseString();
    }
    if (c == '-' || isDigit(c)) {
        return parseNumber();
    }
    if (c == 't' || c == 'f' || c == 'n') {
        return parseLiteral();
    }
    if (byteAt(m_in, m_pos) >= 0x80U && utf8SequenceLength(m_in, m_pos) == 0) {
        return fail("Invalid UTF-8");
    }
    return fail("Unexpected character");
}

bool JsonPrettyPrinter::parseString() {
    const std::size_t start = m_pos;
    ++m_pos; // opening quote
    for (;;) {
        if (!pollStop()) {
            return false;
        }
        if (m_pos >= m_in.size()) {
            return fail("Unterminated string");
        }
        const unsigned char c = byteAt(m_in, m_pos);
        if (c == '"') {
            ++m_pos;
            break;
        }
        if (c < 0x20U) {
            return fail("Control character in string");
        }
        if (c == '\\') {
            if (m_pos + 1 >= m_in.size()) {
                return fail("Unterminated string");
            }
            switch (m_in[m_pos + 1]) {
            case '"':
            case '\\':
            case '/':
            case 'b':
            case 'f':
            case 'n':
            case 'r':
            case 't':
                m_pos += 2;
                break;
            case 'u': {
                const int unit = parseHex4(m_in, m_pos + 2);
                if (unit < 0) {
                    return fail("Invalid \\u escape");
                }
                if (unit >= 0xD800 && unit <= 0xDBFF) {
                    const std::size_t next = m_pos + 6;
                    const bool hasLow =
                        next + 1 < m_in.size() && m_in[next] == '\\' && m_in[next + 1] == 'u';
                    const int low = hasLow ? parseHex4(m_in, next + 2) : -1;
                    if (low < 0xDC00 || low > 0xDFFF) {
                        return fail("Lone high surrogate");
                    }
                    m_pos += 12;
                } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
                    return fail("Lone low surrogate");
                } else {
                    m_pos += 6;
                }
                break;
            }
            default:
                return fail("Invalid escape sequence");
            }
            continue;
        }
        if (c < 0x80U) {
            ++m_pos;
            continue;
        }
        const std::size_t length = utf8SequenceLength(m_in, m_pos);
        if (length == 0) {
            return fail("Invalid UTF-8");
        }
        m_pos += length;
    }
    return put(m_in.substr(start, m_pos - start));
}

bool JsonPrettyPrinter::parseNumber() {
    const std::size_t start = m_pos;
    const auto digitAt = [this](std::size_t pos) noexcept {
        return pos < m_in.size() && isDigit(m_in[pos]);
    };
    if (m_in[m_pos] == '-') {
        ++m_pos;
    }
    if (m_pos < m_in.size() && m_in[m_pos] == '0') {
        ++m_pos;
    } else if (digitAt(m_pos)) {
        while (digitAt(m_pos)) {
            ++m_pos;
            if (!pollStop()) {
                return false;
            }
        }
    } else {
        return fail("Invalid number");
    }
    if (m_pos < m_in.size() && m_in[m_pos] == '.') {
        ++m_pos;
        if (!digitAt(m_pos)) {
            return fail("Invalid number fraction");
        }
        while (digitAt(m_pos)) {
            ++m_pos;
            if (!pollStop()) {
                return false;
            }
        }
    }
    if (m_pos < m_in.size() && (m_in[m_pos] == 'e' || m_in[m_pos] == 'E')) {
        ++m_pos;
        if (m_pos < m_in.size() && (m_in[m_pos] == '+' || m_in[m_pos] == '-')) {
            ++m_pos;
        }
        if (!digitAt(m_pos)) {
            return fail("Invalid number exponent");
        }
        while (digitAt(m_pos)) {
            ++m_pos;
            if (!pollStop()) {
                return false;
            }
        }
    }
    return put(m_in.substr(start, m_pos - start));
}

bool JsonPrettyPrinter::parseLiteral() {
    const std::string_view rest = m_in.substr(m_pos);
    for (const std::string_view literal :
         {std::string_view("true"), std::string_view("false"), std::string_view("null")}) {
        if (rest.starts_with(literal)) {
            m_pos += literal.size();
            return put(literal);
        }
    }
    return fail("Invalid literal");
}

} // namespace

BoundedBufferDevice::BoundedBufferDevice(std::string& sink, std::size_t capBytes, QObject* parent)
    : QIODevice(parent), m_sink(&sink), m_capBytes(capBytes) {
    QIODevice::open(QIODevice::WriteOnly | QIODevice::Unbuffered);
}

BoundedBufferDevice::~BoundedBufferDevice() = default;

bool BoundedBufferDevice::isSequential() const {
    return true;
}

qint64 BoundedBufferDevice::readData(char* data, qint64 maxSize) {
    Q_UNUSED(data);
    Q_UNUSED(maxSize);
    return -1;
}

qint64 BoundedBufferDevice::writeData(const char* data, qint64 len) {
    if (len < 0) {
        return -1;
    }
    const auto length = static_cast<std::size_t>(len);
    if (m_capExceeded || length > m_capBytes || m_sink->size() > m_capBytes - length) {
        m_capExceeded = true;
        setErrorString(QStringLiteral("Output exceeds size limit"));
        return -1;
    }
    m_sink->append(data, length);
    return len;
}

bool StreamingJsonFormatter::format(std::string_view input, std::string& out, std::string& error,
                                    std::stop_token stopToken) {
    out.clear();
    error.clear();
    bool ok = false;
    {
        BoundedBufferDevice device(out, kMaxOutputBytes);
        ok = formatTo(input, device, error, std::move(stopToken));
    }
    if (!ok) {
        out.clear();
    }
    return ok;
}

bool StreamingJsonFormatter::formatTo(std::string_view input, BoundedBufferDevice& device,
                                      std::string& error, std::stop_token stopToken) {
    JsonPrettyPrinter printer(input, device, std::move(stopToken));
    return printer.run(error);
}

bool StreamingJsonFormatter::isValidUtf8(std::string_view text) noexcept {
    std::size_t pos = 0;
    while (pos < text.size()) {
        if (byteAt(text, pos) < 0x80U) {
            ++pos;
            continue;
        }
        const std::size_t length = utf8SequenceLength(text, pos);
        if (length == 0) {
            return false;
        }
        pos += length;
    }
    return true;
}

} // namespace qlogg::app
