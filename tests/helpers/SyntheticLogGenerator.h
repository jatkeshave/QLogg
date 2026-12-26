// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace qlogg::test {

class SyntheticLogGenerator {
public:
    // Generates a seeded UTF-8 log with realistic severity tags (ERROR/FATAL/timeout/WARN/INFO/
    // DEBUG) and line lengths centered around avgLineBytes (minimum 64 B lines when requested).
    static bool generateUtf8Log(const std::filesystem::path& path, std::uint64_t totalBytes,
                                std::size_t avgLineBytes, std::uint64_t seed);

    // Generates a seeded UTF-16 (LE or BE) log with matching BOM prefix.
    static bool generateUtf16Log(const std::filesystem::path& path, std::uint64_t totalBytes,
                                 bool bigEndian, std::uint64_t seed);

    // Generates a single-line JSON payload log of approximately lineBytes plus trailing LF.
    static bool generateMegaLineJsonLog(const std::filesystem::path& path, std::size_t lineBytes,
                                        std::uint64_t seed);

    // Generates a compressed archive file for supported formats ("gz").
    static bool generateCompressedArchive(const std::filesystem::path& path,
                                          const std::string& format, std::uint64_t payloadBytes,
                                          std::uint64_t seed);

    // Generates a valid RFC 1952 gzip stream encoding uncompressedBytes of zeros at >200:1 ratio.
    static bool generateHighRatioGzip(const std::filesystem::path& path,
                                      std::uint64_t uncompressedBytes);

    // Generates a valid gzip stream and truncates it to cutOffset bytes.
    static bool generateTruncatedGzip(const std::filesystem::path& path,
                                      std::uint64_t uncompressedBytes, std::uint64_t cutOffset);
};

} // namespace qlogg::test
