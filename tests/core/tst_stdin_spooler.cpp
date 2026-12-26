// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "TestFixtures.h"

#include "qlogg/core/StagingDir.h"
#include "qlogg/core/StdinSpooler.h"

#include <QtTest>

#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <stop_token>
#include <string>
#include <sys/file.h>
#include <unistd.h>

using namespace qlogg::core;
using qlogg::test::ScopedTempDir;

class TestStdinSpooler final : public QObject {
    Q_OBJECT

private slots:
    void rejectsInteractiveTty();
    void zeroBytePipeEofCreatesEmptyTab();
    void stagingDirLockOrphanAndQuotaRules();
    void capBreachPreservesCompletePrefixLines();
    void capBreachWithZeroCompleteLinesUnlinks();
    void cancelUnlinksStagingDir();
};

void TestStdinSpooler::rejectsInteractiveTty() {
    ScopedTempDir tmp;
    StagingOptions opts;
    opts.baseDir = tmp.path();
    std::stop_source stop;

    int pipeFds[2]{-1, -1};
    QCOMPARE(::pipe(pipeFds), 0);
    UniqueFd rfd(pipeFds[0]);
    UniqueFd wfd(pipeFds[1]);

    auto res = StdinSpooler::spool(rfd.get(), opts, {}, stop.get_token(), [](int) { return true; });
    QVERIFY(!isOk(res));
    QCOMPARE(getError(res).code, ErrorCode::InvalidInput);
}

void TestStdinSpooler::zeroBytePipeEofCreatesEmptyTab() {
    ScopedTempDir tmp;
    StagingOptions opts;
    opts.baseDir = tmp.path();
    std::stop_source stop;

    int pipeFds[2]{-1, -1};
    QCOMPARE(::pipe(pipeFds), 0);
    UniqueFd rfd(pipeFds[0]);
    ::close(pipeFds[1]); // Immediate EOF.

    auto res = StdinSpooler::spool(rfd.get(), opts, {}, stop.get_token());
    QVERIFY(isOk(res));
    auto handle = std::get<StagedHandle>(std::move(res));
    QVERIFY(handle.isComplete);
    QVERIFY(!handle.truncated);
    QVERIFY(handle.warnings.empty());
    QVERIFY(std::filesystem::exists(handle.contentPath));
    QCOMPARE(std::filesystem::file_size(handle.contentPath), std::uintmax_t{0});
    QVERIFY(std::filesystem::exists(handle.dirPath / "meta.json"));
}

void TestStdinSpooler::stagingDirLockOrphanAndQuotaRules() {
    ScopedTempDir tmp;
    const auto base = tmp.path();

    // Young .tmp directory (< 60 s) must NOT be deleted by cleanupOrphans.
    const auto youngTmp = base / "123-1-deadbeef.tmp";
    std::filesystem::create_directories(youngTmp);

    // Locked final directory must NOT be deleted by cleanupOrphans or evictToQuota.
    StagingOptions opts;
    opts.baseDir = base;
    opts.freeReserveBytes = 0;
    auto lockedRes = StagingDir::create(opts, "locked.log", "/src/locked.log");
    QVERIFY(isOk(lockedRes));
    auto lockedStaging = std::get<StagingDir>(std::move(lockedRes));
    {
        const std::string payload(1024, 'L');
        QCOMPARE(::write(lockedStaging.contentFd(), payload.data(), payload.size()),
                 static_cast<ssize_t>(payload.size()));
    }
    auto lockedHandle = std::get<StagedHandle>(lockedStaging.finalize(1024, true, false, {}));

    // Unlocked old directory should be cleaned by cleanupOrphans.
    const auto orphanDir = base / "999-1-00001111";
    std::filesystem::create_directories(orphanDir);
    {
        std::ofstream ofs(orphanDir / ".lock");
        ofs << "";
    }
    {
        std::ofstream ofs(orphanDir / "content.log");
        ofs << "stale\n";
    }

    auto cleaned = StagingDir::cleanupOrphans(base, std::chrono::seconds{60});
    QVERIFY(isOk(cleaned));
    QVERIFY(std::filesystem::exists(youngTmp));
    QVERIFY(std::filesystem::exists(lockedHandle.dirPath));
    QVERIFY(!std::filesystem::exists(orphanDir));

    // Locked directory exceeds quota of 512 bytes -> must remain and reject new create().
    auto remaining = StagingDir::evictToQuota(512, base);
    QVERIFY(isOk(remaining));
    QVERIFY(std::get<std::uint64_t>(remaining) >= 1024ULL);
    QVERIFY(std::filesystem::exists(lockedHandle.dirPath));

    opts.cacheQuotaBytes = 512;
    auto rejected = StagingDir::create(opts, "too_big.log", "/src/too_big.log");
    QVERIFY(!isOk(rejected));
    QCOMPARE(getError(rejected).code, ErrorCode::OutOfSpace);
}

void TestStdinSpooler::capBreachPreservesCompletePrefixLines() {
    ScopedTempDir tmp;
    StagingOptions opts;
    opts.baseDir = tmp.path();
    opts.freeReserveBytes = 100;
    opts.maxUncompressedBytes = 18; // "line1\nline2\nPARTIA" -> keeps "line1\nline2\n" (12 B).
    opts.statVfsFn = [](const std::filesystem::path&) -> Result<std::uint64_t> {
        return 1024ULL * 1024ULL;
    };

    int pipeFds[2]{-1, -1};
    QCOMPARE(::pipe(pipeFds), 0);
    UniqueFd rfd(pipeFds[0]);
    const char* msg = "line1\nline2\nPARTIAL_TAIL_DATA";
    QCOMPARE(::write(pipeFds[1], msg, std::strlen(msg)), static_cast<ssize_t>(std::strlen(msg)));
    ::close(pipeFds[1]);

    std::stop_source stop;
    auto res = StdinSpooler::spool(rfd.get(), opts, {}, stop.get_token());
    QVERIFY(isOk(res));
    auto handle = std::get<StagedHandle>(std::move(res));
    QVERIFY(handle.truncated);
    QVERIFY(!handle.warnings.empty());

    std::ifstream ifs(handle.contentPath, std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    QCOMPARE(content, std::string("line1\nline2\n"));
}

void TestStdinSpooler::capBreachWithZeroCompleteLinesUnlinks() {
    ScopedTempDir tmp;
    StagingOptions opts;
    opts.baseDir = tmp.path();
    opts.freeReserveBytes = 0;
    opts.maxUncompressedBytes = 10;
    opts.statVfsFn = [](const std::filesystem::path&) -> Result<std::uint64_t> {
        return 1024ULL * 1024ULL;
    };

    int pipeFds[2]{-1, -1};
    QCOMPARE(::pipe(pipeFds), 0);
    UniqueFd rfd(pipeFds[0]);
    const char* msg = "NO_NEWLINE_AT_ALL_EVER";
    QCOMPARE(::write(pipeFds[1], msg, std::strlen(msg)), static_cast<ssize_t>(std::strlen(msg)));
    ::close(pipeFds[1]);

    std::stop_source stop;
    auto res = StdinSpooler::spool(rfd.get(), opts, {}, stop.get_token());
    QVERIFY(!isOk(res));
    QCOMPARE(getError(res).code, ErrorCode::OutOfSpace);

    // No staging directory should remain.
    std::size_t entries = 0;
    for (const auto& e : std::filesystem::directory_iterator(tmp.path())) {
        (void)e;
        ++entries;
    }
    QCOMPARE(entries, std::size_t{0});
}

void TestStdinSpooler::cancelUnlinksStagingDir() {
    ScopedTempDir tmp;
    StagingOptions opts;
    opts.baseDir = tmp.path();
    opts.freeReserveBytes = 0;

    int pipeFds[2]{-1, -1};
    QCOMPARE(::pipe(pipeFds), 0);
    UniqueFd rfd(pipeFds[0]);
    UniqueFd wfd(pipeFds[1]);

    std::stop_source stop;
    stop.request_stop();
    auto res = StdinSpooler::spool(rfd.get(), opts, {}, stop.get_token());
    QVERIFY(!isOk(res));
    QCOMPARE(getError(res).code, ErrorCode::Cancelled);
}

QTEST_MAIN(TestStdinSpooler)
#include "tst_stdin_spooler.moc"
