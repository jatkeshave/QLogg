// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/ITextDecoder.h"
#include "qlogg/core/Types.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace qlogg::app {

// Qt 6 ICU-backed implementation of qlogg::core::ITextDecoder supporting all 10 QLogg encodings:
// UTF-8, UTF-16LE, UTF-16BE, UTF-32LE, UTF-32BE, ISO-8859-1, windows-1252, Shift_JIS, GB18030,
// and EUC-KR. Thread-safe for concurrent decodeChunkToUtf8() calls across SearchCoordinator
// worker threads.
class QtTextDecoder final : public qlogg::core::ITextDecoder {
public:
    QtTextDecoder() = default;
    ~QtTextDecoder() override = default;

    QtTextDecoder(const QtTextDecoder&) = delete;
    QtTextDecoder& operator=(const QtTextDecoder&) = delete;
    QtTextDecoder(QtTextDecoder&&) = delete;
    QtTextDecoder& operator=(QtTextDecoder&&) = delete;

    [[nodiscard]] static const char* icuNameForEncoding(qlogg::core::EncodingId encoding) noexcept;

    qlogg::core::Result<>
    decodeChunkToUtf8(qlogg::core::EncodingId encoding, std::span<const std::byte> input,
                      bool isFinalChunk, qlogg::core::DecodeState& state, std::string& outUtf8,
                      std::vector<std::uint32_t>* utf8ToRawOffsetMap) const override;

    [[nodiscard]] bool hadDecoderFallback() const noexcept {
        return m_hadDecoderFallback.load(std::memory_order_acquire);
    }

    [[nodiscard]] qlogg::core::EncodingId lastFallbackEncoding() const noexcept {
        return m_lastFallbackEncoding.load(std::memory_order_acquire);
    }

    void clearDecoderFallbackFlag() const noexcept {
        m_hadDecoderFallback.store(false, std::memory_order_release);
    }

    // Internal test hook to deterministically exercise the !QStringDecoder::isValid() fallback
    // path (UTF-8 with U+FFFD replacement + warning flag).
    void setForceInvalidDecoderForTesting(bool force) noexcept {
        m_forceInvalidDecoder.store(force, std::memory_order_release);
    }

private:
    mutable std::atomic<bool> m_hadDecoderFallback{false};
    mutable std::atomic<qlogg::core::EncodingId> m_lastFallbackEncoding{
        qlogg::core::EncodingId::Utf8};
    std::atomic<bool> m_forceInvalidDecoder{false};
};

} // namespace qlogg::app
