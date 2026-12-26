// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/Types.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace qlogg::core {

class ISequentialCursor {
public:
    virtual ~ISequentialCursor() = default;

    virtual Result<std::size_t> readNext(std::span<std::byte> out) = 0;
    [[nodiscard]] virtual ByteOffset position() const = 0;
};

class IByteSource {
public:
    virtual ~IByteSource() = default;

    [[nodiscard]] virtual std::uint64_t size() const = 0;
    virtual Result<std::uint64_t> refreshSize() = 0;
    virtual Result<std::size_t> readSpan(ByteOffset offset, std::span<std::byte> out) = 0;
    virtual Result<std::shared_ptr<const ChunkBuffer>> readChunk(ByteOffset alignedOffset) = 0;
    virtual Result<std::unique_ptr<ISequentialCursor>>
    openSequentialCursor(ByteOffset startOffset) = 0;
    virtual Result<> reopenHostPath() = 0;
    virtual Result<> reopenFromDirectory(int dirFd, const char* basename) = 0;
    [[nodiscard]] virtual FileIdentity fileIdentity() const = 0;
};

} // namespace qlogg::core
