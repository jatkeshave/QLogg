// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace qlogg::core {

inline constexpr std::size_t kSha256DigestBytes = 32U;
inline constexpr std::size_t kSha256HexChars = 64U;

// Self-contained FIPS 180-4 SHA-256 implementation with zero OpenSSL or Qt linkage.
class Sha256 {
public:
    Sha256() noexcept;

    void reset() noexcept;
    void update(std::span<const std::byte> data) noexcept;
    void update(std::string_view data) noexcept;

    [[nodiscard]] std::array<std::uint8_t, kSha256DigestBytes> finalize() noexcept;
    [[nodiscard]] std::string finalizeHex();

private:
    void processBlock(const std::uint8_t* block) noexcept;

    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> buffer_{};
    std::size_t bufferLen_ = 0U;
    std::uint64_t totalBits_ = 0ULL;
};

[[nodiscard]] std::array<std::uint8_t, kSha256DigestBytes>
sha256Digest(std::span<const std::byte> input) noexcept;

[[nodiscard]] std::array<std::uint8_t, kSha256DigestBytes>
sha256Digest(std::string_view input) noexcept;

[[nodiscard]] std::string sha256Hex(std::string_view input);

// Computes lowercase hex SHA-256 prefix of input, clamping hexChars to [1, 64].
[[nodiscard]] std::string sha256HexPrefix(std::string_view input, std::size_t hexChars = 16U);

} // namespace qlogg::core
