// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/DocumentSnapshot.h"
#include "qlogg/core/IByteSource.h"
#include "qlogg/core/Types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <utility>
#include <vector>

namespace qlogg::core {

// Two-tier sparse checkpoint indexer (stride 64 lines, 4096 offsets per 32 KiB page).
// Framing rules:
// - LF-only line delimiter aligned to FramingClass.
// - 0-byte file -> totalLines = 0.
// - Trailing LF does not add an extra empty line.
// - checkpoints[0] starts immediately after any BOM matching the active encoding.
// - Incomplete trailing 2/4-byte code units stay unsplit only after markSourceComplete().
// - Flushes first batch after 16 MiB or 40 ms elapsed (whichever occurs first).
// - Giant lines (> 256 KiB) record framing-aligned 64 KiB intra-line offsets, omitted for
//   stateful CJK encodings (ShiftJis, Gb18030, EucKr).
class LineIndexer {
public:
    using ProgressFn = std::function<void(const std::shared_ptr<const DocumentSnapshot>&)>;

    LineIndexer();
    ~LineIndexer() = default;

    LineIndexer(const LineIndexer&) = delete;
    LineIndexer& operator=(const LineIndexer&) = delete;
    LineIndexer(LineIndexer&&) = delete;
    LineIndexer& operator=(LineIndexer&&) = delete;

    // Indexes source from the beginning (or resumes from trailing partial offset when
    // generation, encoding, and framing match the current state).
    Result<> start(IByteSource& source, EncodingId encoding, FramingClass framing,
                   ContentGeneration generation, ProgressFn onProgress, std::stop_token stopToken);

    [[nodiscard]] std::shared_ptr<const DocumentSnapshot> snapshot() const;

    // Marks the underlying source complete (EOF reached) and exposes any trailing partial line.
    void markSourceComplete();

    // Returns [startByte, endByte) for line inside snap (endByte is next line start, including
    // trailing LF delimiter when present, or snap.indexedBytes for an unterminated final line).
    [[nodiscard]] std::pair<ByteOffset, ByteOffset> lineByteRange(const DocumentSnapshot& snap,
                                                                  LineNumber line) const;

    struct LineReadResult {
        ByteOffset startByte = 0;
        ByteOffset endByte = 0;
        std::size_t fullRawBytes = 0;
        bool truncatedToWindow = false;
        std::vector<std::byte> bytes;
    };

    // Fused line range lookup and raw-byte read. Avoids a second IByteSource::readSpan() when
    // the line terminates inside the 64 KiB intra-checkpoint scan buffer and fits within
    // kStage2FullLineMaxBytes.
    [[nodiscard]] LineReadResult readLineRaw(const DocumentSnapshot& snap, LineNumber line,
                                             std::size_t windowStartByte = 0,
                                             std::size_t windowMaxBytes = 0) const;

    // Resets internal index state for truncation, rotation, or encoding override.
    void reset(ContentGeneration generation, EncodingId encoding, FramingClass framing);

    // Exposes cached source pointer used by lineByteRange for intra-checkpoint scanning.
    // May be null if not yet started or after reset(); callers with a snapshot should keep
    // their IByteSource alive when resolving arbitrary lines within a checkpoint block.
    void setSource(IByteSource* source) noexcept;

private:
    void resetLocked(ContentGeneration generation, EncodingId encoding, FramingClass framing);
    void publishLocked(const ProgressFn& onProgress, bool force);
    void ensurePageCapacityLocked(std::size_t checkpointIndex);
    void setCheckpointLocked(std::size_t checkpointIndex, ByteOffset offset);
    void finalizeTrailingPartialLineLocked();

    mutable std::mutex mutex_;
    IByteSource* source_ = nullptr;
    ContentGeneration generation_ = 0;
    SnapshotEpoch epoch_ = 0;
    EncodingId encoding_ = EncodingId::Utf8;
    FramingClass framing_ = FramingClass::AsciiSuperset;
    std::size_t bomBytes_ = 0;
    bool bomChecked_ = false;
    bool isSourceComplete_ = false;

    std::uint64_t indexedBytes_ = 0;
    std::size_t pendingCarryLen_ = 0;
    LineNumber completedLines_ = 0;
    ByteOffset currentLineStart_ = 0;
    bool currentLineHasBytes_ = false;

    // Mutable tail page for incremental appends; cloned as immutable on publish.
    std::vector<std::shared_ptr<const CheckpointPage>> pages_;
    std::shared_ptr<CheckpointPage> mutableTailPage_;
    std::size_t mutableTailPageIdx_ = static_cast<std::size_t>(-1);

    std::shared_ptr<GiantLineOffsetMap> giantLineOffsetsMutable_;
    bool giantMapDirty_ = false;
    std::shared_ptr<const GiantLineOffsetMap> giantLineOffsetsPublished_;

    std::vector<ByteOffset> currentGiantOffsets_;
    ByteOffset nextGiantTarget_ = 0;

    std::shared_ptr<const DocumentSnapshot> publishedSnapshot_;
};

} // namespace qlogg::core
