// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/StagingDir.h"
#include "qlogg/core/Types.h"

#include <cstdint>
#include <functional>
#include <stop_token>
#include <unistd.h>

namespace qlogg::core {

// Spools piped stdin into a StagingDir-managed content.log while enforcing free-space reserve
// (>= 512 MiB) and total byte cap (4 GiB). Preserves >= 1 complete line on cap/low-disk breach
// with a warning notice; unlinks staging files only when zero complete lines were written or
// on cancellation.
class StdinSpooler {
public:
    static constexpr int kTtyExitCode = 2;

    using ProgressFn = std::function<void(std::uint64_t bytesWritten, bool isComplete)>;
    using IsTtyFn = std::function<bool(int)>;
    using ReadyFn = std::function<void(const std::filesystem::path& contentPath)>;

    [[nodiscard]] static bool isInteractiveTty(int fd = STDIN_FILENO) noexcept;

    // Spools bytes from fd into a staged content.log.
    // Returns ErrorCode::InvalidInput when fd refers to an interactive TTY.
    // Returns an empty 0-byte StagedHandle when fd hits immediate EOF.
    static Result<StagedHandle> spool(int fd, const StagingOptions& options, ProgressFn onProgress,
                                      std::stop_token stopToken, IsTtyFn isTtyFn = {},
                                      ReadyFn onReady = {});
};

} // namespace qlogg::core
