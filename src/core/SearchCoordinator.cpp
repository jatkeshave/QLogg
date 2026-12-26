// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "qlogg/core/SearchCoordinator.h"

#include "qlogg/core/Pcre2SearchBackend.h"
#include "qlogg/core/VectorscanSearchBackend.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace qlogg::core {

namespace {

std::atomic<std::uint64_t> gExportTempCounter{0};

constexpr std::size_t kExportWriteBufferBytes = 64ULL * 1024ULL;
constexpr std::size_t kMaxUserWorkerThreads = 16U;
constexpr std::size_t kMaxAutoWorkerThreads = 12U;

void appendReplacementUtf8(std::string& out) {
    out.push_back(static_cast<char>(0xEF));
    out.push_back(static_cast<char>(0xBF));
    out.push_back(static_cast<char>(0xBD));
}

// Replaces invalid UTF-8 byte sequences with U+FFFD while preserving all ASCII bytes (including
// LF 0x0A and CR 0x0D).
void sanitizeUtf8ToReplacement(std::string_view input, std::string& out) {
    out.clear();
    out.reserve(input.size() + 16U);

    const std::size_t len = input.size();
    std::size_t i = 0;
    while (i < len) {
        const std::uint8_t b0 = static_cast<std::uint8_t>(input[i]);
        if (b0 < 0x80U) {
            out.push_back(static_cast<char>(b0));
            ++i;
            continue;
        }
        if (b0 >= 0xC2U && b0 <= 0xDFU) {
            if (i + 1U < len) {
                const std::uint8_t b1 = static_cast<std::uint8_t>(input[i + 1U]);
                if ((b1 & 0xC0U) == 0x80U) {
                    out.push_back(static_cast<char>(b0));
                    out.push_back(static_cast<char>(b1));
                    i += 2U;
                    continue;
                }
            }
            appendReplacementUtf8(out);
            ++i;
            continue;
        }
        if (b0 >= 0xE0U && b0 <= 0xEFU) {
            if (i + 2U < len) {
                const std::uint8_t b1 = static_cast<std::uint8_t>(input[i + 1U]);
                const bool validB1 = (b0 == 0xE0U) ? (b1 >= 0xA0U && b1 <= 0xBFU)
                                                   : ((b0 == 0xEDU) ? (b1 >= 0x80U && b1 <= 0x9FU)
                                                                    : (b1 >= 0x80U && b1 <= 0xBFU));
                const std::uint8_t b2 = static_cast<std::uint8_t>(input[i + 2U]);
                if (validB1 && (b2 & 0xC0U) == 0x80U) {
                    out.push_back(static_cast<char>(b0));
                    out.push_back(static_cast<char>(b1));
                    out.push_back(static_cast<char>(b2));
                    i += 3U;
                    continue;
                }
            }
            appendReplacementUtf8(out);
            ++i;
            continue;
        }
        if (b0 >= 0xF0U && b0 <= 0xF4U) {
            if (i + 3U < len) {
                const std::uint8_t b1 = static_cast<std::uint8_t>(input[i + 1U]);
                const bool validB1 = (b0 == 0xF0U) ? (b1 >= 0x90U && b1 <= 0xBFU)
                                                   : ((b0 == 0xF4U) ? (b1 >= 0x80U && b1 <= 0x8FU)
                                                                    : (b1 >= 0x80U && b1 <= 0xBFU));
                const std::uint8_t b2 = static_cast<std::uint8_t>(input[i + 2U]);
                const std::uint8_t b3 = static_cast<std::uint8_t>(input[i + 3U]);
                if (validB1 && (b2 & 0xC0U) == 0x80U && (b3 & 0xC0U) == 0x80U) {
                    out.push_back(static_cast<char>(b0));
                    out.push_back(static_cast<char>(b1));
                    out.push_back(static_cast<char>(b2));
                    out.push_back(static_cast<char>(b3));
                    i += 4U;
                    continue;
                }
            }
            appendReplacementUtf8(out);
            ++i;
            continue;
        }
        appendReplacementUtf8(out);
        ++i;
    }
}

void buildLineStarts(std::string_view utf8Block, std::size_t expectedLines,
                     std::vector<std::uint32_t>& lineStarts) {
    lineStarts.clear();
    if (expectedLines == 0U) {
        return;
    }
    lineStarts.reserve(expectedLines);
    lineStarts.push_back(0U);
    if (expectedLines == 1U) {
        return;
    }
    std::size_t pos = 0U;
    while (lineStarts.size() < expectedLines && pos < utf8Block.size()) {
        const std::size_t lf = utf8Block.find('\n', pos);
        if (lf == std::string_view::npos) {
            break;
        }
        const std::size_t nextStart = lf + 1U;
        if (nextStart >= utf8Block.size()) {
            break;
        }
        lineStarts.push_back(static_cast<std::uint32_t>(nextStart));
        pos = nextStart;
    }
}

Result<> readExactFromSource(IByteSource& source, ByteOffset startOffset, std::size_t length,
                             std::vector<std::byte>& out) {
    out.resize(length);
    if (length == 0U) {
        return std::monostate{};
    }
    auto cursorRes = source.openSequentialCursor(startOffset);
    if (!isOk(cursorRes)) {
        return getError(cursorRes);
    }
    auto cursor = std::move(std::get<std::unique_ptr<ISequentialCursor>>(cursorRes));
    std::size_t totalRead = 0U;
    while (totalRead < length) {
        auto readRes =
            cursor->readNext(std::span<std::byte>(out.data() + totalRead, length - totalRead));
        if (!isOk(readRes)) {
            return getError(readRes);
        }
        const std::size_t got = std::get<std::size_t>(readRes);
        if (got == 0U) {
            break;
        }
        totalRead += got;
    }
    out.resize(totalRead);
    return std::monostate{};
}

Result<> writeAllFd(int fd, const std::byte* data, std::size_t len) {
    std::size_t written = 0U;
    while (written < len) {
        const ssize_t n = ::write(fd, data + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return makeError(ErrorCode::IoError,
                             std::string("Failed writing export file: ") + std::strerror(errno));
        }
        written += static_cast<std::size_t>(n);
    }
    return std::monostate{};
}

struct ExportBufferedWriter {
    int fd = -1;
    std::vector<std::byte> buf;

    explicit ExportBufferedWriter(int fileDesc) : fd(fileDesc) {
        buf.reserve(kExportWriteBufferBytes);
    }

    Result<> append(std::span<const std::byte> data) {
        if (data.empty()) {
            return std::monostate{};
        }
        if (buf.size() + data.size() <= kExportWriteBufferBytes) {
            buf.insert(buf.end(), data.begin(), data.end());
            return std::monostate{};
        }
        const Result<> flushRes = flush();
        if (!isOk(flushRes)) {
            return flushRes;
        }
        if (data.size() >= kExportWriteBufferBytes) {
            return writeAllFd(fd, data.data(), data.size());
        }
        buf.insert(buf.end(), data.begin(), data.end());
        return std::monostate{};
    }

    Result<> flush() {
        if (buf.empty()) {
            return std::monostate{};
        }
        const Result<> res = writeAllFd(fd, buf.data(), buf.size());
        buf.clear();
        return res;
    }
};

} // namespace

SearchCoordinator::SearchCoordinator(IByteSource& source, const LineIndexer& indexer,
                                     SearchCoordinatorOptions options)
    : source_(source), indexer_(indexer),
      workerThreads_(
          options.workerThreads == 0U
              ? defaultWorkerThreadCount()
              : std::clamp<std::size_t>(options.workerThreads, 1U, kMaxUserWorkerThreads)),
      sliceTargetBytes_(std::max<std::size_t>(1024U, options.sliceTargetBytes)),
      progressInterval_(options.progressInterval),
      decoder_(options.decoder != nullptr ? std::move(options.decoder)
                                          : std::make_shared<AsciiUtf8Utf16Decoder>()) {}

SearchCoordinator::~SearchCoordinator() {
    cancel();
}

std::size_t SearchCoordinator::defaultWorkerThreadCount() noexcept {
    const unsigned int hw = std::thread::hardware_concurrency();
    const unsigned int target = (hw > 2U) ? (hw - 2U) : 1U;
    return std::clamp<std::size_t>(static_cast<std::size_t>(target), 1U, kMaxAutoWorkerThreads);
}

std::size_t SearchCoordinator::workerThreadCount() const noexcept {
    std::scoped_lock lock(configMutex_);
    return workerThreads_;
}

void SearchCoordinator::setWorkerThreadCount(std::size_t count) noexcept {
    std::scoped_lock lock(configMutex_);
    workerThreads_ = (count == 0U) ? defaultWorkerThreadCount()
                                   : std::clamp<std::size_t>(count, 1U, kMaxUserWorkerThreads);
}

void SearchCoordinator::setDecoder(std::shared_ptr<const ITextDecoder> decoder) {
    std::scoped_lock lock(configMutex_);
    decoder_ = decoder != nullptr ? std::move(decoder) : std::make_shared<AsciiUtf8Utf16Decoder>();
}

void SearchCoordinator::cancel() noexcept {
    std::scoped_lock lock(cancelMutex_);
    if (!activeCancelSource_.stop_possible()) {
        return;
    }
    activeCancelSource_.request_stop();
}

std::shared_ptr<const MatchSet> SearchCoordinator::latestMatchSet() const {
    std::scoped_lock lock(stateMutex_);
    return latestMatchSet_;
}

std::shared_ptr<const ISearchBackend> SearchCoordinator::activeBackend() const {
    std::scoped_lock lock(stateMutex_);
    return activeBackend_;
}

std::vector<SearchCoordinator::WorkSlice>
SearchCoordinator::buildSlices(const DocumentSnapshot& snapshot) const {
    std::vector<WorkSlice> slices;
    if (snapshot.totalLines <= 0) {
        return slices;
    }

    const std::uint64_t totalLines = static_cast<std::uint64_t>(snapshot.totalLines);
    const std::size_t numCheckpoints =
        static_cast<std::size_t>((totalLines + kCheckpointStride - 1ULL) / kCheckpointStride);

    bool hasOpen = false;
    WorkSlice current;

    auto flushCurrent = [&]() {
        if (hasOpen) {
            current.sliceIndex = slices.size();
            slices.push_back(current);
            hasOpen = false;
        }
    };

    for (std::size_t cp = 0U; cp < numCheckpoints; ++cp) {
        const LineNumber cpStartLine = static_cast<LineNumber>(cp * kCheckpointStride);
        const LineNumber cpEndLine = static_cast<LineNumber>(std::min<std::uint64_t>(
            (static_cast<std::uint64_t>(cp) + 1ULL) * kCheckpointStride, totalLines));
        const ByteOffset cpStartByte = snapshot.checkpointOffset(cp);
        const ByteOffset cpEndByte =
            (cp + 1U < numCheckpoints) ? snapshot.checkpointOffset(cp + 1U) : snapshot.indexedBytes;
        const std::uint64_t cpBytes = (cpEndByte > cpStartByte) ? (cpEndByte - cpStartByte) : 0ULL;

        if (cpBytes > sliceTargetBytes_) {
            flushCurrent();
            WorkSlice oversized;
            oversized.sliceIndex = slices.size();
            oversized.startLine = cpStartLine;
            oversized.endLine = cpEndLine;
            oversized.startByte = cpStartByte;
            oversized.endByte = cpEndByte;
            oversized.singleCheckpointOversized = true;
            slices.push_back(oversized);
            continue;
        }

        if (!hasOpen) {
            current = WorkSlice{};
            current.startLine = cpStartLine;
            current.endLine = cpEndLine;
            current.startByte = cpStartByte;
            current.endByte = cpEndByte;
            current.singleCheckpointOversized = false;
            hasOpen = true;
        } else if ((current.endByte - current.startByte) + cpBytes > sliceTargetBytes_) {
            flushCurrent();
            current = WorkSlice{};
            current.startLine = cpStartLine;
            current.endLine = cpEndLine;
            current.startByte = cpStartByte;
            current.endByte = cpEndByte;
            current.singleCheckpointOversized = false;
            hasOpen = true;
        } else {
            current.endLine = cpEndLine;
            current.endByte = cpEndByte;
        }
    }
    flushCurrent();
    return slices;
}

Result<MatchSetBuilder::SliceResult> SearchCoordinator::scanSlice(
    const DocumentSnapshot& snapshot, const WorkSlice& slice, const ISearchBackend& backend,
    const ITextDecoder& decoder, std::vector<std::byte>& rawBuffer, std::string& decodedUtf8,
    std::vector<std::uint32_t>& lineStarts, std::stop_token stopToken) const {
    if (stopToken.stop_requested()) {
        return makeError(ErrorCode::Cancelled, "Search cancelled.");
    }
    if (slice.singleCheckpointOversized) {
        return scanOversizedCheckpointSlice(snapshot, slice, backend, decoder, rawBuffer,
                                            decodedUtf8, lineStarts, stopToken);
    }

    MatchSetBuilder::SliceResult result;
    result.sliceIndex = slice.sliceIndex;
    result.startLine = slice.startLine;
    result.endLine = slice.endLine;

    const std::size_t expectedLines =
        (slice.endLine > slice.startLine)
            ? static_cast<std::size_t>(slice.endLine - slice.startLine)
            : 0U;
    if (expectedLines == 0U || slice.endByte <= slice.startByte) {
        return result;
    }

    const std::size_t sliceLen = static_cast<std::size_t>(slice.endByte - slice.startByte);
    const Result<> readRes = readExactFromSource(source_, slice.startByte, sliceLen, rawBuffer);
    if (!isOk(readRes)) {
        return getError(readRes);
    }

    if (stopToken.stop_requested()) {
        return makeError(ErrorCode::Cancelled, "Search cancelled.");
    }

    std::string_view scanView;
    bool utf8Validated = false;
    if (snapshot.encoding == EncodingId::Utf8) {
        const std::string_view rawView(reinterpret_cast<const char*>(rawBuffer.data()),
                                       rawBuffer.size());
        if (Pcre2SearchBackend::isValidUtf8(rawView)) {
            scanView = rawView;
            utf8Validated = true;
        } else {
            sanitizeUtf8ToReplacement(rawView, decodedUtf8);
            scanView = decodedUtf8;
            utf8Validated = true;
        }
    } else {
        DecodeState state;
        const Result<> decRes = decoder.decodeChunkToUtf8(
            snapshot.encoding, std::span<const std::byte>(rawBuffer.data(), rawBuffer.size()), true,
            state, decodedUtf8, nullptr);
        if (!isOk(decRes)) {
            return getError(decRes);
        }
        scanView = decodedUtf8;
        utf8Validated = true;
    }

    buildLineStarts(scanView, expectedLines, lineStarts);

    auto sink = [&result](LineNumber line, MatchOutcome outcome) {
        if (outcome == MatchOutcome::Matched) {
            result.matchedLines.push_back(line);
        } else {
            result.indeterminateLines.push_back(line);
        }
    };

    Result<> scanRes;
    if (utf8Validated) {
        if (const auto* vs = dynamic_cast<const VectorscanSearchBackend*>(&backend);
            vs != nullptr) {
            scanRes = vs->scanValidatedUtf8Block(scanView, slice.startLine, lineStarts, sink);
        } else if (const auto* pcre2 = dynamic_cast<const Pcre2SearchBackend*>(&backend);
                   pcre2 != nullptr) {
            scanRes = pcre2->scanValidatedUtf8Block(scanView, slice.startLine, lineStarts, sink);
        } else {
            scanRes = backend.scanBlock(scanView, slice.startLine, lineStarts, sink);
        }
    } else {
        scanRes = backend.scanBlock(scanView, slice.startLine, lineStarts, sink);
    }

    if (!isOk(scanRes)) {
        return getError(scanRes);
    }
    return result;
}

Result<MatchSetBuilder::SliceResult> SearchCoordinator::scanOversizedCheckpointSlice(
    const DocumentSnapshot& snapshot, const WorkSlice& slice, const ISearchBackend& backend,
    const ITextDecoder& decoder, std::vector<std::byte>& rawBuffer, std::string& decodedUtf8,
    std::vector<std::uint32_t>& lineStarts, std::stop_token stopToken) const {
    MatchSetBuilder::SliceResult result;
    result.sliceIndex = slice.sliceIndex;
    result.startLine = slice.startLine;
    result.endLine = slice.endLine;

    const Pcre2SearchBackend* pcre2 = dynamic_cast<const Pcre2SearchBackend*>(&backend);
    if (pcre2 == nullptr) {
        if (const auto* vs = dynamic_cast<const VectorscanSearchBackend*>(&backend);
            vs != nullptr) {
            pcre2 = &vs->pcre2Backend();
        }
    }

    auto sink = [&result](LineNumber line, MatchOutcome outcome) {
        if (outcome == MatchOutcome::Matched) {
            result.matchedLines.push_back(line);
        } else {
            result.indeterminateLines.push_back(line);
        }
    };

    auto unitSizeForFraming = [](FramingClass framing) noexcept -> std::size_t {
        switch (framing) {
        case FramingClass::AsciiSuperset:
            return 1U;
        case FramingClass::Utf16Le:
        case FramingClass::Utf16Be:
            return 2U;
        case FramingClass::Utf32Le:
        case FramingClass::Utf32Be:
            return 4U;
        }
        return 1U;
    };

    auto isLfUnit = [](const std::byte* ptr, FramingClass framing) noexcept -> bool {
        const std::uint8_t b0 = static_cast<std::uint8_t>(ptr[0]);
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
    };

    // Scans forward from probeStart to locate the end offset (just past LF) of the current line.
    auto findLineEndFrom = [&](ByteOffset probeStart, ByteOffset limitEnd) -> Result<ByteOffset> {
        if (probeStart >= limitEnd) {
            return limitEnd;
        }
        const std::size_t unitSize = unitSizeForFraming(snapshot.framing);
        auto cursorRes = source_.openSequentialCursor(probeStart);
        if (!isOk(cursorRes)) {
            return getError(cursorRes);
        }
        auto cursor = std::move(std::get<std::unique_ptr<ISequentialCursor>>(cursorRes));

        std::array<std::byte, 65536> probeBuf{};
        std::size_t carry = 0U;
        ByteOffset curOffset = probeStart;
        while (curOffset < limitEnd) {
            if (stopToken.stop_requested()) {
                return makeError(ErrorCode::Cancelled, "Search cancelled.");
            }
            const std::size_t want = static_cast<std::size_t>(
                std::min<std::uint64_t>(probeBuf.size() - carry, limitEnd - curOffset));
            auto rRes = cursor->readNext(std::span<std::byte>(probeBuf.data() + carry, want));
            if (!isOk(rRes)) {
                return getError(rRes);
            }
            const std::size_t got = std::get<std::size_t>(rRes);
            if (got == 0U) {
                return curOffset;
            }
            const std::size_t total = carry + got;
            const std::size_t aligned = (total / unitSize) * unitSize;
            const ByteOffset base = curOffset - carry;
            for (std::size_t i = 0U; i + unitSize <= aligned; i += unitSize) {
                if (isLfUnit(probeBuf.data() + i, snapshot.framing)) {
                    return base + i + unitSize;
                }
            }
            const std::size_t rem = total - aligned;
            if (rem > 0U) {
                std::memmove(probeBuf.data(), probeBuf.data() + aligned, rem);
            }
            carry = rem;
            curOffset += got;
        }
        return limitEnd;
    };

    ByteOffset currentLineStart = slice.startByte;
    for (LineNumber line = slice.startLine; line < slice.endLine; ++line) {
        if (stopToken.stop_requested()) {
            return makeError(ErrorCode::Cancelled, "Search cancelled.");
        }

        // Fast-path: use giantLineOffsets to jump past the body of >16 MiB lines without reading
        // or copying their contents.
        ByteOffset lineStart = currentLineStart;
        ByteOffset lineEnd = slice.endByte;
        bool knownOversizedFromOffsets = false;
        if (snapshot.giantLineOffsets != nullptr) {
            const auto it = snapshot.giantLineOffsets->find(line);
            if (it != snapshot.giantLineOffsets->end() && !it->second.empty()) {
                const ByteOffset lastIntra = it->second.back();
                if (lastIntra > lineStart && (lastIntra - lineStart) > kMaxSearchableLineBytes) {
                    knownOversizedFromOffsets = true;
                    auto endRes = findLineEndFrom(lastIntra, slice.endByte);
                    if (!isOk(endRes)) {
                        return getError(endRes);
                    }
                    lineEnd = std::get<ByteOffset>(endRes);
                }
            }
        }

        if (!knownOversizedFromOffsets) {
            if (line + 1 == slice.endLine) {
                lineEnd = slice.endByte;
            } else {
                // Probe at most kMaxSearchableLineBytes + 1 bytes? No: probe straight forward
                // from lineStart, or use indexer_.lineByteRange when no giant offset existed.
                auto endRes = findLineEndFrom(lineStart, slice.endByte);
                if (!isOk(endRes)) {
                    return getError(endRes);
                }
                lineEnd = std::get<ByteOffset>(endRes);
            }
        }

        currentLineStart = lineEnd;
        const std::uint64_t lineLen = (lineEnd > lineStart) ? (lineEnd - lineStart) : 0ULL;

        // Lines > 16 MiB are excluded directly from offsets without copying.
        if (lineLen > kMaxSearchableLineBytes) {
            result.oversizedLines.push_back(line);
            continue;
        }

        const bool useTransientBuffer = (lineLen > sliceTargetBytes_);
        std::vector<std::byte> transientRaw;
        std::string transientDecoded;
        std::vector<std::byte>& rawTarget = useTransientBuffer ? transientRaw : rawBuffer;
        std::string& decodedTarget = useTransientBuffer ? transientDecoded : decodedUtf8;

        const Result<> readRes =
            readExactFromSource(source_, lineStart, static_cast<std::size_t>(lineLen), rawTarget);
        if (!isOk(readRes)) {
            return getError(readRes);
        }

        std::string_view lineView;
        if (snapshot.encoding == EncodingId::Utf8) {
            const std::string_view rawView(reinterpret_cast<const char*>(rawTarget.data()),
                                           rawTarget.size());
            if (Pcre2SearchBackend::isValidUtf8(rawView)) {
                lineView = rawView;
            } else {
                sanitizeUtf8ToReplacement(rawView, decodedTarget);
                lineView = decodedTarget;
            }
        } else {
            DecodeState state;
            const Result<> decRes = decoder.decodeChunkToUtf8(
                snapshot.encoding, std::span<const std::byte>(rawTarget.data(), rawTarget.size()),
                true, state, decodedTarget, nullptr);
            if (!isOk(decRes)) {
                return getError(decRes);
            }
            lineView = decodedTarget;
        }

        Result<> scanRes;
        if (pcre2 != nullptr) {
            scanRes = pcre2->scanSingleLine(lineView, line, true, sink);
        } else {
            lineStarts.assign(1U, 0U);
            scanRes = backend.scanBlock(lineView, line, lineStarts, sink);
        }
        if (!isOk(scanRes)) {
            return getError(scanRes);
        }
    }

    return result;
}

Result<CompiledSearchPlan> SearchCoordinator::startSearch(const DocumentSnapshot& snapshot,
                                                          const SearchQuery& query,
                                                          LineEndingMode lineEnding,
                                                          ProgressFn onProgress,
                                                          std::stop_token stopToken) {
    std::scoped_lock scanLock(scanMutex_);
    const auto startTime = std::chrono::steady_clock::now();

    std::stop_source runCancelSource;
    {
        std::scoped_lock cancelLock(cancelMutex_);
        activeCancelSource_ = runCancelSource;
    }
    std::stop_callback stopForward(stopToken,
                                   [&runCancelSource]() { runCancelSource.request_stop(); });
    const std::stop_token effectiveStop = runCancelSource.get_token();

    std::shared_ptr<ISearchBackend> backend;
    Result<CompiledSearchPlan> compileRes;
#if defined(QLOGG_HAS_VECTORSCAN) && QLOGG_HAS_VECTORSCAN
    if (query.preferVectorscan) {
        auto vsBackend = std::make_shared<VectorscanSearchBackend>();
        compileRes = vsBackend->compile(query, lineEnding);
        backend = std::move(vsBackend);
    } else {
        auto pcre2Backend = std::make_shared<Pcre2SearchBackend>();
        compileRes = pcre2Backend->compile(query);
        backend = std::move(pcre2Backend);
    }
#else
    (void)lineEnding;
    auto pcre2Backend = std::make_shared<Pcre2SearchBackend>();
    compileRes = pcre2Backend->compile(query);
    backend = std::move(pcre2Backend);
#endif
    if (!isOk(compileRes)) {
        return getError(compileRes);
    }
    const CompiledSearchPlan plan = std::get<CompiledSearchPlan>(compileRes);

    std::shared_ptr<const ITextDecoder> decoder;
    std::size_t configuredWorkers = 1U;
    {
        std::scoped_lock cfgLock(configMutex_);
        decoder = decoder_;
        configuredWorkers = workerThreads_;
    }

    auto snapshotCopy = std::make_shared<DocumentSnapshot>(snapshot);
    {
        std::scoped_lock stateLock(stateMutex_);
        activeBackend_ = backend;
        latestSnapshot_ = snapshotCopy;
        latestProgressFn_ = onProgress;
    }

    const std::vector<WorkSlice> slices = buildSlices(snapshot);
    if (slices.empty()) {
        MatchSetBuilder emptyBuilder(snapshot.generation, snapshot.epoch, configuredWorkers,
                                     plan.activeEngine, plan.fallback);
        const auto elapsedMs =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now() - startTime)
                                           .count());
        auto emptySnap = emptyBuilder.buildSnapshot(elapsedMs);
        {
            std::scoped_lock stateLock(stateMutex_);
            latestMatchSet_ = emptySnap;
        }
        if (onProgress) {
            onProgress(emptySnap);
        }
        return plan;
    }

    const std::size_t threadCount = std::min(configuredWorkers, slices.size());
    MatchSetBuilder builder(snapshot.generation, snapshot.epoch, threadCount, plan.activeEngine,
                            plan.fallback);

    std::atomic<std::size_t> nextSliceToRun{0U};
    std::mutex mergeMutex;
    std::condition_variable mergeCv;
    std::stop_callback mergeStopNotify(effectiveStop, [&mergeMutex, &mergeCv]() {
        std::scoped_lock lock(mergeMutex);
        mergeCv.notify_all();
    });
    bool hasError = false;
    Error firstError;
    auto lastPublish = startTime;

    auto workerLoop = [&]() {
        std::vector<std::byte> rawBuffer;
        std::string decodedUtf8;
        std::vector<std::uint32_t> lineStarts;
        rawBuffer.reserve(sliceTargetBytes_);

        while (!effectiveStop.stop_requested()) {
            const std::size_t idx = nextSliceToRun.fetch_add(1U, std::memory_order_relaxed);
            if (idx >= slices.size()) {
                break;
            }
            auto sliceRes = scanSlice(snapshot, slices[idx], *backend, *decoder, rawBuffer,
                                      decodedUtf8, lineStarts, effectiveStop);
            if (!isOk(sliceRes)) {
                const Error& err = getError(sliceRes);
                if (err.code != ErrorCode::Cancelled) {
                    bool shouldRequestStop = false;
                    {
                        std::scoped_lock lock(mergeMutex);
                        if (!hasError) {
                            hasError = true;
                            firstError = err;
                            shouldRequestStop = true;
                        }
                        mergeCv.notify_all();
                    }
                    if (shouldRequestStop) {
                        runCancelSource.request_stop();
                    }
                }
                break;
            }

            MatchSetBuilder::SliceResult completed =
                std::move(std::get<MatchSetBuilder::SliceResult>(sliceRes));
            std::shared_ptr<const MatchSet> publishSnap;
            {
                std::unique_lock lock(mergeMutex);
                mergeCv.wait(lock, [&]() {
                    return builder.canBufferSlice(completed.sliceIndex) ||
                           effectiveStop.stop_requested() || hasError;
                });
                if (effectiveStop.stop_requested() || hasError) {
                    break;
                }
                builder.submitSlice(std::move(completed));
                mergeCv.notify_all();

                const auto now = std::chrono::steady_clock::now();
                if (now - lastPublish >= progressInterval_) {
                    lastPublish = now;
                    const auto elapsedMs = static_cast<std::uint64_t>(
                        std::chrono::duration_cast<std::chrono::milliseconds>(now - startTime)
                            .count());
                    publishSnap = builder.buildSnapshot(elapsedMs);
                }
            }
            if (publishSnap != nullptr) {
                {
                    std::scoped_lock stateLock(stateMutex_);
                    latestMatchSet_ = publishSnap;
                }
                if (onProgress) {
                    onProgress(publishSnap);
                }
            }
        }
    };

    if (threadCount <= 1U) {
        workerLoop();
    } else {
        std::vector<std::thread> workers;
        workers.reserve(threadCount);
        for (std::size_t t = 0U; t < threadCount; ++t) {
            workers.emplace_back(workerLoop);
        }
        for (std::thread& worker : workers) {
            worker.join();
        }
    }

    if (hasError) {
        return firstError;
    }
    if (effectiveStop.stop_requested()) {
        return makeError(ErrorCode::Cancelled, "Search cancelled.");
    }

    const auto totalElapsedMs =
        static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - startTime)
                                       .count());
    auto finalSnap = builder.buildSnapshot(totalElapsedMs);
    {
        std::scoped_lock stateLock(stateMutex_);
        latestMatchSet_ = finalSnap;
    }
    if (onProgress) {
        onProgress(finalSnap);
    }
    return plan;
}

Result<> SearchCoordinator::appendTailScan(const DocumentSnapshot& snapshot, LineNumber fromLine,
                                           std::stop_token stopToken) {
    std::scoped_lock scanLock(scanMutex_);

    std::shared_ptr<const MatchSet> base;
    std::shared_ptr<const ISearchBackend> backend;
    ProgressFn onProgress;
    {
        std::scoped_lock stateLock(stateMutex_);
        base = latestMatchSet_;
        backend = activeBackend_;
        onProgress = latestProgressFn_;
    }

    if (base == nullptr || backend == nullptr) {
        return makeError(ErrorCode::InvalidInput, "No active search to append tail lines to.");
    }
    if (base->generation != snapshot.generation) {
        return makeError(ErrorCode::InvalidInput,
                         "DocumentSnapshot generation changed; full re-search required.");
    }

    const LineNumber startLine = std::max<LineNumber>(fromLine, base->scannedLineCount);
    if (snapshot.totalLines <= startLine) {
        return std::monostate{};
    }

    std::stop_source runCancelSource;
    {
        std::scoped_lock cancelLock(cancelMutex_);
        activeCancelSource_ = runCancelSource;
    }
    std::stop_callback stopForward(stopToken,
                                   [&runCancelSource]() { runCancelSource.request_stop(); });
    const std::stop_token effectiveStop = runCancelSource.get_token();

    std::shared_ptr<const ITextDecoder> decoder;
    std::size_t configuredWorkers = 1U;
    {
        std::scoped_lock cfgLock(configMutex_);
        decoder = decoder_;
        configuredWorkers = workerThreads_;
    }

    // Build tail slices starting precisely at startLine.
    std::vector<WorkSlice> slices;
    LineNumber curLine = startLine;
    while (curLine < snapshot.totalLines) {
        const std::uint64_t curCp = static_cast<std::uint64_t>(curLine) / kCheckpointStride;
        const LineNumber nextCpBoundary = static_cast<LineNumber>(std::min<std::uint64_t>(
            (curCp + 1ULL) * kCheckpointStride, static_cast<std::uint64_t>(snapshot.totalLines)));
        const ByteOffset startByte = indexer_.lineByteRange(snapshot, curLine).first;
        const ByteOffset endByte =
            (static_cast<std::uint64_t>(nextCpBoundary) <
             static_cast<std::uint64_t>(snapshot.totalLines))
                ? snapshot.checkpointOffset(static_cast<std::size_t>(curCp + 1ULL))
                : snapshot.indexedBytes;
        const std::uint64_t bytes = (endByte > startByte) ? (endByte - startByte) : 0ULL;

        WorkSlice slice;
        slice.sliceIndex = slices.size();
        slice.startLine = curLine;
        slice.endLine = nextCpBoundary;
        slice.startByte = startByte;
        slice.endByte = endByte;
        slice.singleCheckpointOversized = (bytes > sliceTargetBytes_);

        // Coalesce small consecutive tail slices up to sliceTargetBytes_.
        if (!slices.empty() && !slices.back().singleCheckpointOversized &&
            !slice.singleCheckpointOversized &&
            (slices.back().endByte - slices.back().startByte) + bytes <= sliceTargetBytes_) {
            slices.back().endLine = slice.endLine;
            slices.back().endByte = slice.endByte;
        } else {
            slices.push_back(slice);
        }
        curLine = nextCpBoundary;
    }

    MatchSetBuilder builder(*base, snapshot.epoch, configuredWorkers);
    std::vector<std::byte> rawBuffer;
    std::string decodedUtf8;
    std::vector<std::uint32_t> lineStarts;

    for (const WorkSlice& slice : slices) {
        auto sliceRes = scanSlice(snapshot, slice, *backend, *decoder, rawBuffer, decodedUtf8,
                                  lineStarts, effectiveStop);
        if (!isOk(sliceRes)) {
            return getError(sliceRes);
        }
        builder.submitSlice(std::move(std::get<MatchSetBuilder::SliceResult>(sliceRes)));
    }

    auto updatedSnap = builder.buildSnapshot(base->elapsedMs);
    auto snapshotCopy = std::make_shared<DocumentSnapshot>(snapshot);
    {
        std::scoped_lock stateLock(stateMutex_);
        latestMatchSet_ = updatedSnap;
        latestSnapshot_ = snapshotCopy;
    }
    if (onProgress) {
        onProgress(updatedSnap);
    }
    return std::monostate{};
}

Result<> SearchCoordinator::exportMatches(const std::filesystem::path& destPath, bool invertMatch,
                                          std::stop_token stopToken) const {
    if (destPath.empty()) {
        return makeError(ErrorCode::InvalidInput, "Export destination path must not be empty.");
    }

    std::shared_ptr<const MatchSet> matchSet;
    std::shared_ptr<const DocumentSnapshot> snapshot;
    {
        std::scoped_lock stateLock(stateMutex_);
        matchSet = latestMatchSet_;
        snapshot = latestSnapshot_;
    }

    if (matchSet == nullptr || snapshot == nullptr) {
        return makeError(ErrorCode::InvalidInput, "No search results available to export.");
    }

    const std::filesystem::path parentDir =
        destPath.has_parent_path() ? destPath.parent_path() : std::filesystem::path(".");
    std::error_code ec;
    if (!std::filesystem::exists(parentDir, ec) || ec) {
        return makeError(ErrorCode::NotFound,
                         "Export parent directory does not exist: " + parentDir.string());
    }

    const std::uint64_t seq = gExportTempCounter.fetch_add(1U, std::memory_order_relaxed);
    const std::filesystem::path tmpPath =
        parentDir /
        (destPath.filename().string() + ".qlogg.tmp." +
         std::to_string(static_cast<unsigned long long>(::getpid())) + "." + std::to_string(seq));

    UniqueFd outFd(::open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644));
    if (!outFd) {
        return makeError(ErrorCode::IoError,
                         std::string("Failed to create export temp file: ") + std::strerror(errno));
    }

    auto cleanupTmp = [&]() {
        outFd.reset();
        ::unlink(tmpPath.c_str());
    };

    ExportBufferedWriter writer(outFd.get());
    std::vector<std::byte> lineBuf;
    const LineNumber totalRows = matchSet->totalMatches(invertMatch);
    const std::byte lfByte = static_cast<std::byte>('\n');

    for (LineNumber row = 0; row < totalRows; ++row) {
        if ((row & 63) == 0 && stopToken.stop_requested()) {
            cleanupTmp();
            return makeError(ErrorCode::Cancelled, "Export cancelled.");
        }
        const auto lineOpt = matchSet->lineAtDisplayRow(row, invertMatch);
        if (!lineOpt.has_value()) {
            continue;
        }
        const auto [startByte, endByte] = indexer_.lineByteRange(*snapshot, *lineOpt);
        const std::size_t lineLen =
            (endByte > startByte) ? static_cast<std::size_t>(endByte - startByte) : 0U;

        if (lineLen > 0U) {
            const Result<> readRes = readExactFromSource(source_, startByte, lineLen, lineBuf);
            if (!isOk(readRes)) {
                cleanupTmp();
                return getError(readRes);
            }
            const Result<> writeRes =
                writer.append(std::span<const std::byte>(lineBuf.data(), lineBuf.size()));
            if (!isOk(writeRes)) {
                cleanupTmp();
                return getError(writeRes);
            }
            if (lineBuf.empty() || lineBuf.back() != lfByte) {
                const Result<> nlRes = writer.append(std::span<const std::byte>(&lfByte, 1U));
                if (!isOk(nlRes)) {
                    cleanupTmp();
                    return getError(nlRes);
                }
            }
        } else {
            const Result<> nlRes = writer.append(std::span<const std::byte>(&lfByte, 1U));
            if (!isOk(nlRes)) {
                cleanupTmp();
                return getError(nlRes);
            }
        }
    }

    const Result<> flushRes = writer.flush();
    if (!isOk(flushRes)) {
        cleanupTmp();
        return getError(flushRes);
    }

    if (::fsync(outFd.get()) != 0) {
        cleanupTmp();
        return makeError(ErrorCode::IoError,
                         std::string("Failed to fsync export file: ") + std::strerror(errno));
    }
    outFd.reset();

    if (::rename(tmpPath.c_str(), destPath.c_str()) != 0) {
        ::unlink(tmpPath.c_str());
        return makeError(ErrorCode::IoError,
                         std::string("Failed to rename export file: ") + std::strerror(errno));
    }

    return std::monostate{};
}

} // namespace qlogg::core
