// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "SyntheticLogGenerator.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace qlogg::test {
namespace {

constexpr std::array<std::string_view, 6> kLevels = {
    "INFO", "DEBUG", "WARN", "INFO", "ERROR", "FATAL",
};

constexpr std::array<std::string_view, 6> kMessages = {
    "Request completed cleanly in handler path",
    "Heartbeat acknowledged by coordinator node",
    "Retrying upstream connection after transient reset",
    "Cache hit served from local pool segment",
    "Upstream RPC timeout while waiting for quorum ack",
    "Fatal storage checksum mismatch detected on shard",
};

void appendUtf16Unit(std::string& out, std::uint16_t unit, bool bigEndian) {
    if (bigEndian) {
        out.push_back(static_cast<char>((unit >> 8U) & 0xFFU));
        out.push_back(static_cast<char>(unit & 0xFFU));
    } else {
        out.push_back(static_cast<char>(unit & 0xFFU));
        out.push_back(static_cast<char>((unit >> 8U) & 0xFFU));
    }
}

void writeU32Le(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
}

std::uint32_t crc32Update(std::uint32_t crc, const std::uint8_t* data, std::size_t len) {
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            if ((crc & 1U) != 0U) {
                crc = (crc >> 1U) ^ 0xEDB88320U;
            } else {
                crc >>= 1U;
            }
        }
    }
    return crc;
}

struct BitWriter {
    std::vector<std::uint8_t> bytes;
    std::uint32_t bitBuf = 0;
    int bitCount = 0;

    void writeBitsLsb(std::uint32_t value, int count) {
        bitBuf |= (value << bitCount);
        bitCount += count;
        while (bitCount >= 8) {
            bytes.push_back(static_cast<std::uint8_t>(bitBuf & 0xFFU));
            bitBuf >>= 8U;
            bitCount -= 8;
        }
    }

    void writeCodeMsb(std::uint32_t code, int count) {
        for (int i = count - 1; i >= 0; --i) {
            writeBitsLsb((code >> i) & 1U, 1);
        }
    }

    void flush() {
        if (bitCount > 0) {
            bytes.push_back(static_cast<std::uint8_t>(bitBuf & 0xFFU));
            bitBuf = 0;
            bitCount = 0;
        }
    }
};

// Dynamic-Huffman DEFLATE stream (RFC 1951 §3.2.7) encoding repeated 'A' bytes at ~1000:1 ratio
// (2 bits per 258-byte LZ77 match: lit/len 285 -> 0, dist 0 -> 0).
bool writeHighRatioGzipImpl(const std::filesystem::path& path, std::uint64_t uncompressedBytes,
                            std::uint64_t maxFileBytes) {
    std::vector<std::uint8_t> out = {0x1F, 0x8B, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03};

    BitWriter bw;
    // BFINAL=1, BTYPE=10 (dynamic Huffman).
    bw.writeBitsLsb(1U, 1);
    bw.writeBitsLsb(2U, 2);

    // HLIT = 286 - 257 = 29, HDIST = 1 - 1 = 0, HCLEN = 19 - 4 = 15.
    bw.writeBitsLsb(29U, 5);
    bw.writeBitsLsb(0U, 5);
    bw.writeBitsLsb(15U, 4);

    // Code-length alphabet order (RFC 1951 §3.2.7): assign 2-bit codes to {0, 1, 2, 18}.
    constexpr std::array<int, 19> kClOrder = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
    };
    for (int sym : kClOrder) {
        const std::uint32_t clLen = (sym == 0 || sym == 1 || sym == 2 || sym == 18) ? 2U : 0U;
        bw.writeBitsLsb(clLen, 3);
    }

    // Canonical MSB-first codes for the code-length alphabet: 0->00, 1->01, 2->10, 18->11.
    auto emitClSym = [&](std::uint32_t sym) {
        if (sym == 0U) {
            bw.writeCodeMsb(0U, 2);
        } else if (sym == 1U) {
            bw.writeCodeMsb(1U, 2);
        } else if (sym == 2U) {
            bw.writeCodeMsb(2U, 2);
        } else {
            bw.writeCodeMsb(3U, 2);
        }
    };
    auto emitZeros = [&](std::size_t count) {
        while (count >= 11U) {
            const std::size_t run = std::min<std::size_t>(count, 138U);
            emitClSym(18U);
            bw.writeBitsLsb(static_cast<std::uint32_t>(run - 11U), 7);
            count -= run;
        }
        while (count > 0U) {
            emitClSym(0U);
            --count;
        }
    };

    // Lit/len lengths (286 symbols): 'A'(65)=2, EOB(256)=2, len258(285)=1, others=0.
    // Canonical codes: 285->0 (1 bit), 65->10 (2 bits), 256->11 (2 bits).
    emitZeros(65U);
    emitClSym(2U);
    emitZeros(190U);
    emitClSym(2U);
    emitZeros(28U);
    emitClSym(1U);

    // Distance lengths (1 symbol): dist 0 (distance 1) = 1 -> code 0 (1 bit).
    emitClSym(1U);

    std::uint64_t remaining = uncompressedBytes;
    if (remaining > 0) {
        // Emit initial literal 'A' (code 10).
        bw.writeCodeMsb(2U, 2);
        --remaining;

        while (remaining >= 258ULL) {
            // Length 258 (code 0) + distance 1 (code 0) = 2 bits per 258 bytes.
            bw.writeCodeMsb(0U, 1);
            bw.writeCodeMsb(0U, 1);
            remaining -= 258ULL;
        }
        while (remaining > 0) {
            bw.writeCodeMsb(2U, 2);
            --remaining;
        }
    }
    // End of block 256 (code 11).
    bw.writeCodeMsb(3U, 2);
    bw.flush();

    out.insert(out.end(), bw.bytes.begin(), bw.bytes.end());

    // Compute CRC32 for the 'A'-filled stream.
    std::array<std::uint8_t, 4096> fill{};
    fill.fill(static_cast<std::uint8_t>('A'));
    std::uint32_t crc = 0xFFFFFFFFU;
    std::uint64_t rem = uncompressedBytes;
    while (rem > 0) {
        const std::size_t step =
            static_cast<std::size_t>(std::min<std::uint64_t>(rem, fill.size()));
        crc = crc32Update(crc, fill.data(), step);
        rem -= step;
    }
    crc ^= 0xFFFFFFFFU;

    writeU32Le(out, crc);
    writeU32Le(out, static_cast<std::uint32_t>(uncompressedBytes & 0xFFFFFFFFULL));

    if (maxFileBytes < out.size()) {
        out.resize(static_cast<std::size_t>(maxFileBytes));
    }

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return ofs.good();
}

} // namespace

bool SyntheticLogGenerator::generateUtf8Log(const std::filesystem::path& path,
                                            std::uint64_t totalBytes, std::size_t avgLineBytes,
                                            std::uint64_t seed) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }
    if (totalBytes == 0) {
        return true;
    }

    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<std::size_t> levelDist(0, kLevels.size() - 1);
    std::uniform_int_distribution<std::size_t> msgDist(0, kMessages.size() - 1);

    const std::size_t targetLine = std::max<std::size_t>(16, avgLineBytes);
    std::string buffer;
    buffer.reserve(1024 * 1024);

    std::uint64_t written = 0;
    std::uint64_t lineIdx = 0;
    while (written < totalBytes) {
        const std::string_view level = kLevels[levelDist(rng)];
        const std::string_view msg = kMessages[msgDist(rng)];

        std::string line;
        line.reserve(targetLine + 32);
        line += "2026-12-20T03:00:00Z [";
        line += level;
        line += "] seq=";
        line += std::to_string(lineIdx++);
        line += " ";
        line += msg;
        if (line.size() + 1 < targetLine) {
            line.append(targetLine - line.size() - 1, 'x');
        }
        line.push_back('\n');

        const std::uint64_t remain = totalBytes - written;
        if (line.size() > remain && remain >= 16) {
            line.resize(static_cast<std::size_t>(remain));
            line.back() = '\n';
        } else if (line.size() > remain) {
            line.assign(static_cast<std::size_t>(remain), 'a');
            if (!line.empty()) {
                line.back() = '\n';
            }
        }

        buffer += line;
        written += line.size();

        if (buffer.size() >= (1024 * 1024)) {
            ofs.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            buffer.clear();
            if (!ofs.good()) {
                return false;
            }
        }
    }

    if (!buffer.empty()) {
        ofs.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    }
    return ofs.good();
}

bool SyntheticLogGenerator::generateUtf16Log(const std::filesystem::path& path,
                                             std::uint64_t totalBytes, bool bigEndian,
                                             std::uint64_t seed) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }
    if (totalBytes == 0) {
        return true;
    }

    std::string bom;
    if (bigEndian) {
        bom.push_back(static_cast<char>(0xFE));
        bom.push_back(static_cast<char>(0xFF));
    } else {
        bom.push_back(static_cast<char>(0xFF));
        bom.push_back(static_cast<char>(0xFE));
    }
    ofs.write(bom.data(), static_cast<std::streamsize>(bom.size()));
    std::uint64_t written = bom.size();

    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<std::size_t> levelDist(0, kLevels.size() - 1);
    std::string chunk;
    chunk.reserve(65536);

    std::uint64_t lineIdx = 0;
    while (written + 2 <= totalBytes) {
        const std::string line = "2026-12-20 [" + std::string(kLevels[levelDist(rng)]) +
                                 "] line=" + std::to_string(lineIdx++) + "\n";
        for (char raw : line) {
            const auto ch = static_cast<unsigned char>(raw);
            if (written + 2 > totalBytes) {
                break;
            }
            appendUtf16Unit(chunk, ch, bigEndian);
            written += 2;
        }
        if (chunk.size() >= 65536) {
            ofs.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            chunk.clear();
            if (!ofs.good()) {
                return false;
            }
        }
    }
    if (!chunk.empty()) {
        ofs.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    }
    return ofs.good();
}

bool SyntheticLogGenerator::generateMegaLineJsonLog(const std::filesystem::path& path,
                                                    std::size_t lineBytes, std::uint64_t seed) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }

    const std::string prefix = "{\"seed\":" + std::to_string(seed) + ",\"payload\":\"";
    const std::string suffix = "\"}\n";
    if (lineBytes <= prefix.size() + suffix.size()) {
        ofs << "{\"seed\":" << seed << "}\n";
        return ofs.good();
    }

    const std::size_t payloadBytes = lineBytes - prefix.size() - suffix.size();
    ofs.write(prefix.data(), static_cast<std::streamsize>(prefix.size()));

    constexpr std::string_view kPattern = "abcdefghijklmnopqrstuvwxyz0123456789";
    std::string block;
    block.reserve(65536);
    while (block.size() < 65536) {
        block += kPattern;
    }
    block.resize(65536);

    std::size_t remaining = payloadBytes;
    while (remaining > 0) {
        const std::size_t step = std::min(remaining, block.size());
        ofs.write(block.data(), static_cast<std::streamsize>(step));
        remaining -= step;
        if (!ofs.good()) {
            return false;
        }
    }
    ofs.write(suffix.data(), static_cast<std::streamsize>(suffix.size()));
    return ofs.good();
}

bool SyntheticLogGenerator::generateCompressedArchive(const std::filesystem::path& path,
                                                      const std::string& format,
                                                      std::uint64_t payloadBytes,
                                                      std::uint64_t seed) {
    (void)seed;
    if (format != "gz" && format != "gzip") {
        return false;
    }
    // Emit a valid stored DEFLATE gzip stream containing readable ASCII log data.
    std::vector<std::uint8_t> payload;
    payload.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(payloadBytes, 65536)));
    std::uint64_t idx = 0;
    while (payload.size() < payloadBytes) {
        const std::string line = "[INFO] archive line " + std::to_string(idx++) + "\n";
        for (char c : line) {
            if (payload.size() >= payloadBytes) {
                break;
            }
            payload.push_back(static_cast<std::uint8_t>(c));
        }
    }

    std::vector<std::uint8_t> out = {0x1F, 0x8B, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03};
    std::size_t offset = 0;
    while (offset < payload.size() || offset == 0) {
        const std::size_t rem = payload.size() - offset;
        const std::size_t blockLen = std::min<std::size_t>(rem, 65535);
        const bool isFinal = (offset + blockLen == payload.size());
        out.push_back(isFinal ? 0x01U : 0x00U);
        out.push_back(static_cast<std::uint8_t>(blockLen & 0xFFU));
        out.push_back(static_cast<std::uint8_t>((blockLen >> 8U) & 0xFFU));
        const std::uint16_t nlen =
            static_cast<std::uint16_t>(~static_cast<std::uint16_t>(blockLen));
        out.push_back(static_cast<std::uint8_t>(nlen & 0xFFU));
        out.push_back(static_cast<std::uint8_t>((nlen >> 8U) & 0xFFU));
        out.insert(out.end(), payload.begin() + static_cast<std::ptrdiff_t>(offset),
                   payload.begin() + static_cast<std::ptrdiff_t>(offset + blockLen));
        offset += blockLen;
        if (payload.empty()) {
            break;
        }
    }

    const std::uint32_t crc =
        crc32Update(0xFFFFFFFFU, payload.data(), payload.size()) ^ 0xFFFFFFFFU;
    writeU32Le(out, crc);
    writeU32Le(out, static_cast<std::uint32_t>(payload.size() & 0xFFFFFFFFULL));

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return ofs.good();
}

bool SyntheticLogGenerator::generateHighRatioGzip(const std::filesystem::path& path,
                                                  std::uint64_t uncompressedBytes) {
    return writeHighRatioGzipImpl(path, uncompressedBytes, UINT64_MAX);
}

bool SyntheticLogGenerator::generateTruncatedGzip(const std::filesystem::path& path,
                                                  std::uint64_t uncompressedBytes,
                                                  std::uint64_t cutOffset) {
    return writeHighRatioGzipImpl(path, uncompressedBytes, cutOffset);
}

} // namespace qlogg::test
