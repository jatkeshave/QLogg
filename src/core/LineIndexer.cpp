// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/LineIndexer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>

namespace qlogg::core {
namespace {

constexpr std::uint64_t kFirstFlushBytes = 16ULL * 1024ULL * 1024ULL;
constexpr auto kFirstFlushDuration = std::chrono::milliseconds(40);
constexpr auto kProgressFlushInterval = std::chrono::milliseconds(33);
constexpr std::size_t kScanBufferBytes = 4ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMinScanBufferBytes = 64ULL * 1024ULL;

constexpr std::size_t unitSizeForFraming(FramingClass framing) noexcept {
    switch (framing) {
    case FramingClass::AsciiSuperset:
        return 1;
    case FramingClass::Utf16Le:
    case FramingClass::Utf16Be:
        return 2;
    case FramingClass::Utf32Le:
    case FramingClass::Utf32Be:
        return 4;
    }
    return 1;
}

bool isLfUnit(const std::byte* ptr, FramingClass framing) noexcept {
    const auto b0 = static_cast<std::uint8_t>(ptr[0]);
    switch (framing) {
    case FramingClass::AsciiSuperset:
        return b0 == 0x0AU;
    case FramingClass::Utf16Le:
        return b0 == 0x0AU && static_cast<std::uint8_t>(ptr[1]) == 0x00U;
    case FramingClass::Utf16Be:
        return b0 == 0x00U && static_cast<std::uint8_t>(ptr[1]) == 0x0AU;
    case FramingClass::Utf32Le:
        return b0 == 0x0AU && static_cast<std::uint8_t>(ptr[1]) == 0x00U &&
               static_cast<std::uint8_t>(ptr[2]) == 0x00U &&
               static_cast<std::uint8_t>(ptr[3]) == 0x00U;
    case FramingClass::Utf32Be:
        return b0 == 0x00U && static_cast<std::uint8_t>(ptr[1]) == 0x00U &&
               static_cast<std::uint8_t>(ptr[2]) == 0x00U &&
               static_cast<std::uint8_t>(ptr[3]) == 0x0AU;
    }
    return false;
}

std::size_t alignIntraLineOffset(std::span<const std::byte> data, std::size_t offset,
                                 EncodingId encoding, FramingClass framing) noexcept {
    if (offset >= data.size()) {
        return offset;
    }
    if (encoding == EncodingId::Utf8) {
        std::size_t pos = offset;
        std::size_t steps = 0;
        while (pos < data.size() && steps < 3) {
            const auto b = static_cast<std::uint8_t>(data[pos]);
            if ((b & 0xC0U) != 0x80U) {
                break;
            }
            ++pos;
            ++steps;
        }
        return pos;
    }
    if (framing == FramingClass::Utf16Le || framing == FramingClass::Utf16Be) {
        if (offset + 1 < data.size()) {
            const auto b0 = static_cast<std::uint8_t>(data[offset]);
            const auto b1 = static_cast<std::uint8_t>(data[offset + 1]);
            const std::uint16_t unit =
                (framing == FramingClass::Utf16Be)
                    ? static_cast<std::uint16_t>((static_cast<std::uint16_t>(b0) << 8U) | b1)
                    : static_cast<std::uint16_t>((static_cast<std::uint16_t>(b1) << 8U) | b0);
            if (unit >= 0xDC00U && unit <= 0xDFFFU && offset + 2 < data.size()) {
                return offset + 2;
            }
        }
        return offset;
    }
    return offset;
}

} // namespace

LineIndexer::LineIndexer() {
    resetLocked(0, EncodingId::Utf8, FramingClass::AsciiSuperset);
}

void LineIndexer::reset(ContentGeneration generation, EncodingId encoding, FramingClass framing) {
    std::lock_guard<std::mutex> lock(mutex_);
    resetLocked(generation, encoding, framing);
}

void LineIndexer::setSource(IByteSource* source) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    source_ = source;
}

void LineIndexer::resetLocked(ContentGeneration generation, EncodingId encoding,
                              FramingClass framing) {
    generation_ = generation;
    epoch_ = 0;
    encoding_ = encoding;
    framing_ = framing;
    bomBytes_ = 0;
    bomChecked_ = false;
    isSourceComplete_ = false;
    indexedBytes_ = 0;
    pendingCarryLen_ = 0;
    completedLines_ = 0;
    currentLineStart_ = 0;
    currentLineHasBytes_ = false;

    pages_.clear();
    mutableTailPage_ = std::make_shared<CheckpointPage>();
    mutableTailPageIdx_ = 0;
    pages_.push_back(mutableTailPage_);
    mutableTailPage_->offsets[0] = 0;

    giantLineOffsetsMutable_.reset();
    giantMapDirty_ = false;
    giantLineOffsetsPublished_.reset();
    currentGiantOffsets_.clear();
    nextGiantTarget_ = 0;

    auto snap = std::make_shared<DocumentSnapshot>();
    snap->generation = generation_;
    snap->epoch = epoch_;
    snap->indexedBytes = 0;
    snap->totalLines = 0;
    snap->isSourceComplete = false;
    snap->encoding = encoding_;
    snap->framing = framing_;
    snap->bomBytes = 0;
    snap->pages.push_back(std::make_shared<const CheckpointPage>(*mutableTailPage_));
    publishedSnapshot_ = std::move(snap);
}

void LineIndexer::ensurePageCapacityLocked(std::size_t checkpointIndex) {
    const std::size_t pageIdx = checkpointIndex / kCheckpointPageSize;
    while (pages_.size() <= pageIdx) {
        if (mutableTailPage_ != nullptr && mutableTailPageIdx_ < pages_.size()) {
            // Freeze previous tail page as immutable before allocating a new tail page.
            pages_[mutableTailPageIdx_] = std::make_shared<const CheckpointPage>(*mutableTailPage_);
        }
        mutableTailPage_ = std::make_shared<CheckpointPage>();
        mutableTailPageIdx_ = pages_.size();
        pages_.push_back(mutableTailPage_);
    }
}

void LineIndexer::setCheckpointLocked(std::size_t checkpointIndex, ByteOffset offset) {
    ensurePageCapacityLocked(checkpointIndex);
    const std::size_t pageIdx = checkpointIndex / kCheckpointPageSize;
    const std::size_t slotIdx = checkpointIndex % kCheckpointPageSize;
    if (pageIdx == mutableTailPageIdx_ && mutableTailPage_ != nullptr) {
        mutableTailPage_->offsets[slotIdx] = offset;
    } else {
        auto copy = std::make_shared<CheckpointPage>(*pages_[pageIdx]);
        copy->offsets[slotIdx] = offset;
        pages_[pageIdx] = std::move(copy);
    }
}

void LineIndexer::publishLocked(const ProgressFn& onProgress, bool force) {
    if (!force && publishedSnapshot_ != nullptr &&
        publishedSnapshot_->indexedBytes == indexedBytes_ &&
        publishedSnapshot_->totalLines ==
            (isSourceComplete_ && currentLineHasBytes_ ? completedLines_ + 1 : completedLines_) &&
        publishedSnapshot_->isSourceComplete == isSourceComplete_) {
        return;
    }

    ++epoch_;
    auto snap = std::make_shared<DocumentSnapshot>();
    snap->generation = generation_;
    snap->epoch = epoch_;
    snap->indexedBytes = indexedBytes_;
    snap->totalLines =
        (isSourceComplete_ && currentLineHasBytes_) ? (completedLines_ + 1) : completedLines_;
    snap->isSourceComplete = isSourceComplete_;
    snap->encoding = encoding_;
    snap->framing = framing_;
    snap->bomBytes = bomBytes_;
    snap->pages = pages_;

    // Clone only the mutable tail page so older immutable pages share zero-copy.
    if (mutableTailPage_ != nullptr && mutableTailPageIdx_ < snap->pages.size()) {
        snap->pages[mutableTailPageIdx_] =
            std::make_shared<const CheckpointPage>(*mutableTailPage_);
    }

    if (giantMapDirty_ && giantLineOffsetsMutable_ != nullptr) {
        giantLineOffsetsPublished_ =
            std::make_shared<const GiantLineOffsetMap>(*giantLineOffsetsMutable_);
        giantMapDirty_ = false;
    }
    snap->giantLineOffsets = giantLineOffsetsPublished_;
    publishedSnapshot_ = snap;

    if (onProgress) {
        onProgress(snap);
    }
}

Result<> LineIndexer::start(IByteSource& source, EncodingId encoding, FramingClass framing,
                            ContentGeneration generation, ProgressFn onProgress,
                            std::stop_token stopToken) {
    ByteOffset resumeOffset = 0;
    bool needBomCheck = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        source_ = &source;
        if (generation != generation_ || encoding != encoding_ || framing != framing_) {
            resetLocked(generation, encoding, framing);
        }
        needBomCheck = !bomChecked_;
        resumeOffset = indexedBytes_;
        pendingCarryLen_ = 0;
    }

    if (needBomCheck) {
        std::array<std::byte, 4> prefix{};
        Result<std::size_t> bomRead = source.readSpan(0, prefix);
        if (!isOk(bomRead)) {
            return getError(bomRead);
        }
        const std::size_t readLen = std::get<std::size_t>(bomRead);
        const std::size_t detectedBom =
            matchingBomLength(encoding, std::span<const std::byte>(prefix.data(), readLen));

        std::lock_guard<std::mutex> lock(mutex_);
        bomBytes_ = detectedBom;
        bomChecked_ = true;
        indexedBytes_ = detectedBom;
        currentLineStart_ = detectedBom;
        currentLineHasBytes_ = false;
        setCheckpointLocked(0, detectedBom);
        resumeOffset = detectedBom;
    }

    const std::size_t unitSize = unitSizeForFraming(framing);
    const bool recordGiantLines = !isStatefulCjkEncoding(encoding);

    // Align readStart down to unitSize relative to bomBytes_ so incomplete trailing code units
    // written during live streaming are re-read cleanly once complete.
    ByteOffset readStart = resumeOffset;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (unitSize > 1 && resumeOffset > bomBytes_) {
            const std::uint64_t rel = resumeOffset - bomBytes_;
            readStart = resumeOffset - (rel % unitSize);
        }
    }

    Result<std::unique_ptr<ISequentialCursor>> cursorRes = source.openSequentialCursor(readStart);
    if (!isOk(cursorRes)) {
        return getError(cursorRes);
    }
    std::unique_ptr<ISequentialCursor> cursor =
        std::get<std::unique_ptr<ISequentialCursor>>(std::move(cursorRes));

    const std::uint64_t knownSize = source.size();
    const std::size_t bufCap = static_cast<std::size_t>(
        std::clamp<std::uint64_t>(knownSize, kMinScanBufferBytes, kScanBufferBytes));
    std::vector<std::byte> buffer(bufCap);

    const auto startTime = std::chrono::steady_clock::now();
    auto lastFlushTime = startTime;
    bool firstFlushDone = false;
    std::uint64_t bytesScannedThisCall = 0;
    bool cancelled = false;

    std::size_t carryLen = 0;
    ByteOffset bufBaseOffset = readStart;

    LineNumber localCompletedLines = 0;
    ByteOffset localCurrentLineStart = 0;
    bool localCurrentLineHasBytes = false;
    std::vector<ByteOffset> localCurrentGiantOffsets;
    ByteOffset localNextGiantTarget = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        localCompletedLines = completedLines_;
        localCurrentLineStart = currentLineStart_;
        localCurrentLineHasBytes = currentLineHasBytes_;
        localCurrentGiantOffsets = currentGiantOffsets_;
        localNextGiantTarget = nextGiantTarget_;
    }

    std::vector<std::pair<std::size_t, ByteOffset>> localCheckpoints;
    localCheckpoints.reserve(1024);
    std::vector<std::pair<LineNumber, std::vector<ByteOffset>>> localGiants;

    auto appendGiantOffsetsForSegment = [&](std::span<const std::byte> data, std::size_t segStart,
                                            std::size_t segEnd) {
        if (!recordGiantLines || segEnd <= segStart) {
            return;
        }
        const ByteOffset segEndOffset = bufBaseOffset + segEnd;
        if (segEndOffset - localCurrentLineStart < kGiantLineStrideBytes) {
            return;
        }
        if (localNextGiantTarget == 0) {
            localNextGiantTarget = localCurrentLineStart + kGiantLineStrideBytes;
        }
        while (localNextGiantTarget < segEndOffset) {
            std::size_t posInBuf =
                (localNextGiantTarget > bufBaseOffset)
                    ? static_cast<std::size_t>(localNextGiantTarget - bufBaseOffset)
                    : 0U;
            if (posInBuf < segStart) {
                posInBuf = segStart;
            }
            if (unitSize > 1) {
                const std::size_t rel = posInBuf - segStart;
                posInBuf = segStart + ((rel + unitSize - 1U) / unitSize) * unitSize;
                if (posInBuf >= segEnd) {
                    break;
                }
            }
            const std::size_t alignedPos = alignIntraLineOffset(data, posInBuf, encoding, framing);
            const ByteOffset snappedOffset = bufBaseOffset + alignedPos;
            if (localCurrentGiantOffsets.empty() ||
                snappedOffset > localCurrentGiantOffsets.back()) {
                localCurrentGiantOffsets.push_back(snappedOffset);
            }
            localNextGiantTarget = bufBaseOffset + posInBuf + kGiantLineStrideBytes;
        }
    };

    while (true) {
        if (stopToken.stop_requested()) {
            cancelled = true;
            break;
        }

        const std::span<std::byte> readDst(buffer.data() + carryLen, buffer.size() - carryLen);
        Result<std::size_t> readRes = cursor->readNext(readDst);
        if (!isOk(readRes)) {
            return getError(readRes);
        }
        const std::size_t nRead = std::get<std::size_t>(readRes);
        if (nRead == 0) {
            break;
        }

        const std::size_t totalInBuf = carryLen + nRead;
        const std::size_t alignedLen = (totalInBuf / unitSize) * unitSize;
        const std::size_t newCarryLen = totalInBuf - alignedLen;

        if (alignedLen > 0) {
            localCheckpoints.clear();
            localGiants.clear();
            const std::span<const std::byte> data(buffer.data(), alignedLen);

            if (framing == FramingClass::AsciiSuperset) {
                const auto* base = reinterpret_cast<const unsigned char*>(buffer.data());
                std::size_t pos = 0;
                while (pos < alignedLen) {
                    const void* found = std::memchr(base + pos, '\n', alignedLen - pos);
                    if (found == nullptr) {
                        localCurrentLineHasBytes = true;
                        appendGiantOffsetsForSegment(data, pos, alignedLen);
                        break;
                    }
                    const std::size_t lfPos =
                        static_cast<std::size_t>(static_cast<const unsigned char*>(found) - base);
                    const ByteOffset unitEnd = bufBaseOffset + lfPos + 1U;
                    const ByteOffset lineLen = unitEnd - localCurrentLineStart;
                    if (recordGiantLines && lineLen >= kGiantLineStrideBytes) {
                        appendGiantOffsetsForSegment(data, pos, lfPos);
                    }
                    if (recordGiantLines && lineLen > kGiantLineThresholdBytes &&
                        !localCurrentGiantOffsets.empty()) {
                        localGiants.emplace_back(localCompletedLines,
                                                 std::move(localCurrentGiantOffsets));
                        localCurrentGiantOffsets.clear();
                    } else if (!localCurrentGiantOffsets.empty()) {
                        localCurrentGiantOffsets.clear();
                    }

                    ++localCompletedLines;
                    localCurrentLineStart = unitEnd;
                    localCurrentLineHasBytes = false;
                    localNextGiantTarget = 0;

                    if ((static_cast<std::size_t>(localCompletedLines) % kCheckpointStride) == 0) {
                        const std::size_t cpIdx =
                            static_cast<std::size_t>(localCompletedLines) / kCheckpointStride;
                        localCheckpoints.emplace_back(cpIdx, unitEnd);
                    }
                    pos = lfPos + 1U;
                }
            } else {
                for (std::size_t pos = 0; pos + unitSize <= alignedLen; pos += unitSize) {
                    const ByteOffset unitStart = bufBaseOffset + pos;
                    const ByteOffset unitEnd = unitStart + unitSize;
                    localCurrentLineHasBytes = true;

                    if (isLfUnit(buffer.data() + pos, framing)) {
                        const ByteOffset lineLen = unitEnd - localCurrentLineStart;
                        if (recordGiantLines && lineLen > kGiantLineThresholdBytes &&
                            !localCurrentGiantOffsets.empty()) {
                            localGiants.emplace_back(localCompletedLines,
                                                     std::move(localCurrentGiantOffsets));
                            localCurrentGiantOffsets.clear();
                        } else if (!localCurrentGiantOffsets.empty()) {
                            localCurrentGiantOffsets.clear();
                        }

                        ++localCompletedLines;
                        localCurrentLineStart = unitEnd;
                        localCurrentLineHasBytes = false;
                        localNextGiantTarget = 0;

                        if ((static_cast<std::size_t>(localCompletedLines) % kCheckpointStride) ==
                            0) {
                            const std::size_t cpIdx =
                                static_cast<std::size_t>(localCompletedLines) / kCheckpointStride;
                            localCheckpoints.emplace_back(cpIdx, unitEnd);
                        }
                        continue;
                    }

                    if (recordGiantLines) {
                        if (localNextGiantTarget == 0) {
                            localNextGiantTarget = localCurrentLineStart + kGiantLineStrideBytes;
                        }
                        if (unitStart >= localNextGiantTarget) {
                            const std::size_t alignedPos =
                                alignIntraLineOffset(data, pos, encoding, framing);
                            const ByteOffset snappedOffset = bufBaseOffset + alignedPos;
                            if (localCurrentGiantOffsets.empty() ||
                                snappedOffset > localCurrentGiantOffsets.back()) {
                                localCurrentGiantOffsets.push_back(snappedOffset);
                            }
                            localNextGiantTarget = unitStart + kGiantLineStrideBytes;
                        }
                    }
                }
            }

            std::shared_ptr<const DocumentSnapshot> snapCopy;
            bool shouldFlush = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (const auto& [cpIdx, cpOffset] : localCheckpoints) {
                    setCheckpointLocked(cpIdx, cpOffset);
                }
                if (!localGiants.empty()) {
                    if (giantLineOffsetsMutable_ == nullptr) {
                        giantLineOffsetsMutable_ = std::make_shared<GiantLineOffsetMap>();
                    }
                    for (auto& [giantLine, offsets] : localGiants) {
                        (*giantLineOffsetsMutable_)[giantLine] = std::move(offsets);
                    }
                    giantMapDirty_ = true;
                }
                completedLines_ = localCompletedLines;
                currentLineStart_ = localCurrentLineStart;
                currentLineHasBytes_ = localCurrentLineHasBytes;
                currentGiantOffsets_ = localCurrentGiantOffsets;
                nextGiantTarget_ = localNextGiantTarget;
                indexedBytes_ = bufBaseOffset + alignedLen;
                pendingCarryLen_ = 0;
                bytesScannedThisCall += alignedLen;

                const auto now = std::chrono::steady_clock::now();
                if (!firstFlushDone) {
                    if (bytesScannedThisCall >= kFirstFlushBytes ||
                        (now - startTime) >= kFirstFlushDuration) {
                        firstFlushDone = true;
                        lastFlushTime = now;
                        shouldFlush = true;
                    }
                } else if ((now - lastFlushTime) >= kProgressFlushInterval) {
                    lastFlushTime = now;
                    shouldFlush = true;
                }

                if (shouldFlush) {
                    publishLocked(nullptr, true);
                    snapCopy = publishedSnapshot_;
                }
            }

            if (shouldFlush && onProgress && snapCopy != nullptr) {
                onProgress(snapCopy);
            }
        }

        if (newCarryLen > 0) {
            std::memmove(buffer.data(), buffer.data() + alignedLen, newCarryLen);
            std::lock_guard<std::mutex> lock(mutex_);
            // When incomplete trailing 2/4-byte code units sit at EOF, record their raw end
            // only if markSourceComplete() has already been called.
            if (isSourceComplete_) {
                indexedBytes_ = bufBaseOffset + alignedLen + newCarryLen;
                currentLineHasBytes_ = (indexedBytes_ > currentLineStart_);
                pendingCarryLen_ = 0;
            } else {
                pendingCarryLen_ = newCarryLen;
            }
        }
        carryLen = newCarryLen;
        bufBaseOffset += alignedLen;
    }

    if (cancelled) {
        return makeError(ErrorCode::Cancelled, "Line indexing cancelled.");
    }

    // Track exact raw bytes seen at EOF for incomplete trailing UTF-16/UTF-32 code units.
    std::shared_ptr<const DocumentSnapshot> finalSnap;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (carryLen > 0) {
            if (isSourceComplete_) {
                indexedBytes_ = bufBaseOffset + carryLen;
                currentLineHasBytes_ = (indexedBytes_ > currentLineStart_);
                pendingCarryLen_ = 0;
            } else {
                pendingCarryLen_ = carryLen;
            }
        }
        publishLocked(nullptr, true);
        finalSnap = publishedSnapshot_;
    }
    if (onProgress && finalSnap != nullptr) {
        onProgress(finalSnap);
    }
    return std::monostate{};
}

std::shared_ptr<const DocumentSnapshot> LineIndexer::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return publishedSnapshot_;
}

void LineIndexer::finalizeTrailingPartialLineLocked() {
    // Only finalize trailing incomplete code-unit bytes already read by start().
    if (pendingCarryLen_ > 0) {
        indexedBytes_ += pendingCarryLen_;
        pendingCarryLen_ = 0;
    }
    currentLineHasBytes_ = (indexedBytes_ > currentLineStart_);

    if (currentLineHasBytes_ && !isStatefulCjkEncoding(encoding_)) {
        const ByteOffset lineLen = indexedBytes_ - currentLineStart_;
        if (lineLen > kGiantLineThresholdBytes && !currentGiantOffsets_.empty()) {
            if (giantLineOffsetsMutable_ == nullptr) {
                giantLineOffsetsMutable_ = std::make_shared<GiantLineOffsetMap>();
            }
            (*giantLineOffsetsMutable_)[completedLines_] = std::move(currentGiantOffsets_);
            currentGiantOffsets_.clear();
            giantMapDirty_ = true;
        }
    }
}

void LineIndexer::markSourceComplete() {
    std::lock_guard<std::mutex> lock(mutex_);
    isSourceComplete_ = true;
    finalizeTrailingPartialLineLocked();
    publishLocked(nullptr, true);
}

std::pair<ByteOffset, ByteOffset> LineIndexer::lineByteRange(const DocumentSnapshot& snap,
                                                             LineNumber line) const {
    if (line < 0 || line >= snap.totalLines || snap.totalLines <= 0) {
        return {0, 0};
    }

    const std::size_t cpIdx = static_cast<std::size_t>(line) / kCheckpointStride;
    const std::size_t intraLine = static_cast<std::size_t>(line) % kCheckpointStride;
    const ByteOffset cpStart = snap.checkpointOffset(cpIdx);

    const std::size_t nextCpIdx = cpIdx + 1;
    const LineNumber nextCpLine = static_cast<LineNumber>(nextCpIdx * kCheckpointStride);
    const ByteOffset blockEnd =
        (nextCpLine < snap.totalLines && (nextCpIdx / kCheckpointPageSize) < snap.pages.size())
            ? snap.checkpointOffset(nextCpIdx)
            : snap.indexedBytes;

    // Fast path: exact checkpoint boundary for a single-line block or EOF.
    if (intraLine == 0 && (line + 1 == snap.totalLines) &&
        (nextCpLine > snap.totalLines || blockEnd == snap.indexedBytes)) {
        return {cpStart, snap.indexedBytes};
    }

    IByteSource* src = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        src = source_;
    }
    if (src == nullptr) {
        return {cpStart, blockEnd};
    }

    const std::size_t unitSize = unitSizeForFraming(snap.framing);
    ByteOffset scanPos = cpStart;
    std::size_t currentIntra = 0;
    ByteOffset targetStart = cpStart;
    bool haveStart = (intraLine == 0);

    std::array<std::byte, 65536> buf{};
    std::size_t carry = 0;

    while (scanPos < blockEnd) {
        const std::uint64_t remaining = blockEnd - scanPos;
        const std::size_t toRead =
            static_cast<std::size_t>(std::min<std::uint64_t>(buf.size() - carry, remaining));
        if (toRead == 0) {
            break;
        }
        Result<std::size_t> readRes =
            src->readSpan(scanPos, std::span<std::byte>(buf.data() + carry, toRead));
        if (!isOk(readRes)) {
            break;
        }
        const std::size_t nRead = std::get<std::size_t>(readRes);
        if (nRead == 0) {
            break;
        }
        const std::size_t total = carry + nRead;
        const std::size_t aligned = (total / unitSize) * unitSize;
        const ByteOffset baseOffset = scanPos - carry;

        if (snap.framing == FramingClass::AsciiSuperset) {
            const auto* base = reinterpret_cast<const unsigned char*>(buf.data());
            std::size_t pos = 0;
            while (pos < aligned) {
                const void* found = std::memchr(base + pos, '\n', aligned - pos);
                if (found == nullptr) {
                    break;
                }
                const std::size_t lfPos =
                    static_cast<std::size_t>(static_cast<const unsigned char*>(found) - base);
                const ByteOffset lineEnd = baseOffset + lfPos + 1U;
                if (haveStart && currentIntra == intraLine) {
                    return {targetStart, lineEnd};
                }
                ++currentIntra;
                if (currentIntra == intraLine) {
                    targetStart = lineEnd;
                    haveStart = true;
                }
                pos = lfPos + 1U;
            }
        } else {
            for (std::size_t i = 0; i + unitSize <= aligned; i += unitSize) {
                if (isLfUnit(buf.data() + i, snap.framing)) {
                    const ByteOffset lineEnd = baseOffset + i + unitSize;
                    if (haveStart && currentIntra == intraLine) {
                        return {targetStart, lineEnd};
                    }
                    ++currentIntra;
                    if (currentIntra == intraLine) {
                        targetStart = lineEnd;
                        haveStart = true;
                    }
                }
            }
        }

        const std::size_t newCarry = total - aligned;
        if (newCarry > 0) {
            std::memmove(buf.data(), buf.data() + aligned, newCarry);
        }
        carry = newCarry;
        scanPos += nRead;
    }

    if (haveStart) {
        return {targetStart, blockEnd};
    }
    return {cpStart, blockEnd};
}

LineIndexer::LineReadResult LineIndexer::readLineRaw(const DocumentSnapshot& snap, LineNumber line,
                                                     std::size_t windowStartByte,
                                                     std::size_t windowMaxBytes) const {
    LineReadResult out;
    if (line < 0 || line >= snap.totalLines || snap.totalLines <= 0) {
        return out;
    }

    IByteSource* src = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        src = source_;
    }

    const std::size_t cpIdx = static_cast<std::size_t>(line) / kCheckpointStride;
    const std::size_t intraLine = static_cast<std::size_t>(line) % kCheckpointStride;
    const ByteOffset cpStart = snap.checkpointOffset(cpIdx);

    const std::size_t nextCpIdx = cpIdx + 1;
    const LineNumber nextCpLine = static_cast<LineNumber>(nextCpIdx * kCheckpointStride);
    const ByteOffset blockEnd =
        (nextCpLine < snap.totalLines && (nextCpIdx / kCheckpointPageSize) < snap.pages.size())
            ? snap.checkpointOffset(nextCpIdx)
            : snap.indexedBytes;

    if (src == nullptr) {
        out.startByte = cpStart;
        out.endByte = blockEnd;
        return out;
    }

    auto readWindowFromSource = [&](ByteOffset startByte, ByteOffset endByte) {
        out.startByte = startByte;
        out.endByte = endByte;
        out.bytes.clear();
        out.truncatedToWindow = false;
        if (endByte <= startByte) {
            out.fullRawBytes = 0;
            return;
        }
        const std::uint64_t rawLen = endByte - startByte;
        out.fullRawBytes = static_cast<std::size_t>(rawLen);

        std::uint64_t readStart = startByte;
        std::uint64_t readLen = rawLen;
        if (rawLen > kStage2FullLineMaxBytes && windowMaxBytes > 0) {
            out.truncatedToWindow = true;
            const std::uint64_t clampedStart = std::min<std::uint64_t>(windowStartByte, rawLen);
            readStart = startByte + clampedStart;
            readLen = std::min<std::uint64_t>(windowMaxBytes, rawLen - clampedStart);
        }
        out.bytes.resize(static_cast<std::size_t>(readLen));
        if (readLen > 0) {
            Result<std::size_t> r = src->readSpan(readStart, out.bytes);
            if (!isOk(r)) {
                out.bytes.clear();
                return;
            }
            out.bytes.resize(std::get<std::size_t>(r));
        }
    };

    // Fast path: exact checkpoint boundary for final single-line block or EOF.
    if (intraLine == 0 && (line + 1 == snap.totalLines) &&
        (nextCpLine > snap.totalLines || blockEnd == snap.indexedBytes)) {
        readWindowFromSource(cpStart, snap.indexedBytes);
        return out;
    }

    const std::size_t unitSize = unitSizeForFraming(snap.framing);
    ByteOffset scanPos = cpStart;
    std::size_t currentIntra = 0;
    ByteOffset targetStart = cpStart;
    bool haveStart = (intraLine == 0);
    bool captureOverflow = false;
    std::vector<std::byte> captured;

    std::array<std::byte, 65536> buf{};
    std::size_t carry = 0;

    auto appendCaptured = [&](std::size_t offsetInBuf, std::size_t len) -> bool {
        if (captureOverflow) {
            return false;
        }
        if (len == 0) {
            return true;
        }
        if (captured.size() + len > kStage2FullLineMaxBytes) {
            captureOverflow = true;
            captured.clear();
            return false;
        }
        captured.insert(captured.end(), buf.data() + offsetInBuf, buf.data() + offsetInBuf + len);
        return true;
    };

    while (scanPos < blockEnd) {
        const std::uint64_t remaining = blockEnd - scanPos;
        const std::size_t toRead =
            static_cast<std::size_t>(std::min<std::uint64_t>(buf.size() - carry, remaining));
        if (toRead == 0) {
            break;
        }
        Result<std::size_t> readRes =
            src->readSpan(scanPos, std::span<std::byte>(buf.data() + carry, toRead));
        if (!isOk(readRes)) {
            break;
        }
        const std::size_t nRead = std::get<std::size_t>(readRes);
        if (nRead == 0) {
            break;
        }
        const std::size_t total = carry + nRead;
        const std::size_t aligned = (total / unitSize) * unitSize;
        const ByteOffset baseOffset = scanPos - carry;

        if (snap.framing == FramingClass::AsciiSuperset) {
            const auto* base = reinterpret_cast<const unsigned char*>(buf.data());
            std::size_t pos = 0;
            while (pos < aligned) {
                const void* found = std::memchr(base + pos, '\n', aligned - pos);
                if (found == nullptr) {
                    if (haveStart) {
                        appendCaptured(pos, aligned - pos);
                    }
                    break;
                }
                const std::size_t lfPos =
                    static_cast<std::size_t>(static_cast<const unsigned char*>(found) - base);
                const ByteOffset lineEnd = baseOffset + lfPos + 1U;
                if (haveStart && currentIntra == intraLine) {
                    if (appendCaptured(pos, (lfPos + 1U) - pos)) {
                        out.startByte = targetStart;
                        out.endByte = lineEnd;
                        out.fullRawBytes = static_cast<std::size_t>(lineEnd - targetStart);
                        out.truncatedToWindow = false;
                        out.bytes = std::move(captured);
                        return out;
                    }
                    readWindowFromSource(targetStart, lineEnd);
                    return out;
                }
                ++currentIntra;
                if (currentIntra == intraLine) {
                    targetStart = lineEnd;
                    haveStart = true;
                }
                pos = lfPos + 1U;
            }
        } else {
            std::size_t capStart = 0;
            for (std::size_t i = 0; i + unitSize <= aligned; i += unitSize) {
                if (isLfUnit(buf.data() + i, snap.framing)) {
                    const ByteOffset lineEnd = baseOffset + i + unitSize;
                    if (haveStart && currentIntra == intraLine) {
                        if (appendCaptured(capStart, (i + unitSize) - capStart)) {
                            out.startByte = targetStart;
                            out.endByte = lineEnd;
                            out.fullRawBytes = static_cast<std::size_t>(lineEnd - targetStart);
                            out.truncatedToWindow = false;
                            out.bytes = std::move(captured);
                            return out;
                        }
                        readWindowFromSource(targetStart, lineEnd);
                        return out;
                    }
                    ++currentIntra;
                    if (currentIntra == intraLine) {
                        targetStart = lineEnd;
                        haveStart = true;
                        capStart = i + unitSize;
                    }
                }
            }
            if (haveStart && !captureOverflow && capStart < aligned) {
                appendCaptured(capStart, aligned - capStart);
            }
        }

        const std::size_t newCarry = total - aligned;
        if (newCarry > 0) {
            std::memmove(buf.data(), buf.data() + aligned, newCarry);
        }
        carry = newCarry;
        scanPos += nRead;
    }

    if (haveStart) {
        if (!captureOverflow && carry == 0 && scanPos >= blockEnd) {
            out.startByte = targetStart;
            out.endByte = blockEnd;
            out.fullRawBytes = static_cast<std::size_t>(blockEnd - targetStart);
            out.truncatedToWindow = false;
            out.bytes = std::move(captured);
            return out;
        }
        readWindowFromSource(targetStart, blockEnd);
        return out;
    }
    out.startByte = cpStart;
    out.endByte = blockEnd;
    return out;
}

} // namespace qlogg::core
