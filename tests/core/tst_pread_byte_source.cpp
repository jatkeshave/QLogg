// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "TestFixtures.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/PreadByteSource.h"

#include <QtTest>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <latch>
#include <limits>
#include <stdexcept>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace qlogg::core;
using qlogg::test::ScopedTempDir;

class TestPreadByteSource final : public QObject {
    Q_OBJECT

private slots:
    void truncationReturnsZeroBytes();
    void backgroundFirstLruEvictionAndPinning();
    void inFlightLoadCoalescing();
    void clearAndInvalidatePreserveQuota();
    void sharedSequentialFdRefcountDrain();
    void fifoRejectedNonBlocking();
    void openAndReopenErrorPaths();
    void reopenFromDirectoryPaths();
    void multiChunkUnalignedReadsAndCursorEdgeCases();
    void cacheCoordinatorAllBranches();
    void multiTabPerTabLruIsolation();
    void uniqueFdSemantics();
};

void TestPreadByteSource::truncationReturnsZeroBytes() {
    ScopedTempDir tmp;
    const auto path = tmp.file("trunc.log");
    {
        std::ofstream ofs(path, std::ios::binary);
        ofs << std::string(1024, 'A');
    }

    ChunkCacheCoordinator cache;
    auto srcRes = PreadByteSource::open(path.string(), 1, cache);
    QVERIFY(isOk(srcRes));
    auto src = std::get<std::unique_ptr<PreadByteSource>>(std::move(srcRes));
    QCOMPARE(src->size(), 1024ULL);

    // Truncate externally below the previous size.
    QCOMPARE(::truncate(path.c_str(), 100), 0);
    cache.clearTab(1);

    std::vector<std::byte> buf(512);
    auto readRes = src->readSpan(0, buf);
    QVERIFY(isOk(readRes));
    QCOMPARE(std::get<std::size_t>(readRes), 100ULL);

    // Reading strictly past EOF returns 0 bytes rather than error or SIGBUS.
    auto pastRes = src->readSpan(200, buf);
    QVERIFY(isOk(pastRes));
    QCOMPARE(std::get<std::size_t>(pastRes), 0ULL);

    auto sizeRes = src->refreshSize();
    QVERIFY(isOk(sizeRes));
    QCOMPARE(std::get<std::uint64_t>(sizeRes), 100ULL);
}

void TestPreadByteSource::backgroundFirstLruEvictionAndPinning() {
    ChunkCacheCoordinator cache;
    constexpr std::size_t kChunk = ChunkCacheCoordinator::kChunkBytes;
    cache.setGlobalCeilingBytes(2 * kChunk);
    cache.setActiveTab(1);

    auto makeBuf = [](std::byte fill) {
        auto b = std::make_shared<ChunkBuffer>();
        b->data.assign(kChunk, fill);
        b->validBytes = kChunk;
        return b;
    };

    // Load 1 active chunk (pinned) and 1 background chunk (unpinned).
    auto activeRes =
        cache.acquireOrLoad(1, 0, [&](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
            return makeBuf(std::byte{1});
        });
    QVERIFY(isOk(activeRes));
    auto activePin = std::get<std::shared_ptr<const ChunkBuffer>>(std::move(activeRes));
    activeRes = Error{};

    {
        auto bgRes =
            cache.acquireOrLoad(2, 0, [&](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
                return makeBuf(std::byte{2});
            });
        QVERIFY(isOk(bgRes));
    } // Unpinned: use_count() == 1 inside cache.

    QCOMPARE(cache.residentBytes(), 2 * kChunk);

    // Loading a 3rd chunk should evict background tab 2 first even though active tab 1 is older.
    auto activeRes2 =
        cache.acquireOrLoad(1, kChunk, [&](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
            return makeBuf(std::byte{3});
        });
    QVERIFY(isOk(activeRes2));
    auto activePin2 = std::get<std::shared_ptr<const ChunkBuffer>>(std::move(activeRes2));
    activeRes2 = Error{};

    QCOMPARE(cache.residentBytes(), 2 * kChunk);
    QCOMPARE(cache.evictionCount(), 1ULL);

    // Both active chunks are pinned; loading a 3rd active chunk uses soft ceiling without evicting.
    auto activeRes3 =
        cache.acquireOrLoad(1, 2 * kChunk, [&](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
            return makeBuf(std::byte{4});
        });
    QVERIFY(isOk(activeRes3));
    auto activePin3 = std::get<std::shared_ptr<const ChunkBuffer>>(std::move(activeRes3));
    activeRes3 = Error{};
    QCOMPARE(cache.residentBytes(), 3 * kChunk);
    QCOMPARE(cache.evictionCount(), 1ULL);

    // Once pins release, a subsequent load drops resident bytes back down to the ceiling.
    activePin.reset();
    activePin2.reset();
    activePin3.reset();
    auto activeRes4 =
        cache.acquireOrLoad(1, 3 * kChunk, [&](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
            return makeBuf(std::byte{5});
        });
    QVERIFY(isOk(activeRes4));
    QVERIFY(cache.residentBytes() <= 2 * kChunk);
    QVERIFY(cache.evictionCount() >= 3ULL);
}

void TestPreadByteSource::inFlightLoadCoalescing() {
    ChunkCacheCoordinator cache;
    std::atomic<int> loaderCalls{0};
    std::latch entered(1);
    std::latch release(1);

    auto loader = [&](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
        const int count = loaderCalls.fetch_add(1, std::memory_order_relaxed) + 1;
        if (count == 1) {
            entered.count_down();
            release.wait();
        }
        auto buf = std::make_shared<ChunkBuffer>();
        buf->data.assign(64, std::byte{0x42});
        buf->validBytes = 64;
        return buf;
    };

    Result<std::shared_ptr<const ChunkBuffer>> r1;
    Result<std::shared_ptr<const ChunkBuffer>> r2;
    std::thread t1([&]() { r1 = cache.acquireOrLoad(1, 0, loader); });
    entered.wait();
    std::thread t2([&]() { r2 = cache.acquireOrLoad(1, 0, loader); });

    // Give t2 time to join the in-flight entry, then verify another tab hit/load is not blocked.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    auto otherTab =
        cache.acquireOrLoad(2, 0, [](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
            auto b = std::make_shared<ChunkBuffer>();
            b->data.assign(16, std::byte{0x77});
            b->validBytes = 16;
            return b;
        });
    QVERIFY(isOk(otherTab));

    release.count_down();
    t1.join();
    t2.join();

    QVERIFY(isOk(r1));
    QVERIFY(isOk(r2));
    // Tab 1 key (1, 0) loaded only once; tab 2 used a separate loader.
    QCOMPARE(loaderCalls.load(), 1);
    QCOMPARE(std::get<std::shared_ptr<const ChunkBuffer>>(r1).get(),
             std::get<std::shared_ptr<const ChunkBuffer>>(r2).get());
}

void TestPreadByteSource::clearAndInvalidatePreserveQuota() {
    ChunkCacheCoordinator cache;
    constexpr std::size_t kChunk = ChunkCacheCoordinator::kChunkBytes;
    cache.setPerTabQuotaBytes(7, kChunk);

    auto makeBuf = []() {
        auto b = std::make_shared<ChunkBuffer>();
        b->data.assign(kChunk, std::byte{0x5A});
        b->validBytes = kChunk;
        return b;
    };

    QVERIFY(isOk(cache.acquireOrLoad(7, 0, [&](ByteOffset) { return makeBuf(); })));
    QVERIFY(isOk(cache.acquireOrLoad(7, kChunk, [&](ByteOffset) { return makeBuf(); })));
    QCOMPARE(cache.residentBytes(), kChunk);

    // invalidateTabFromOffset drops chunks overlapping/after offset.
    cache.invalidateTabFromOffset(7, kChunk);
    QCOMPARE(cache.residentBytes(), 0ULL);

    // clearTab keeps tab quota of 1 chunk active.
    QVERIFY(isOk(cache.acquireOrLoad(7, 0, [&](ByteOffset) { return makeBuf(); })));
    cache.clearTab(7);
    QCOMPARE(cache.residentBytes(), 0ULL);
    QVERIFY(isOk(cache.acquireOrLoad(7, 0, [&](ByteOffset) { return makeBuf(); })));
    QVERIFY(isOk(cache.acquireOrLoad(7, kChunk, [&](ByteOffset) { return makeBuf(); })));
    QCOMPARE(cache.residentBytes(), kChunk);
}

void TestPreadByteSource::sharedSequentialFdRefcountDrain() {
    ScopedTempDir tmp;
    const auto path = tmp.file("seq.log");
    {
        std::ofstream ofs(path, std::ios::binary);
        ofs << "hello world\n";
    }

    ChunkCacheCoordinator cache;
    auto srcRes = PreadByteSource::open(path.string(), 10, cache);
    QVERIFY(isOk(srcRes));
    auto src = std::get<std::unique_ptr<PreadByteSource>>(std::move(srcRes));

    auto c1Res = src->openSequentialCursor(0);
    auto c2Res = src->openSequentialCursor(6);
    QVERIFY(isOk(c1Res));
    QVERIFY(isOk(c2Res));
    auto c1 = std::get<std::unique_ptr<ISequentialCursor>>(std::move(c1Res));
    auto c2 = std::get<std::unique_ptr<ISequentialCursor>>(std::move(c2Res));

    std::weak_ptr<const UniqueFd> weakSeq = src->sequentialFdWeakForTesting();
    QVERIFY(!weakSeq.expired());
    // Shared by source + c1 + c2 == 3 references.
    QCOMPARE(weakSeq.use_count(), 3L);

    // Unlink and reopen: source drops its ref, cursors still keep old fd alive.
    const auto replacement = tmp.file("seq_new.log");
    {
        std::ofstream ofs(replacement, std::ios::binary);
        ofs << "new content\n";
    }
    std::filesystem::rename(replacement, path);
    QVERIFY(isOk(src->reopenHostPath()));
    QCOMPARE(weakSeq.use_count(), 2L);

    // Old cursor can still read from unlinked inode cleanly.
    std::vector<std::byte> buf(12);
    auto r = c1->readNext(buf);
    QVERIFY(isOk(r));
    QCOMPARE(std::get<std::size_t>(r), 12ULL);
    QCOMPARE(std::memcmp(buf.data(), "hello world\n", 12), 0);

    c1.reset();
    QCOMPARE(weakSeq.use_count(), 1L);
    c2.reset();
    QVERIFY(weakSeq.expired());
}

void TestPreadByteSource::fifoRejectedNonBlocking() {
    ScopedTempDir tmp;
    const auto fifoPath = tmp.file("pipe.log");
    QCOMPARE(::mkfifo(fifoPath.c_str(), 0600), 0);

    ChunkCacheCoordinator cache;
    auto start = std::chrono::steady_clock::now();
    auto srcRes = PreadByteSource::open(fifoPath.string(), 99, cache);
    auto elapsed = std::chrono::steady_clock::now() - start;

    QVERIFY(!isOk(srcRes));
    QCOMPARE(getError(srcRes).code, ErrorCode::UnsupportedFormat);
    QVERIFY(elapsed < std::chrono::milliseconds(500));
}

void TestPreadByteSource::openAndReopenErrorPaths() {
    ScopedTempDir tmp;
    ChunkCacheCoordinator cache;

    // Nonexistent path -> NotFound.
    const auto missingPath = tmp.file("does_not_exist.log");
    {
        auto res = PreadByteSource::open(missingPath.string(), 20, cache);
        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::NotFound);
    }

    // ENOTDIR path (regular file treated as parent directory) -> NotFound.
    const auto regFile = tmp.file("regular.log");
    {
        std::ofstream ofs(regFile, std::ios::binary);
        ofs << "abc";
    }
    {
        auto res = PreadByteSource::open((regFile / "child").string(), 21, cache);
        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::NotFound);
    }

    // Symlink loop -> ELOOP -> IoError.
    const auto loopA = tmp.file("loop_a");
    const auto loopB = tmp.file("loop_b");
    std::filesystem::create_symlink(loopB, loopA);
    std::filesystem::create_symlink(loopA, loopB);
    {
        auto res = PreadByteSource::open(loopA.string(), 22, cache);
        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::IoError);
    }

    // Directory and character device -> UnsupportedFormat (non-regular).
    {
        auto dirRes = PreadByteSource::open(tmp.path().string(), 23, cache);
        QVERIFY(!isOk(dirRes));
        QCOMPARE(getError(dirRes).code, ErrorCode::UnsupportedFormat);

        auto devRes = PreadByteSource::open("/dev/null", 24, cache);
        QVERIFY(!isOk(devRes));
        QCOMPARE(getError(devRes).code, ErrorCode::UnsupportedFormat);
    }

    // Permission denied when not running as root.
    if (::geteuid() != 0) {
        const auto noPerm = tmp.file("noperm.log");
        {
            std::ofstream ofs(noPerm, std::ios::binary);
            ofs << "secret";
        }
        QCOMPARE(::chmod(noPerm.c_str(), 0000), 0);
        auto permRes = PreadByteSource::open(noPerm.string(), 25, cache);
        QCOMPARE(::chmod(noPerm.c_str(), 0600), 0);
        QVERIFY(!isOk(permRes));
        QCOMPARE(getError(permRes).code, ErrorCode::PermissionDenied);
    }

    // Directly constructed unopened source exercises closed-state guards.
    PreadByteSource closedSrc(missingPath.string(), 26, cache);
    QVERIFY(!closedSrc.isOpen());
    QVERIFY(closedSrc.path() == missingPath.string());
    QCOMPARE(closedSrc.size(), 0ULL);
    QVERIFY((closedSrc.fileIdentity() == FileIdentity{}));
    QCOMPARE(closedSrc.lastOpenError().code, ErrorCode::NotFound);

    auto refreshErr = closedSrc.refreshSize();
    QVERIFY(!isOk(refreshErr));
    QCOMPARE(getError(refreshErr).code, ErrorCode::NotFound);

    auto chunkErr = closedSrc.readChunk(0);
    QVERIFY(!isOk(chunkErr));
    QCOMPARE(getError(chunkErr).code, ErrorCode::NotFound);

    auto emptySpanRes = closedSrc.readSpan(0, std::span<std::byte>{});
    QVERIFY(isOk(emptySpanRes));
    QCOMPARE(std::get<std::size_t>(emptySpanRes), 0ULL);

    std::vector<std::byte> buf(16);
    auto spanErr = closedSrc.readSpan(0, buf);
    QVERIFY(!isOk(spanErr));
    QCOMPARE(getError(spanErr).code, ErrorCode::NotFound);

    auto cursorErr = closedSrc.openSequentialCursor(0);
    QVERIFY(!isOk(cursorErr));
    QCOMPARE(getError(cursorErr).code, ErrorCode::IoError);

    // Create the file and reopenHostPath() -> transitions to open.
    {
        std::ofstream ofs(missingPath, std::ios::binary);
        ofs << "hello world";
    }
    QVERIFY(isOk(closedSrc.reopenHostPath()));
    QVERIFY(closedSrc.isOpen());
    QCOMPARE(closedSrc.lastOpenError().code, ErrorCode::Ok);
    QCOMPARE(closedSrc.size(), 11ULL);
    QCOMPARE(closedSrc.fileIdentity().size, 11ULL);

    // Unlink file: reopenHostPath fails, while existing fd + sequential cursor stay usable.
    std::filesystem::remove(missingPath);
    auto reopenFail = closedSrc.reopenHostPath();
    QVERIFY(!isOk(reopenFail));
    QCOMPARE(getError(reopenFail).code, ErrorCode::NotFound);
    QCOMPARE(closedSrc.lastOpenError().code, ErrorCode::NotFound);
    QVERIFY(closedSrc.isOpen());

    auto seqRes = closedSrc.openSequentialCursor(0);
    QVERIFY(isOk(seqRes));
    auto seq = std::get<std::unique_ptr<ISequentialCursor>>(std::move(seqRes));
    auto readRes = seq->readNext(buf);
    QVERIFY(isOk(readRes));
    QCOMPARE(std::get<std::size_t>(readRes), 11ULL);
}

void TestPreadByteSource::reopenFromDirectoryPaths() {
    ScopedTempDir tmp;
    const auto fileA = tmp.file("a.log");
    const auto fileB = tmp.file("b.log");
    const auto subDir = tmp.file("subdir");
    const auto pipeFile = tmp.file("dir_pipe.log");
    std::filesystem::create_directory(subDir);
    QCOMPARE(::mkfifo(pipeFile.c_str(), 0600), 0);

    {
        std::ofstream ofs(fileA, std::ios::binary);
        ofs << "alpha-content";
    }
    {
        std::ofstream ofs(fileB, std::ios::binary);
        ofs << "beta-longer-content";
    }

    ChunkCacheCoordinator cache;
    auto srcRes = PreadByteSource::open(fileA.string(), 30, cache);
    QVERIFY(isOk(srcRes));
    auto src = std::get<std::unique_ptr<PreadByteSource>>(std::move(srcRes));

    UniqueFd dirFd(::open(tmp.path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    QVERIFY(dirFd.isValid());

    // Invalid inputs.
    auto badDirRes = src->reopenFromDirectory(-1, "a.log");
    QVERIFY(!isOk(badDirRes));
    QCOMPARE(getError(badDirRes).code, ErrorCode::InvalidInput);

    auto nullNameRes = src->reopenFromDirectory(dirFd.get(), nullptr);
    QVERIFY(!isOk(nullNameRes));
    QCOMPARE(getError(nullNameRes).code, ErrorCode::InvalidInput);

    auto emptyNameRes = src->reopenFromDirectory(dirFd.get(), "");
    QVERIFY(!isOk(emptyNameRes));
    QCOMPARE(getError(emptyNameRes).code, ErrorCode::InvalidInput);

    // Nonexistent basename, EBADF dirFd, directory target, and FIFO target.
    auto missingRes = src->reopenFromDirectory(dirFd.get(), "no_such_file.log");
    QVERIFY(!isOk(missingRes));
    QCOMPARE(getError(missingRes).code, ErrorCode::NotFound);

    auto badFdRes = src->reopenFromDirectory(999999, "a.log");
    QVERIFY(!isOk(badFdRes));
    QCOMPARE(getError(badFdRes).code, ErrorCode::IoError);

    auto subDirRes = src->reopenFromDirectory(dirFd.get(), "subdir");
    QVERIFY(!isOk(subDirRes));
    QCOMPARE(getError(subDirRes).code, ErrorCode::UnsupportedFormat);

    auto fifoRes = src->reopenFromDirectory(dirFd.get(), "dir_pipe.log");
    QVERIFY(!isOk(fifoRes));
    QCOMPARE(getError(fifoRes).code, ErrorCode::UnsupportedFormat);

    // Populate cache for fileA, then reopen fileB from dirFd and verify cache cleared + data fresh.
    std::vector<std::byte> buf(32);
    auto r1 = src->readSpan(0, buf);
    QVERIFY(isOk(r1));
    QCOMPARE(std::get<std::size_t>(r1), 13ULL);
    QVERIFY(cache.residentBytes() > 0ULL);

    QVERIFY(isOk(src->reopenFromDirectory(dirFd.get(), "b.log")));
    QCOMPARE(cache.residentBytes(), 0ULL);
    QCOMPARE(src->size(), 19ULL);

    auto r2 = src->readSpan(0, buf);
    QVERIFY(isOk(r2));
    QCOMPARE(std::get<std::size_t>(r2), 19ULL);
    QCOMPARE(std::memcmp(buf.data(), "beta-longer-content", 19), 0);
}

void TestPreadByteSource::multiChunkUnalignedReadsAndCursorEdgeCases() {
    ScopedTempDir tmp;
    const auto path = tmp.file("multichunk.bin");
    constexpr std::size_t kTotalSize = (2 * kChunkBytes) + 517;
    std::vector<std::byte> expected(kTotalSize);
    for (std::size_t i = 0; i < kTotalSize; ++i) {
        expected[i] = static_cast<std::byte>(((i * 31ULL) + 7ULL) & 0xFFULL);
    }
    {
        std::ofstream ofs(path, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(expected.data()),
                  static_cast<std::streamsize>(expected.size()));
    }

    ChunkCacheCoordinator cache;
    auto srcRes = PreadByteSource::open(path.string(), 40, cache);
    QVERIFY(isOk(srcRes));
    auto src = std::get<std::unique_ptr<PreadByteSource>>(std::move(srcRes));
    QCOMPARE(src->size(), static_cast<std::uint64_t>(kTotalSize));

    // Unaligned read crossing chunk 0 -> chunk 1 boundary.
    constexpr ByteOffset kCrossOffset = kChunkBytes - 37;
    std::vector<std::byte> crossBuf(200);
    auto crossRes = src->readSpan(kCrossOffset, crossBuf);
    QVERIFY(isOk(crossRes));
    QCOMPARE(std::get<std::size_t>(crossRes), 200ULL);
    QCOMPARE(std::memcmp(crossBuf.data(), expected.data() + kCrossOffset, 200), 0);

    // Partial read at end of final chunk.
    constexpr ByteOffset kTailOffset = (2 * kChunkBytes) + 400;
    std::vector<std::byte> tailBuf(500);
    auto tailRes = src->readSpan(kTailOffset, tailBuf);
    QVERIFY(isOk(tailRes));
    QCOMPARE(std::get<std::size_t>(tailRes), 117ULL);
    QCOMPARE(std::memcmp(tailBuf.data(), expected.data() + kTailOffset, 117), 0);

    // Unaligned readChunk aligns down and hits cache on subsequent access.
    auto unalignedChunk = src->readChunk(kChunkBytes + 99);
    QVERIFY(isOk(unalignedChunk));
    QCOMPARE(std::get<std::shared_ptr<const ChunkBuffer>>(unalignedChunk)->validBytes, kChunkBytes);
    QVERIFY(cache.hitCount() >= 1ULL);

    // Offset exceeding off_t::max returns IoError from both readChunk and readSpan.
    constexpr ByteOffset kOverflowOffset =
        (std::numeric_limits<ByteOffset>::max() / kChunkBytes) * kChunkBytes;
    auto ovChunk = src->readChunk(kOverflowOffset);
    QVERIFY(!isOk(ovChunk));
    QCOMPARE(getError(ovChunk).code, ErrorCode::IoError);

    std::vector<std::byte> smallBuf(32);
    auto ovSpan = src->readSpan(kOverflowOffset, smallBuf);
    QVERIFY(!isOk(ovSpan));
    QCOMPARE(getError(ovSpan).code, ErrorCode::IoError);

    // Sequential cursor empty read, position tracking, EOF, and overflow error.
    auto curRes = src->openSequentialCursor(10);
    QVERIFY(isOk(curRes));
    auto cur = std::get<std::unique_ptr<ISequentialCursor>>(std::move(curRes));
    QCOMPARE(cur->position(), 10ULL);

    auto emptyRead = cur->readNext(std::span<std::byte>{});
    QVERIFY(isOk(emptyRead));
    QCOMPARE(std::get<std::size_t>(emptyRead), 0ULL);
    QCOMPARE(cur->position(), 10ULL);

    auto normalRead = cur->readNext(smallBuf);
    QVERIFY(isOk(normalRead));
    QCOMPARE(std::get<std::size_t>(normalRead), 32ULL);
    QCOMPARE(cur->position(), 42ULL);
    QCOMPARE(std::memcmp(smallBuf.data(), expected.data() + 10, 32), 0);

    auto eofCurRes = src->openSequentialCursor(kTotalSize);
    QVERIFY(isOk(eofCurRes));
    auto eofCur = std::get<std::unique_ptr<ISequentialCursor>>(std::move(eofCurRes));
    auto eofRead = eofCur->readNext(smallBuf);
    QVERIFY(isOk(eofRead));
    QCOMPARE(std::get<std::size_t>(eofRead), 0ULL);

    auto ovCurRes = src->openSequentialCursor(kOverflowOffset);
    QVERIFY(isOk(ovCurRes));
    auto ovCur = std::get<std::unique_ptr<ISequentialCursor>>(std::move(ovCurRes));
    auto ovCurRead = ovCur->readNext(smallBuf);
    QVERIFY(!isOk(ovCurRead));
    QCOMPARE(getError(ovCurRead).code, ErrorCode::IoError);
    QCOMPARE(ovCur->position(), kOverflowOffset);
}

void TestPreadByteSource::cacheCoordinatorAllBranches() {
    ChunkCacheCoordinator cache;
    constexpr std::size_t kChunk = ChunkCacheCoordinator::kChunkBytes;

    auto makeBuf = [](std::size_t bytes, std::byte fill) {
        auto b = std::make_shared<ChunkBuffer>();
        b->data.assign(bytes, fill);
        b->validBytes = bytes;
        return b;
    };

    // Empty loader, error-returning loader, null-buffer loader.
    auto emptyLoaderRes = cache.acquireOrLoad(1, 0, ChunkCacheCoordinator::LoaderFn{});
    QVERIFY(!isOk(emptyLoaderRes));
    QCOMPARE(getError(emptyLoaderRes).code, ErrorCode::IoError);

    auto errLoaderRes =
        cache.acquireOrLoad(1, 0, [](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
            return makeError(ErrorCode::PermissionDenied, "denied");
        });
    QVERIFY(!isOk(errLoaderRes));
    QCOMPARE(getError(errLoaderRes).code, ErrorCode::PermissionDenied);

    auto nullBufRes =
        cache.acquireOrLoad(1, 0, [](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
            return std::shared_ptr<ChunkBuffer>{};
        });
    QVERIFY(!isOk(nullBufRes));
    QCOMPARE(getError(nullBufRes).code, ErrorCode::IoError);

    // Buffer with empty data vector accounts validBytes.
    auto validOnlyRes =
        cache.acquireOrLoad(1, 0, [](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
            auto b = std::make_shared<ChunkBuffer>();
            b->validBytes = 128;
            return b;
        });
    QVERIFY(isOk(validOnlyRes));
    QCOMPARE(cache.residentBytes(), 128ULL);

    // Cache hit increments hitCount.
    auto hitRes = cache.acquireOrLoad(1, 0, [](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
        return makeError(ErrorCode::IoError, "should not reload");
    });
    QVERIFY(isOk(hitRes));
    QCOMPARE(cache.hitCount(), 1ULL);
    cache.clearTab(1);
    QCOMPARE(cache.residentBytes(), 0ULL);

    // Loader exception notifies coalesced waiter with IoError and rethrows to caller.
    {
        std::latch entered(1);
        std::latch release(1);
        bool caughtException = false;
        Result<std::shared_ptr<const ChunkBuffer>> waiterRes;

        std::thread t1([&]() {
            try {
                (void)cache.acquireOrLoad(2, 0,
                                          [&](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
                                              entered.count_down();
                                              release.wait();
                                              throw std::runtime_error("loader boom");
                                          });
            } catch (const std::runtime_error&) {
                caughtException = true;
            }
        });
        entered.wait();
        std::thread t2([&]() {
            waiterRes =
                cache.acquireOrLoad(2, 0, [](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
                    return makeError(ErrorCode::IoError, "unused");
                });
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        release.count_down();
        t1.join();
        t2.join();

        QVERIFY(caughtException);
        QVERIFY(!isOk(waiterRes));
        QCOMPARE(getError(waiterRes).code, ErrorCode::IoError);
    }

    // Invalidation (clearTab) and releaseTab while in-flight skip caching stale buffer.
    {
        std::latch entered(1);
        std::latch release(1);
        Result<std::shared_ptr<const ChunkBuffer>> loadRes;
        std::thread t1([&]() {
            loadRes =
                cache.acquireOrLoad(3, 0, [&](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
                    entered.count_down();
                    release.wait();
                    return makeBuf(64, std::byte{0x11});
                });
        });
        entered.wait();
        cache.clearTab(3);
        release.count_down();
        t1.join();
        QVERIFY(isOk(loadRes));
        QCOMPARE(cache.residentBytes(), 0ULL);
    }
    {
        std::latch entered(1);
        std::latch release(1);
        Result<std::shared_ptr<const ChunkBuffer>> loadRes;
        std::thread t1([&]() {
            loadRes =
                cache.acquireOrLoad(4, 0, [&](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
                    entered.count_down();
                    release.wait();
                    return makeBuf(64, std::byte{0x22});
                });
        });
        entered.wait();
        cache.releaseTab(4);
        release.count_down();
        t1.join();
        QVERIFY(isOk(loadRes));
        QCOMPARE(cache.residentBytes(), 0ULL);
    }

    // Per-tab eviction skipping interleaved other-tab entries and pinned entries.
    cache.setActiveTab(10);
    auto tab10PinRes =
        cache.acquireOrLoad(10, 0, [&](ByteOffset) { return makeBuf(kChunk, std::byte{1}); });
    QVERIFY(isOk(tab10PinRes));
    auto tab10Pin = std::get<std::shared_ptr<const ChunkBuffer>>(std::move(tab10PinRes));
    tab10PinRes = Error{};

    auto tab11PinRes =
        cache.acquireOrLoad(11, 0, [&](ByteOffset) { return makeBuf(kChunk, std::byte{2}); });
    QVERIFY(isOk(tab11PinRes));
    auto tab11Pin = std::get<std::shared_ptr<const ChunkBuffer>>(std::move(tab11PinRes));
    tab11PinRes = Error{};

    QVERIFY(isOk(cache.acquireOrLoad(10, kChunk,
                                     [&](ByteOffset) { return makeBuf(kChunk, std::byte{3}); })));
    QVERIFY(isOk(cache.acquireOrLoad(10, 2 * kChunk,
                                     [&](ByteOffset) { return makeBuf(kChunk, std::byte{4}); })));
    QCOMPARE(cache.residentBytes(), 4 * kChunk);

    // Lowering tab 10 quota evicts unpinned tab 10 chunks while skipping tab 11 and pinned chunk.
    cache.setPerTabQuotaBytes(10, kChunk);
    QCOMPARE(cache.residentBytes(), 2 * kChunk);

    // Pass 1 skips pinned background tab 11 and Pass 2 evicts unpinned active tab 10 chunk.
    QVERIFY(isOk(cache.acquireOrLoad(10, kChunk,
                                     [&](ByteOffset) { return makeBuf(kChunk, std::byte{5}); })));
    cache.setPerTabQuotaBytes(10, 4 * kChunk);
    QVERIFY(isOk(cache.acquireOrLoad(10, 2 * kChunk,
                                     [&](ByteOffset) { return makeBuf(kChunk, std::byte{6}); })));
    cache.setGlobalCeilingBytes(2 * kChunk);
    QCOMPARE(cache.residentBytes(), 2 * kChunk);

    // Releasing pins and dropping global ceiling to 0 evicts everything.
    tab10Pin.reset();
    tab11Pin.reset();
    cache.setGlobalCeilingBytes(0);
    QCOMPARE(cache.residentBytes(), 0ULL);
    cache.setGlobalCeilingBytes(kDefaultGlobalCacheCeilingBytes);

    // invalidateTabFromOffset with unknown tab, preceding chunk kept, overlapping/after dropped.
    cache.invalidateTabFromOffset(999, 0);
    cache.clearTab(999);
    QVERIFY(isOk(
        cache.acquireOrLoad(20, 0, [&](ByteOffset) { return makeBuf(kChunk, std::byte{7}); })));
    QVERIFY(isOk(cache.acquireOrLoad(20, kChunk,
                                     [&](ByteOffset) { return makeBuf(kChunk, std::byte{8}); })));
    QVERIFY(isOk(cache.acquireOrLoad(20, 2 * kChunk,
                                     [&](ByteOffset) { return makeBuf(kChunk, std::byte{9}); })));
    QVERIFY(isOk(
        cache.acquireOrLoad(21, 0, [&](ByteOffset) { return makeBuf(kChunk, std::byte{10}); })));
    QCOMPARE(cache.residentBytes(), 4 * kChunk);

    cache.invalidateTabFromOffset(20, kChunk + 10);
    QCOMPARE(cache.residentBytes(), 2 * kChunk);

    // clearTab preserves other tabs; releaseTab handles background and active tabs.
    cache.clearTab(20);
    QCOMPARE(cache.residentBytes(), kChunk);
    cache.setActiveTab(21);
    cache.releaseTab(20);
    QCOMPARE(cache.residentBytes(), kChunk);
    cache.releaseTab(21);
    QCOMPARE(cache.residentBytes(), 0ULL);
}

void TestPreadByteSource::multiTabPerTabLruIsolation() {
    ChunkCacheCoordinator cache;
    constexpr std::size_t kChunk = ChunkCacheCoordinator::kChunkBytes;
    cache.setGlobalCeilingBytes(10 * kChunk);
    cache.setPerTabQuotaBytes(1, 2 * kChunk);
    cache.setPerTabQuotaBytes(2, 2 * kChunk);
    cache.setPerTabQuotaBytes(3, 2 * kChunk);
    cache.setActiveTab(1);

    auto makeBuf = [](std::byte fill) {
        auto b = std::make_shared<ChunkBuffer>();
        b->data.assign(kChunk, fill);
        b->validBytes = kChunk;
        return b;
    };

    auto loadChunk = [&](TabId tab, ByteOffset off, std::byte tag) -> std::byte {
        auto res =
            cache.acquireOrLoad(tab, off, [&](ByteOffset) -> Result<std::shared_ptr<ChunkBuffer>> {
                return makeBuf(tag);
            });
        if (!isOk(res)) {
            return std::byte{0xFF};
        }
        return std::get<std::shared_ptr<const ChunkBuffer>>(std::move(res))->data.front();
    };

    // Load 2 chunks into tabs 1, 2, 3 (total 6 chunks).
    QCOMPARE(loadChunk(1, 0, std::byte{10}), std::byte{10});
    QCOMPARE(loadChunk(1, kChunk, std::byte{11}), std::byte{11});
    QCOMPARE(loadChunk(2, 0, std::byte{20}), std::byte{20});
    QCOMPARE(loadChunk(2, kChunk, std::byte{21}), std::byte{21});
    QCOMPARE(loadChunk(3, 0, std::byte{30}), std::byte{30});
    QCOMPARE(loadChunk(3, kChunk, std::byte{31}), std::byte{31});
    QCOMPARE(cache.residentBytes(), 6 * kChunk);

    // Hit tab 1 offset 0 so offset kChunk becomes tab 1's LRU victim.
    QCOMPARE(loadChunk(1, 0, std::byte{99}), std::byte{10});
    // Loading 3rd chunk into tab 1 must evict tab 1 offset kChunk only (tabs 2 & 3 untouched).
    QCOMPARE(loadChunk(1, 2 * kChunk, std::byte{12}), std::byte{12});
    QCOMPARE(cache.residentBytes(), 6 * kChunk);
    QCOMPARE(loadChunk(2, 0, std::byte{99}), std::byte{20});
    QCOMPARE(loadChunk(3, 0, std::byte{99}), std::byte{30});
    QCOMPARE(loadChunk(1, 0, std::byte{99}), std::byte{10});

    // invalidateTabFromOffset(2, kChunk) drops only tab 2 offset kChunk.
    cache.invalidateTabFromOffset(2, kChunk);
    QCOMPARE(cache.residentBytes(), 5 * kChunk);
    QCOMPARE(loadChunk(2, 0, std::byte{99}), std::byte{20});
    QCOMPARE(loadChunk(3, kChunk, std::byte{99}), std::byte{31});

    // clearTab(3) drops only tab 3's 2 chunks.
    cache.clearTab(3);
    QCOMPARE(cache.residentBytes(), 3 * kChunk);
    QCOMPARE(loadChunk(1, 2 * kChunk, std::byte{99}), std::byte{12});

    // releaseTab(1) drops only tab 1's 2 chunks; tab 2 offset 0 stays resident.
    cache.releaseTab(1);
    QCOMPARE(cache.residentBytes(), 1 * kChunk);
    QCOMPARE(loadChunk(2, 0, std::byte{99}), std::byte{20});
    cache.releaseTab(2);
    QCOMPARE(cache.residentBytes(), 0ULL);
}

void TestPreadByteSource::uniqueFdSemantics() {
    UniqueFd empty;
    QVERIFY(!empty.isValid());
    QVERIFY(!static_cast<bool>(empty));
    QCOMPARE(empty.get(), -1);
    QCOMPARE(empty.release(), -1);
    empty.reset();
    QVERIFY(!empty.isValid());

    int pipeFds[2] = {-1, -1};
    QCOMPARE(::pipe(pipeFds), 0);
    UniqueFd readEnd(pipeFds[0]);
    UniqueFd writeEnd(pipeFds[1]);
    QVERIFY(readEnd.isValid());
    QVERIFY(static_cast<bool>(readEnd));
    QCOMPARE(readEnd.get(), pipeFds[0]);

    // Resetting to same fd is a no-op.
    readEnd.reset(pipeFds[0]);
    QCOMPARE(readEnd.get(), pipeFds[0]);

    // Move construct and move assign (including overwriting an open fd and self-move).
    UniqueFd movedCtor(std::move(readEnd));
    QVERIFY(!readEnd.isValid());
    QCOMPARE(movedCtor.get(), pipeFds[0]);

    UniqueFd movedAssign;
    movedAssign = std::move(movedCtor);
    QVERIFY(!movedCtor.isValid());
    QCOMPARE(movedAssign.get(), pipeFds[0]);

    movedAssign = std::move(writeEnd);
    QVERIFY(!writeEnd.isValid());
    QCOMPARE(movedAssign.get(), pipeFds[1]);

    UniqueFd* selfPtr = &movedAssign;
    *selfPtr = std::move(movedAssign);
    QCOMPARE(movedAssign.get(), pipeFds[1]);

    const int released = movedAssign.release();
    QCOMPARE(released, pipeFds[1]);
    QVERIFY(!movedAssign.isValid());
    QCOMPARE(::close(released), 0);
}

QTEST_MAIN(TestPreadByteSource)
#include "tst_pread_byte_source.moc"
