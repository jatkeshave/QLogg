// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "QtTextDecoder.h"

#include "LoggingCategories.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringConverter>
#include <QStringDecoder>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace qlogg::app {

namespace {

using qlogg::core::DecodeState;
using qlogg::core::EncodingId;

[[nodiscard]] inline std::uint8_t byteAt(const char* data, std::size_t idx) noexcept {
    return static_cast<std::uint8_t>(static_cast<unsigned char>(data[idx]));
}

[[nodiscard]] inline std::uint16_t readUtf16Unit(const char* data, std::size_t idx,
                                                 bool bigEndian) noexcept {
    const std::uint8_t a = byteAt(data, idx);
    const std::uint8_t b = byteAt(data, idx + 1U);
    if (bigEndian) {
        return static_cast<std::uint16_t>((static_cast<std::uint16_t>(a) << 8U) | b);
    }
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(b) << 8U) | a);
}

[[nodiscard]] std::size_t utf8TrailingIncomplete(const char* data, std::size_t total) noexcept {
    if (total == 0U) {
        return 0U;
    }

    // Walk back across up to 3 trailing continuation bytes (10xxxxxx).
    std::size_t cont = 0U;
    while (cont < 3U && cont < total) {
        const std::uint8_t b = byteAt(data, total - 1U - cont);
        if ((b & 0xC0U) != 0x80U) {
            break;
        }
        ++cont;
    }

    if (cont == total) {
        return 0U;
    }

    const std::size_t leadIdx = total - 1U - cont;
    const std::uint8_t lead = byteAt(data, leadIdx);
    const std::size_t available = cont + 1U;

    if (lead >= 0xC2U && lead <= 0xDFU) {
        return (available < 2U) ? available : 0U;
    }
    if (lead >= 0xE0U && lead <= 0xEFU) {
        if (available == 1U) {
            return 1U;
        }
        if (available == 2U) {
            const std::uint8_t b1 = byteAt(data, leadIdx + 1U);
            const bool validB1 = (lead == 0xE0U) ? (b1 >= 0xA0U && b1 <= 0xBFU)
                                                 : ((lead == 0xEDU) ? (b1 >= 0x80U && b1 <= 0x9FU)
                                                                    : (b1 >= 0x80U && b1 <= 0xBFU));
            return validB1 ? 2U : 0U;
        }
        return 0U;
    }
    if (lead >= 0xF0U && lead <= 0xF4U) {
        if (available == 1U) {
            return 1U;
        }
        if (available < 4U) {
            const std::uint8_t b1 = byteAt(data, leadIdx + 1U);
            const bool validB1 = (lead == 0xF0U) ? (b1 >= 0x90U && b1 <= 0xBFU)
                                                 : ((lead == 0xF4U) ? (b1 >= 0x80U && b1 <= 0x8FU)
                                                                    : (b1 >= 0x80U && b1 <= 0xBFU));
            return validB1 ? available : 0U;
        }
        return 0U;
    }
    return 0U;
}

[[nodiscard]] std::size_t utf16TrailingIncomplete(const char* data, std::size_t total,
                                                  bool bigEndian) noexcept {
    if (total == 0U) {
        return 0U;
    }
    const std::size_t oddRem = total % 2U;
    const std::size_t evenLen = total - oddRem;
    if (evenLen >= 2U) {
        const std::uint16_t lastUnit = readUtf16Unit(data, evenLen - 2U, bigEndian);
        if (lastUnit >= 0xD800U && lastUnit <= 0xDBFFU) {
            // Carry the unpaired high surrogate (2 bytes) plus any trailing odd byte (3 bytes).
            return total - (evenLen - 2U);
        }
    }
    return oddRem;
}

[[nodiscard]] std::size_t shiftJisTrailingIncomplete(const char* data, std::size_t total) noexcept {
    if (total == 0U) {
        return 0U;
    }
    // Bytes < 0x40 never appear as Shift_JIS lead or trail bytes; resync after the last one.
    std::size_t start = total;
    while (start > 0U && byteAt(data, start - 1U) >= 0x40U) {
        --start;
    }

    std::size_t i = start;
    while (i < total) {
        const std::uint8_t b0 = byteAt(data, i);
        if ((b0 >= 0x81U && b0 <= 0x9FU) || (b0 >= 0xE0U && b0 <= 0xFCU)) {
            if (i + 1U >= total) {
                return 1U;
            }
            const std::uint8_t b1 = byteAt(data, i + 1U);
            if ((b1 >= 0x40U && b1 <= 0x7EU) || (b1 >= 0x80U && b1 <= 0xFCU)) {
                i += 2U;
            } else {
                ++i;
            }
        } else {
            ++i;
        }
    }
    return 0U;
}

[[nodiscard]] std::size_t gb18030TrailingIncomplete(const char* data, std::size_t total) noexcept {
    if (total == 0U) {
        return 0U;
    }
    // Bytes < 0x30 never appear as GB18030 lead or trail bytes; resync after the last one.
    std::size_t start = total;
    while (start > 0U && byteAt(data, start - 1U) >= 0x30U) {
        --start;
    }

    std::size_t i = start;
    while (i < total) {
        const std::uint8_t b0 = byteAt(data, i);
        if (b0 < 0x80U) {
            ++i;
            continue;
        }
        if (b0 >= 0x81U && b0 <= 0xFEU) {
            if (i + 1U >= total) {
                return 1U;
            }
            const std::uint8_t b1 = byteAt(data, i + 1U);
            if ((b1 >= 0x40U && b1 <= 0x7EU) || (b1 >= 0x80U && b1 <= 0xFEU)) {
                i += 2U;
                continue;
            }
            if (b1 >= 0x30U && b1 <= 0x39U) {
                if (i + 2U >= total) {
                    return 2U;
                }
                const std::uint8_t b2 = byteAt(data, i + 2U);
                if (b2 >= 0x81U && b2 <= 0xFEU) {
                    if (i + 3U >= total) {
                        return 3U;
                    }
                    const std::uint8_t b3 = byteAt(data, i + 3U);
                    if (b3 >= 0x30U && b3 <= 0x39U) {
                        i += 4U;
                        continue;
                    }
                }
            }
            ++i;
            continue;
        }
        ++i;
    }
    return 0U;
}

[[nodiscard]] std::size_t eucKrTrailingIncomplete(const char* data, std::size_t total) noexcept {
    if (total == 0U) {
        return 0U;
    }
    // Bytes < 0x80 never appear as EUC-KR (KS X 1001) lead or trail bytes.
    std::size_t start = total;
    while (start > 0U && byteAt(data, start - 1U) >= 0x80U) {
        --start;
    }

    std::size_t i = start;
    while (i < total) {
        const std::uint8_t b0 = byteAt(data, i);
        if (b0 >= 0xA1U && b0 <= 0xFEU) {
            if (i + 1U >= total) {
                return 1U;
            }
            const std::uint8_t b1 = byteAt(data, i + 1U);
            if (b1 >= 0xA1U && b1 <= 0xFEU) {
                i += 2U;
            } else {
                ++i;
            }
        } else {
            ++i;
        }
    }
    return 0U;
}

[[nodiscard]] std::size_t computeTrailingIncomplete(EncodingId encoding, const char* data,
                                                    std::size_t total) noexcept {
    switch (encoding) {
    case EncodingId::Utf8:
        return utf8TrailingIncomplete(data, total);
    case EncodingId::Utf16Le:
        return utf16TrailingIncomplete(data, total, false);
    case EncodingId::Utf16Be:
        return utf16TrailingIncomplete(data, total, true);
    case EncodingId::Utf32Le:
    case EncodingId::Utf32Be:
        return total % 4U;
    case EncodingId::Iso8859_1:
    case EncodingId::Windows1252:
        return 0U;
    case EncodingId::ShiftJis:
        return shiftJisTrailingIncomplete(data, total);
    case EncodingId::Gb18030:
        return gb18030TrailingIncomplete(data, total);
    case EncodingId::EucKr:
        return eucKrTrailingIncomplete(data, total);
    }
    return 0U;
}

[[nodiscard]] std::size_t nextSequenceLength(EncodingId encoding, const char* data, std::size_t pos,
                                             std::size_t len) noexcept {
    const std::size_t rem = len - pos;
    switch (encoding) {
    case EncodingId::Iso8859_1:
    case EncodingId::Windows1252:
        return 1U;
    case EncodingId::Utf32Le:
    case EncodingId::Utf32Be:
        return std::min<std::size_t>(4U, rem);
    case EncodingId::Utf16Le:
    case EncodingId::Utf16Be: {
        if (rem < 2U) {
            return rem;
        }
        const bool bigEndian = (encoding == EncodingId::Utf16Be);
        const std::uint16_t u1 = readUtf16Unit(data, pos, bigEndian);
        if (u1 >= 0xD800U && u1 <= 0xDBFFU && rem >= 4U) {
            const std::uint16_t u2 = readUtf16Unit(data, pos + 2U, bigEndian);
            if (u2 >= 0xDC00U && u2 <= 0xDFFFU) {
                return 4U;
            }
        }
        return 2U;
    }
    case EncodingId::Utf8: {
        const std::uint8_t b0 = byteAt(data, pos);
        if (b0 < 0x80U) {
            return 1U;
        }
        if (b0 >= 0xC2U && b0 <= 0xDFU) {
            if (rem >= 2U && (byteAt(data, pos + 1U) & 0xC0U) == 0x80U) {
                return 2U;
            }
            return 1U;
        }
        if (b0 >= 0xE0U && b0 <= 0xEFU) {
            if (rem >= 2U) {
                const std::uint8_t b1 = byteAt(data, pos + 1U);
                const bool validB1 = (b0 == 0xE0U) ? (b1 >= 0xA0U && b1 <= 0xBFU)
                                                   : ((b0 == 0xEDU) ? (b1 >= 0x80U && b1 <= 0x9FU)
                                                                    : (b1 >= 0x80U && b1 <= 0xBFU));
                if (validB1) {
                    if (rem >= 3U && (byteAt(data, pos + 2U) & 0xC0U) == 0x80U) {
                        return 3U;
                    }
                    return 2U;
                }
            }
            return 1U;
        }
        if (b0 >= 0xF0U && b0 <= 0xF4U) {
            if (rem >= 2U) {
                const std::uint8_t b1 = byteAt(data, pos + 1U);
                const bool validB1 = (b0 == 0xF0U) ? (b1 >= 0x90U && b1 <= 0xBFU)
                                                   : ((b0 == 0xF4U) ? (b1 >= 0x80U && b1 <= 0x8FU)
                                                                    : (b1 >= 0x80U && b1 <= 0xBFU));
                if (validB1) {
                    if (rem >= 3U && (byteAt(data, pos + 2U) & 0xC0U) == 0x80U) {
                        if (rem >= 4U && (byteAt(data, pos + 3U) & 0xC0U) == 0x80U) {
                            return 4U;
                        }
                        return 3U;
                    }
                    return 2U;
                }
            }
            return 1U;
        }
        return 1U;
    }
    case EncodingId::ShiftJis: {
        const std::uint8_t b0 = byteAt(data, pos);
        if ((b0 >= 0x81U && b0 <= 0x9FU) || (b0 >= 0xE0U && b0 <= 0xFCU)) {
            if (rem >= 2U) {
                const std::uint8_t b1 = byteAt(data, pos + 1U);
                if ((b1 >= 0x40U && b1 <= 0x7EU) || (b1 >= 0x80U && b1 <= 0xFCU)) {
                    return 2U;
                }
            }
        }
        return 1U;
    }
    case EncodingId::Gb18030: {
        const std::uint8_t b0 = byteAt(data, pos);
        if (b0 >= 0x81U && b0 <= 0xFEU && rem >= 2U) {
            const std::uint8_t b1 = byteAt(data, pos + 1U);
            if ((b1 >= 0x40U && b1 <= 0x7EU) || (b1 >= 0x80U && b1 <= 0xFEU)) {
                return 2U;
            }
            if (b1 >= 0x30U && b1 <= 0x39U && rem >= 4U) {
                const std::uint8_t b2 = byteAt(data, pos + 2U);
                const std::uint8_t b3 = byteAt(data, pos + 3U);
                if (b2 >= 0x81U && b2 <= 0xFEU && b3 >= 0x30U && b3 <= 0x39U) {
                    return 4U;
                }
            }
        }
        return 1U;
    }
    case EncodingId::EucKr: {
        const std::uint8_t b0 = byteAt(data, pos);
        if (b0 >= 0xA1U && b0 <= 0xFEU && rem >= 2U) {
            const std::uint8_t b1 = byteAt(data, pos + 1U);
            if (b1 >= 0xA1U && b1 <= 0xFEU) {
                return 2U;
            }
        }
        return 1U;
    }
    }
    return 1U;
}

[[nodiscard]] bool isAsciiFastPathByte(EncodingId encoding, std::uint8_t b) noexcept {
    if (b >= 0x80U) {
        return false;
    }
    switch (encoding) {
    case EncodingId::Utf8:
    case EncodingId::Iso8859_1:
    case EncodingId::Windows1252:
    case EncodingId::Gb18030:
    case EncodingId::EucKr:
        return true;
    case EncodingId::ShiftJis:
        // Pass 0x5C and 0x7E through ICU in case the mapping table differs from ASCII.
        return b != 0x5CU && b != 0x7EU;
    case EncodingId::Utf16Le:
    case EncodingId::Utf16Be:
    case EncodingId::Utf32Le:
    case EncodingId::Utf32Be:
        return false;
    }
    return false;
}

void storeCarryover(DecodeState& state, const char* data, std::size_t startIdx,
                    std::size_t total) noexcept {
    const std::size_t rem = total - startIdx;
    const std::size_t clamped = std::min(rem, state.carryover.size());
    state.carryover.fill(std::byte{0});
    for (std::size_t i = 0U; i < clamped; ++i) {
        state.carryover[i] = static_cast<std::byte>(static_cast<unsigned char>(data[startIdx + i]));
    }
    state.carryoverLen = static_cast<std::uint8_t>(clamped);
}

} // namespace

const char* QtTextDecoder::icuNameForEncoding(EncodingId encoding) noexcept {
    switch (encoding) {
    case EncodingId::Utf8:
        return "UTF-8";
    case EncodingId::Utf16Le:
        return "UTF-16LE";
    case EncodingId::Utf16Be:
        return "UTF-16BE";
    case EncodingId::Utf32Le:
        return "UTF-32LE";
    case EncodingId::Utf32Be:
        return "UTF-32BE";
    case EncodingId::Iso8859_1:
        return "ISO-8859-1";
    case EncodingId::Windows1252:
        return "windows-1252";
    case EncodingId::ShiftJis:
        return "Shift_JIS";
    case EncodingId::Gb18030:
        return "GB18030";
    case EncodingId::EucKr:
        return "EUC-KR";
    }
    return "UTF-8";
}

qlogg::core::Result<>
QtTextDecoder::decodeChunkToUtf8(EncodingId encoding, std::span<const std::byte> input,
                                 bool isFinalChunk, DecodeState& state, std::string& outUtf8,
                                 std::vector<std::uint32_t>* utf8ToRawOffsetMap) const {
    outUtf8.clear();
    if (utf8ToRawOffsetMap != nullptr) {
        utf8ToRawOffsetMap->clear();
    }

    const char* codecName = icuNameForEncoding(encoding);
    const QStringConverter::Flags flags =
        QStringConverter::Flag::Stateless | QStringConverter::Flag::ConvertInitialBom;
    QStringDecoder decoder(codecName, flags);

    if (m_forceInvalidDecoder.load(std::memory_order_acquire) || !decoder.isValid()) {
        m_lastFallbackEncoding.store(encoding, std::memory_order_release);
        m_hadDecoderFallback.store(true, std::memory_order_release);
        qCWarning(lcEncoding) << "QStringDecoder unavailable for" << codecName
                              << "; falling back to UTF-8 with U+FFFD replacement.";
        const qlogg::core::AsciiUtf8Utf16Decoder utf8Fallback;
        return utf8Fallback.decodeChunkToUtf8(EncodingId::Utf8, input, isFinalChunk, state, outUtf8,
                                              utf8ToRawOffsetMap);
    }

    const std::size_t carryLen = std::min<std::size_t>(state.carryoverLen, state.carryover.size());
    const std::size_t total = carryLen + input.size();
    if (total == 0U) {
        state.carryoverLen = 0U;
        if (utf8ToRawOffsetMap != nullptr) {
            utf8ToRawOffsetMap->push_back(0U);
        }
        return std::monostate{};
    }

    // Avoid copying input when there is no carryover from a prior chunk.
    std::string combinedStorage;
    const char* dataPtr = nullptr;
    if (carryLen == 0U) {
        dataPtr = reinterpret_cast<const char*>(input.data());
    } else {
        combinedStorage.resize(total);
        std::memcpy(combinedStorage.data(), state.carryover.data(), carryLen);
        if (!input.empty()) {
            std::memcpy(combinedStorage.data() + carryLen, input.data(), input.size());
        }
        dataPtr = combinedStorage.data();
    }

    std::size_t trailingLen = 0U;
    if (!isFinalChunk) {
        trailingLen = computeTrailingIncomplete(encoding, dataPtr, total);
        if (trailingLen > state.carryover.size()) {
            trailingLen = 0U;
        }
    }
    const std::size_t decodeLen = total - trailingLen;

    if (decodeLen > 0U) {
        if (utf8ToRawOffsetMap == nullptr) {
            const QString decoded =
                decoder.decode(QByteArrayView(dataPtr, static_cast<qsizetype>(decodeLen)));
            const QByteArray utf8 = decoded.toUtf8();
            outUtf8.assign(utf8.constData(), static_cast<std::size_t>(utf8.size()));
        } else {
            outUtf8.reserve(decodeLen);
            utf8ToRawOffsetMap->reserve(decodeLen + 1U);

            std::size_t pos = 0U;
            while (pos < decodeLen) {
                const std::uint8_t b0 = byteAt(dataPtr, pos);
                if (isAsciiFastPathByte(encoding, b0)) {
                    const std::uint32_t rawOffset =
                        (pos < carryLen) ? 0U : static_cast<std::uint32_t>(pos - carryLen);
                    outUtf8.push_back(static_cast<char>(b0));
                    utf8ToRawOffsetMap->push_back(rawOffset);
                    ++pos;
                    continue;
                }

                const std::size_t seqLen = nextSequenceLength(encoding, dataPtr, pos, decodeLen);
                const std::uint32_t rawOffset =
                    (pos < carryLen) ? 0U : static_cast<std::uint32_t>(pos - carryLen);
                const QString decoded =
                    decoder.decode(QByteArrayView(dataPtr + pos, static_cast<qsizetype>(seqLen)));
                if (decoder.hasError()) {
                    decoder.resetState();
                }
                const QByteArray utf8 = decoded.toUtf8();
                const auto utf8Size = static_cast<std::size_t>(utf8.size());
                outUtf8.append(utf8.constData(), utf8Size);
                utf8ToRawOffsetMap->insert(utf8ToRawOffsetMap->end(), utf8Size, rawOffset);
                pos += seqLen;
            }
        }
    }

    if (trailingLen > 0U) {
        storeCarryover(state, dataPtr, decodeLen, total);
    } else {
        state.carryoverLen = 0U;
    }

    if (utf8ToRawOffsetMap != nullptr) {
        utf8ToRawOffsetMap->push_back(static_cast<std::uint32_t>(input.size()));
    }

    return std::monostate{};
}

} // namespace qlogg::app
