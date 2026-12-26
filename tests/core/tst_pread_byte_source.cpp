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
#include <filesystem>
#include <fstream>
#include <latch>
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

QTEST_MAIN(TestPreadByteSource)
#include "tst_pread_byte_source.moc"
