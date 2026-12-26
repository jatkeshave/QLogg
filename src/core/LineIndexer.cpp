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
            bool shouldFlush = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                const std::span<const std::byte> data(buffer.data(), alignedLen);
                for (std::size_t pos = 0; pos + unitSize <= alignedLen; pos += unitSize) {
                    const ByteOffset unitStart = bufBaseOffset + pos;
                    const ByteOffset unitEnd = unitStart + unitSize;
                    currentLineHasBytes_ = true;

                    if (isLfUnit(buffer.data() + pos, framing)) {
                        const ByteOffset lineLen = unitEnd - currentLineStart_;
                        if (recordGiantLines && lineLen > kGiantLineThresholdBytes &&
                            !currentGiantOffsets_.empty()) {
                            if (giantLineOffsetsMutable_ == nullptr) {
                                giantLineOffsetsMutable_ = std::make_shared<GiantLineOffsetMap>();
                            }
                            (*giantLineOffsetsMutable_)[completedLines_] =
                                std::move(currentGiantOffsets_);
                            currentGiantOffsets_.clear();
                            giantMapDirty_ = true;
                        } else {
                            currentGiantOffsets_.clear();
                        }

                        ++completedLines_;
                        currentLineStart_ = unitEnd;
                        currentLineHasBytes_ = false;
                        nextGiantTarget_ = 0;

                        if ((static_cast<std::size_t>(completedLines_) % kCheckpointStride) == 0) {
                            const std::size_t cpIdx =
                                static_cast<std::size_t>(completedLines_) / kCheckpointStride;
                            setCheckpointLocked(cpIdx, unitEnd);
                        }
                        continue;
                    }

                    if (recordGiantLines) {
                        if (nextGiantTarget_ == 0) {
                            nextGiantTarget_ = currentLineStart_ + kGiantLineStrideBytes;
                        }
                        if (unitStart >= nextGiantTarget_) {
                            const std::size_t alignedPos =
                                alignIntraLineOffset(data, pos, encoding, framing);
                            const ByteOffset snappedOffset = bufBaseOffset + alignedPos;
                            if (currentGiantOffsets_.empty() ||
                                snappedOffset > currentGiantOffsets_.back()) {
                                currentGiantOffsets_.push_back(snappedOffset);
                            }
                            nextGiantTarget_ = unitStart + kGiantLineStrideBytes;
                        }
                    }
                }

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
            }

            if (shouldFlush) {
                ProgressFn cbCopy = onProgress;
                std::shared_ptr<const DocumentSnapshot> snapCopy;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    publishLocked(nullptr, true);
                    snapCopy = publishedSnapshot_;
                }
                if (cbCopy && snapCopy != nullptr) {
                    cbCopy(snapCopy);
                }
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

} // namespace qlogg::core
