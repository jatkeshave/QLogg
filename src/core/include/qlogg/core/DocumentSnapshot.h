// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/Types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace qlogg::core {

static_assert(sizeof(ByteOffset) == 8, "ByteOffset must be 64-bit.");

struct CheckpointPage {
    std::array<ByteOffset, kCheckpointPageSize> offsets{};
};

using GiantLineOffsetMap = std::unordered_map<LineNumber, std::vector<ByteOffset>>;

// Immutable segmented sparse checkpoint snapshot published at 15-30 Hz.
// giantLineOffsets is wrapped in shared_ptr<const ...> so frequent publishes never deep-copy
// giant-line intra-line seek arrays.
struct DocumentSnapshot {
    ContentGeneration generation = 0;
    SnapshotEpoch epoch = 0;
    std::uint64_t indexedBytes = 0;
    LineNumber totalLines = 0;
    bool isSourceComplete = false;
    EncodingId encoding = EncodingId::Utf8;
    FramingClass framing = FramingClass::AsciiSuperset;
    std::size_t bomBytes = 0;
    std::vector<std::shared_ptr<const CheckpointPage>> pages;
    std::shared_ptr<const GiantLineOffsetMap> giantLineOffsets;

    [[nodiscard]] ByteOffset checkpointOffset(std::size_t checkpointIndex) const noexcept {
        const std::size_t pageIdx = checkpointIndex / kCheckpointPageSize;
        const std::size_t slotIdx = checkpointIndex % kCheckpointPageSize;
        if (pageIdx >= pages.size() || pages[pageIdx] == nullptr) {
            return 0;
        }
        return pages[pageIdx]->offsets[slotIdx];
    }
};

} // namespace qlogg::core
