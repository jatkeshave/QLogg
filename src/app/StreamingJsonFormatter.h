// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QIODevice>
#include <QObject>

#include <cstddef>
#include <stop_token>
#include <string>
#include <string_view>

namespace qlogg::app {

// Write-only sequential QIODevice that appends into a caller-owned std::string and rejects any
// write that would grow the sink beyond capBytes (the write returns -1 and capExceeded() becomes
// true). The device is opened WriteOnly | Unbuffered on construction.
class BoundedBufferDevice final : public QIODevice {
    Q_OBJECT

public:
    static constexpr std::size_t kDefaultCapBytes = 16U * 1024U * 1024U;

    explicit BoundedBufferDevice(std::string& sink, std::size_t capBytes = kDefaultCapBytes,
                                 QObject* parent = nullptr);
    ~BoundedBufferDevice() override;

    BoundedBufferDevice(const BoundedBufferDevice&) = delete;
    BoundedBufferDevice& operator=(const BoundedBufferDevice&) = delete;
    BoundedBufferDevice(BoundedBufferDevice&&) = delete;
    BoundedBufferDevice& operator=(BoundedBufferDevice&&) = delete;

    [[nodiscard]] bool isSequential() const override;
    [[nodiscard]] std::size_t capBytes() const noexcept {
        return m_capBytes;
    }
    [[nodiscard]] std::size_t bytesStored() const noexcept {
        return m_sink->size();
    }
    [[nodiscard]] bool capExceeded() const noexcept {
        return m_capExceeded;
    }

protected:
    qint64 readData(char* data, qint64 maxSize) override;
    qint64 writeData(const char* data, qint64 len) override;

private:
    std::string* m_sink;
    std::size_t m_capBytes;
    bool m_capExceeded = false;
};

// Dependency-free RFC 8259 streaming state-machine tokenizer / pretty-printer.
// - 2-space indent, object key order and raw number / string lexemes preserved verbatim.
// - Empty containers print as "[]" / "{}"; no trailing newline.
// - Rejects trailing tokens, invalid escapes, lone surrogates, invalid UTF-8, unescaped control
//   characters (< 0x20) inside strings, and nesting deeper than kMaxDepth.
// - Output goes through a BoundedBufferDevice capped at kMaxOutputBytes.
// - Polls stopToken every kStopCheckIntervalBytes of input ("Cancelled" error).
class StreamingJsonFormatter {
public:
    static constexpr std::size_t kMaxDepth = 512;
    static constexpr std::size_t kMaxOutputBytes = 16U * 1024U * 1024U;
    static constexpr std::size_t kStopCheckIntervalBytes = 4096;
    static constexpr std::size_t kIndentWidth = 2;

    // Formats input into out (cleared first). On failure returns false, clears out, and sets
    // error to a short message that includes the byte offset.
    [[nodiscard]] static bool format(std::string_view input, std::string& out, std::string& error,
                                     std::stop_token stopToken = {});

    // Same as format() but writes into an existing device (the device cap applies).
    [[nodiscard]] static bool formatTo(std::string_view input, BoundedBufferDevice& device,
                                       std::string& error, std::stop_token stopToken = {});

    // Strict UTF-8 validation (no overlongs, no surrogates, max U+10FFFF).
    [[nodiscard]] static bool isValidUtf8(std::string_view text) noexcept;
};

} // namespace qlogg::app
