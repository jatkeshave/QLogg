// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace qlogg::core {

struct DecodeState {
    std::array<std::byte, 8> carryover{};
    std::uint8_t carryoverLen = 0;
};

class ITextDecoder {
public:
    virtual ~ITextDecoder() = default;

    // Decodes input bytes to UTF-8, clearing outUtf8 (and utf8ToRawOffsetMap when non-null) first.
    // Incomplete trailing multi-byte sequences carry over in state when isFinalChunk is false.
    // Invalid sequences emit U+FFFD (EF BF BD), mapping all 3 bytes to the offending raw byte
    // offset when utf8ToRawOffsetMap != nullptr.
    // When utf8ToRawOffsetMap != nullptr, fills outUtf8.size() + 1 entries ending with the
    // sentinel value input.size().
    virtual Result<> decodeChunkToUtf8(EncodingId encoding, std::span<const std::byte> input,
                                       bool isFinalChunk, DecodeState& state, std::string& outUtf8,
                                       std::vector<std::uint32_t>* utf8ToRawOffsetMap) const = 0;
};

// Header-only baseline decoder supporting Utf8, Utf16Le, and Utf16Be.
// Returns ErrorCode::UnsupportedFormat for encodings handled by Phase 2 QtTextDecoder.
class AsciiUtf8Utf16Decoder final : public ITextDecoder {
public:
    Result<> decodeChunkToUtf8(EncodingId encoding, std::span<const std::byte> input,
                               bool isFinalChunk, DecodeState& state, std::string& outUtf8,
                               std::vector<std::uint32_t>* utf8ToRawOffsetMap) const override {
        outUtf8.clear();
        if (utf8ToRawOffsetMap != nullptr) {
            utf8ToRawOffsetMap->clear();
        }

        if (encoding != EncodingId::Utf8 && encoding != EncodingId::Utf16Le &&
            encoding != EncodingId::Utf16Be) {
            return makeError(ErrorCode::UnsupportedFormat,
                             "Encoding requires QtTextDecoder backend.");
        }

        if (encoding == EncodingId::Utf8) {
            decodeUtf8(input, isFinalChunk, state, outUtf8, utf8ToRawOffsetMap);
        } else {
            decodeUtf16(input, encoding == EncodingId::Utf16Be, isFinalChunk, state, outUtf8,
                        utf8ToRawOffsetMap);
        }

        if (utf8ToRawOffsetMap != nullptr) {
            utf8ToRawOffsetMap->push_back(static_cast<std::uint32_t>(input.size()));
        }
        return std::monostate{};
    }

private:
    static void appendReplacement(std::string& outUtf8,
                                  std::vector<std::uint32_t>* utf8ToRawOffsetMap,
                                  std::uint32_t rawOffset) {
        outUtf8.push_back(static_cast<char>(0xEF));
        outUtf8.push_back(static_cast<char>(0xBF));
        outUtf8.push_back(static_cast<char>(0xBD));
        if (utf8ToRawOffsetMap != nullptr) {
            utf8ToRawOffsetMap->push_back(rawOffset);
            utf8ToRawOffsetMap->push_back(rawOffset);
            utf8ToRawOffsetMap->push_back(rawOffset);
        }
    }

    static void appendCodePointUtf8(std::uint32_t cp, std::string& outUtf8,
                                    std::vector<std::uint32_t>* utf8ToRawOffsetMap,
                                    std::uint32_t rawOffset) {
        auto push = [&](std::uint8_t byte) {
            outUtf8.push_back(static_cast<char>(byte));
            if (utf8ToRawOffsetMap != nullptr) {
                utf8ToRawOffsetMap->push_back(rawOffset);
            }
        };

        if (cp <= 0x7FU) {
            push(static_cast<std::uint8_t>(cp));
        } else if (cp <= 0x7FFU) {
            push(static_cast<std::uint8_t>(0xC0U | (cp >> 6U)));
            push(static_cast<std::uint8_t>(0x80U | (cp & 0x3FU)));
        } else if (cp <= 0xFFFFU) {
            push(static_cast<std::uint8_t>(0xE0U | (cp >> 12U)));
            push(static_cast<std::uint8_t>(0x80U | ((cp >> 6U) & 0x3FU)));
            push(static_cast<std::uint8_t>(0x80U | (cp & 0x3FU)));
        } else {
            push(static_cast<std::uint8_t>(0xF0U | (cp >> 18U)));
            push(static_cast<std::uint8_t>(0x80U | ((cp >> 12U) & 0x3FU)));
            push(static_cast<std::uint8_t>(0x80U | ((cp >> 6U) & 0x3FU)));
            push(static_cast<std::uint8_t>(0x80U | (cp & 0x3FU)));
        }
    }

    static void appendRawByteWithOffset(std::uint8_t b, std::uint32_t rawOffset,
                                        std::string& outUtf8,
                                        std::vector<std::uint32_t>* utf8ToRawOffsetMap) {
        outUtf8.push_back(static_cast<char>(b));
        if (utf8ToRawOffsetMap != nullptr) {
            utf8ToRawOffsetMap->push_back(rawOffset);
        }
    }

    static void decodeUtf8(std::span<const std::byte> input, bool isFinalChunk, DecodeState& state,
                           std::string& outUtf8, std::vector<std::uint32_t>* utf8ToRawOffsetMap) {
        const std::size_t carryLen = state.carryoverLen;
        const std::size_t total = carryLen + input.size();
        outUtf8.reserve(input.size() + carryLen);
        if (utf8ToRawOffsetMap != nullptr) {
            utf8ToRawOffsetMap->reserve(input.size() + carryLen + 1);
        }

        auto byteAt = [&](std::size_t idx) noexcept -> std::uint8_t {
            if (idx < carryLen) {
                return static_cast<std::uint8_t>(state.carryover[idx]);
            }
            return static_cast<std::uint8_t>(input[idx - carryLen]);
        };

        auto rawOffsetAt = [&](std::size_t idx) noexcept -> std::uint32_t {
            if (idx < carryLen) {
                return 0U;
            }
            return static_cast<std::uint32_t>(idx - carryLen);
        };

        auto storeCarryover = [&](std::size_t startIdx) noexcept {
            const std::size_t rem = total - startIdx;
            std::array<std::byte, 8> next{};
            for (std::size_t k = 0; k < rem && k < next.size(); ++k) {
                next[k] = static_cast<std::byte>(byteAt(startIdx + k));
            }
            state.carryover = next;
            state.carryoverLen = static_cast<std::uint8_t>(rem);
        };

        std::size_t i = 0;
        while (i < total) {
            const std::uint8_t b0 = byteAt(i);
            const std::uint32_t startRaw = rawOffsetAt(i);

            if (b0 < 0x80U) {
                appendRawByteWithOffset(b0, startRaw, outUtf8, utf8ToRawOffsetMap);
                ++i;
                continue;
            }

            if (b0 >= 0xC2U && b0 <= 0xDFU) {
                if (i + 1 >= total) {
                    if (!isFinalChunk) {
                        storeCarryover(i);
                        return;
                    }
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    break;
                }
                const std::uint8_t b1 = byteAt(i + 1);
                if ((b1 & 0xC0U) == 0x80U) {
                    appendRawByteWithOffset(b0, startRaw, outUtf8, utf8ToRawOffsetMap);
                    appendRawByteWithOffset(b1, startRaw, outUtf8, utf8ToRawOffsetMap);
                    i += 2;
                } else {
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    ++i;
                }
                continue;
            }

            if (b0 >= 0xE0U && b0 <= 0xEFU) {
                if (i + 1 >= total) {
                    if (!isFinalChunk) {
                        storeCarryover(i);
                        return;
                    }
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    break;
                }
                const std::uint8_t b1 = byteAt(i + 1);
                const bool validB1 = (b0 == 0xE0U) ? (b1 >= 0xA0U && b1 <= 0xBFU)
                                                   : ((b0 == 0xEDU) ? (b1 >= 0x80U && b1 <= 0x9FU)
                                                                    : (b1 >= 0x80U && b1 <= 0xBFU));
                if (!validB1) {
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    ++i;
                    continue;
                }
                if (i + 2 >= total) {
                    if (!isFinalChunk) {
                        storeCarryover(i);
                        return;
                    }
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    break;
                }
                const std::uint8_t b2 = byteAt(i + 2);
                if ((b2 & 0xC0U) == 0x80U) {
                    appendRawByteWithOffset(b0, startRaw, outUtf8, utf8ToRawOffsetMap);
                    appendRawByteWithOffset(b1, startRaw, outUtf8, utf8ToRawOffsetMap);
                    appendRawByteWithOffset(b2, startRaw, outUtf8, utf8ToRawOffsetMap);
                    i += 3;
                } else {
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    i += 2;
                }
                continue;
            }

            if (b0 >= 0xF0U && b0 <= 0xF4U) {
                if (i + 1 >= total) {
                    if (!isFinalChunk) {
                        storeCarryover(i);
                        return;
                    }
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    break;
                }
                const std::uint8_t b1 = byteAt(i + 1);
                const bool validB1 = (b0 == 0xF0U) ? (b1 >= 0x90U && b1 <= 0xBFU)
                                                   : ((b0 == 0xF4U) ? (b1 >= 0x80U && b1 <= 0x8FU)
                                                                    : (b1 >= 0x80U && b1 <= 0xBFU));
                if (!validB1) {
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    ++i;
                    continue;
                }
                if (i + 2 >= total) {
                    if (!isFinalChunk) {
                        storeCarryover(i);
                        return;
                    }
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    break;
                }
                const std::uint8_t b2 = byteAt(i + 2);
                if ((b2 & 0xC0U) != 0x80U) {
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    i += 2;
                    continue;
                }
                if (i + 3 >= total) {
                    if (!isFinalChunk) {
                        storeCarryover(i);
                        return;
                    }
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    break;
                }
                const std::uint8_t b3 = byteAt(i + 3);
                if ((b3 & 0xC0U) == 0x80U) {
                    appendRawByteWithOffset(b0, startRaw, outUtf8, utf8ToRawOffsetMap);
                    appendRawByteWithOffset(b1, startRaw, outUtf8, utf8ToRawOffsetMap);
                    appendRawByteWithOffset(b2, startRaw, outUtf8, utf8ToRawOffsetMap);
                    appendRawByteWithOffset(b3, startRaw, outUtf8, utf8ToRawOffsetMap);
                    i += 4;
                } else {
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    i += 3;
                }
                continue;
            }

            appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
            ++i;
        }

        state.carryoverLen = 0;
    }

    static void decodeUtf16(std::span<const std::byte> input, bool bigEndian, bool isFinalChunk,
                            DecodeState& state, std::string& outUtf8,
                            std::vector<std::uint32_t>* utf8ToRawOffsetMap) {
        const std::size_t carryLen = state.carryoverLen;
        const std::size_t total = carryLen + input.size();
        outUtf8.reserve((total / 2U) + 4U);
        if (utf8ToRawOffsetMap != nullptr) {
            utf8ToRawOffsetMap->reserve((total / 2U) + 5U);
        }

        auto byteAt = [&](std::size_t idx) noexcept -> std::uint8_t {
            if (idx < carryLen) {
                return static_cast<std::uint8_t>(state.carryover[idx]);
            }
            return static_cast<std::uint8_t>(input[idx - carryLen]);
        };

        auto rawOffsetAt = [&](std::size_t idx) noexcept -> std::uint32_t {
            if (idx < carryLen) {
                return 0U;
            }
            return static_cast<std::uint32_t>(idx - carryLen);
        };

        auto readUnit = [&](std::size_t idx) noexcept -> std::uint16_t {
            const std::uint8_t a = byteAt(idx);
            const std::uint8_t b = byteAt(idx + 1);
            if (bigEndian) {
                return static_cast<std::uint16_t>((static_cast<std::uint16_t>(a) << 8U) | b);
            }
            return static_cast<std::uint16_t>((static_cast<std::uint16_t>(b) << 8U) | a);
        };

        auto storeCarryover = [&](std::size_t startIdx) noexcept {
            const std::size_t rem = total - startIdx;
            std::array<std::byte, 8> next{};
            for (std::size_t k = 0; k < rem && k < next.size(); ++k) {
                next[k] = static_cast<std::byte>(byteAt(startIdx + k));
            }
            state.carryover = next;
            state.carryoverLen = static_cast<std::uint8_t>(rem);
        };

        std::size_t i = 0;
        while (i + 1 < total) {
            const std::uint16_t u1 = readUnit(i);
            const std::uint32_t startRaw = rawOffsetAt(i);

            if (u1 >= 0xD800U && u1 <= 0xDBFFU) {
                if (i + 3 >= total) {
                    if (!isFinalChunk) {
                        storeCarryover(i);
                        return;
                    }
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    state.carryoverLen = 0;
                    return;
                }
                const std::uint16_t u2 = readUnit(i + 2);
                if (u2 >= 0xDC00U && u2 <= 0xDFFFU) {
                    const std::uint32_t cp =
                        0x10000U + ((static_cast<std::uint32_t>(u1 - 0xD800U) << 10U) |
                                    static_cast<std::uint32_t>(u2 - 0xDC00U));
                    appendCodePointUtf8(cp, outUtf8, utf8ToRawOffsetMap, startRaw);
                    i += 4;
                } else {
                    appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                    i += 2;
                }
                continue;
            }

            if (u1 >= 0xDC00U && u1 <= 0xDFFFU) {
                appendReplacement(outUtf8, utf8ToRawOffsetMap, startRaw);
                i += 2;
                continue;
            }

            appendCodePointUtf8(u1, outUtf8, utf8ToRawOffsetMap, startRaw);
            i += 2;
        }

        if (i < total) {
            if (!isFinalChunk) {
                storeCarryover(i);
                return;
            }
            appendReplacement(outUtf8, utf8ToRawOffsetMap, rawOffsetAt(i));
        }
        state.carryoverLen = 0;
    }
};

} // namespace qlogg::core
