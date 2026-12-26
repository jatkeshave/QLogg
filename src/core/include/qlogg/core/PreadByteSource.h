// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/IByteSource.h"
#include "qlogg/core/Types.h"

#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace qlogg::core {

// POSIX pread()-backed IByteSource.
// Primary fd uses POSIX_FADV_NORMAL for random-access ChunkCacheCoordinator reads.
// Bulk sequential scans share at most one read-only POSIX_FADV_SEQUENTIAL fd wrapped in
// std::shared_ptr<const UniqueFd> so unlinked fds drain cleanly once active cursors exit.
class PreadByteSource final : public IByteSource {
public:
    PreadByteSource(std::string path, TabId tabId, ChunkCacheCoordinator& cache);
    ~PreadByteSource() override = default;

    PreadByteSource(const PreadByteSource&) = delete;
    PreadByteSource& operator=(const PreadByteSource&) = delete;
    PreadByteSource(PreadByteSource&&) = delete;
    PreadByteSource& operator=(PreadByteSource&&) = delete;

    static Result<std::unique_ptr<PreadByteSource>> open(std::string path, TabId tabId,
                                                         ChunkCacheCoordinator& cache);

    [[nodiscard]] std::uint64_t size() const override;
    Result<std::uint64_t> refreshSize() override;
    Result<std::size_t> readSpan(ByteOffset offset, std::span<std::byte> out) override;
    Result<std::shared_ptr<const ChunkBuffer>> readChunk(ByteOffset alignedOffset) override;
    Result<std::unique_ptr<ISequentialCursor>>
    openSequentialCursor(ByteOffset startOffset) override;
    Result<> reopenHostPath() override;
    Result<> reopenFromDirectory(int dirFd, const char* basename) override;
    [[nodiscard]] FileIdentity fileIdentity() const override;

    [[nodiscard]] std::string_view path() const noexcept;
    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] Error lastOpenError() const;
    [[nodiscard]] std::weak_ptr<const UniqueFd> sequentialFdWeakForTesting() const;

private:
    Result<> installOpenedFdLocked(UniqueFd fd);
    Result<std::shared_ptr<const UniqueFd>> acquirePrimaryFd();

    std::string path_;
    TabId tabId_ = 0;
    ChunkCacheCoordinator& cache_;

    mutable std::mutex mutex_;
    std::shared_ptr<const UniqueFd> primaryFd_;
    std::shared_ptr<const UniqueFd> sequentialFd_;
    FileIdentity identity_{};
    Error lastOpenError_{};
};

} // namespace qlogg::core
