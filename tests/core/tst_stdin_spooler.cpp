// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "TestFixtures.h"

#include "qlogg/core/StagingDir.h"
#include "qlogg/core/StdinSpooler.h"

#include <QtTest>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <latch>
#include <optional>
#include <stop_token>
#include <string>
#include <sys/file.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace qlogg::core;
using qlogg::test::ScopedTempDir;

namespace {

class ScopedEnvVar {
public:
    explicit ScopedEnvVar(const char* name) : name_(name) {
        if (const char* current = std::getenv(name_); current != nullptr) {
            hadOriginal_ = true;
            originalValue_ = current;
        }
    }

    ~ScopedEnvVar() {
        if (hadOriginal_) {
            ::setenv(name_, originalValue_.c_str(), 1);
        } else {
            ::unsetenv(name_);
        }
    }

    ScopedEnvVar(const ScopedEnvVar&) = delete;
    ScopedEnvVar& operator=(const ScopedEnvVar&) = delete;

    void set(const std::string& value) {
        ::setenv(name_, value.c_str(), 1);
    }

    void unset() {
        ::unsetenv(name_);
    }

private:
    const char* name_;
    bool hadOriginal_ = false;
    std::string originalValue_;
};

std::string readAllFile(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

} // namespace

class TestStdinSpooler final : public QObject {
    Q_OBJECT

private slots:
    void rejectsInteractiveTty();
    void zeroBytePipeEofCreatesEmptyTab();
    void stagingDirLockOrphanAndQuotaRules();
    void capBreachPreservesCompletePrefixLines();
    void capBreachWithZeroCompleteLinesUnlinks();
    void cancelUnlinksStagingDir();
    void stagingDirLifecycleJsonEscapeEnvAndFreeSpace();
    void stagingDirCleanupOrphansEvictOrderAndCreateErrors();
    void stdinSpoolerEdgesErrorsCallbacksAndMidStreamCaps();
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

void TestStdinSpooler::stagingDirLifecycleJsonEscapeEnvAndFreeSpace() {
    ScopedTempDir tmp;

    // 1. defaultBaseDir() precedence: XDG_CACHE_HOME -> HOME -> temp_directory_path().
    {
        ScopedEnvVar xdgGuard("XDG_CACHE_HOME");
        ScopedEnvVar homeGuard("HOME");

        const auto fakeXdg = tmp.file("xdg_cache");
        xdgGuard.set(fakeXdg.string());
        QCOMPARE(StagingDir::defaultBaseDir(), fakeXdg / "qlogg" / "extracted");

        // StagingDir::create with empty baseDir resolves via defaultBaseDir().
        StagingOptions defaultOpts;
        defaultOpts.freeReserveBytes = 0;
        auto createdRes = StagingDir::create(defaultOpts, "env.log", "/tmp/env.log");
        QVERIFY(isOk(createdRes));
        auto created = std::get<StagingDir>(std::move(createdRes));
        QVERIFY(std::filesystem::exists(created.dirPath()));
        QVERIFY(created.contentFd() >= 0);
        QVERIFY(created.lockFd() >= 0);
        created.discard();
        QVERIFY(created.dirPath().empty());

        xdgGuard.unset();
        const auto fakeHome = tmp.file("home_dir");
        homeGuard.set(fakeHome.string());
        QCOMPARE(StagingDir::defaultBaseDir(), fakeHome / ".cache" / "qlogg" / "extracted");

        homeGuard.unset();
        QCOMPARE(StagingDir::defaultBaseDir(),
                 std::filesystem::temp_directory_path() / "qlogg" / "extracted");
    }

    // 2. queryFreeSpaceBytes: existing dir, nonexistent nested path, empty path, relative path.
    {
        auto r1 = StagingDir::queryFreeSpaceBytes(tmp.path());
        QVERIFY(isOk(r1));
        QVERIFY(std::get<std::uint64_t>(r1) > 0ULL);

        auto r2 = StagingDir::queryFreeSpaceBytes(tmp.path() / "a" / "b" / "c");
        QVERIFY(isOk(r2));

        auto r3 = StagingDir::queryFreeSpaceBytes(std::filesystem::path{});
        QVERIFY(isOk(r3));

        auto r4 = StagingDir::queryFreeSpaceBytes(
            std::filesystem::path("nonexistent_relative_qlogg_staging_probe"));
        QVERIFY(isOk(r4));
    }

    // 3. generateHexUuid returns 32 distinct lowercase hex characters.
    {
        auto u1 = StagingDir::generateHexUuid();
        auto u2 = StagingDir::generateHexUuid();
        QVERIFY(isOk(u1));
        QVERIFY(isOk(u2));
        QCOMPARE(std::get<std::string>(u1).size(), std::size_t{32});
        QVERIFY(std::get<std::string>(u1) != std::get<std::string>(u2));
    }

    // 4. Move constructor, move assignment onto active StagingDir, destructor auto-discard,
    //    inactive writeMetaJson/finalize errors, and full jsonEscape character coverage.
    {
        StagingDir inactive;
        QCOMPARE(getError(inactive.writeMetaJson("a", "b", 0, false, false)).code,
                 ErrorCode::InvalidInput);
        QCOMPARE(getError(inactive.finalize(0, false, false, {})).code, ErrorCode::InvalidInput);
        inactive.discard(); // no-op on empty StagingDir

        StagingOptions opts;
        opts.baseDir = tmp.file("move_base");
        opts.freeReserveBytes = 0;

        auto s1Res = StagingDir::create(opts, "first.log", "/first");
        QVERIFY(isOk(s1Res));
        StagingDir s1 = std::get<StagingDir>(std::move(s1Res));
        const std::filesystem::path s1Dir = s1.dirPath();
        QVERIFY(std::filesystem::exists(s1Dir));

        auto s2Res = StagingDir::create(opts, "second.log", "/second");
        QVERIFY(isOk(s2Res));
        StagingDir s2 = std::get<StagingDir>(std::move(s2Res));
        const std::filesystem::path s2Dir = s2.dirPath();

        // Move-assign active s2 onto active s1: s1's original dir must be discarded!
        s1 = std::move(s2);
        QVERIFY(!std::filesystem::exists(s1Dir));
        QVERIFY(std::filesystem::exists(s2Dir));

        // Exercise every escape branch in jsonEscape: \\, ", \b, \f, \n, \r, \t, \x01, \x1f.
        const std::string trickyName = "a\\b\"c\bd\fe\nf\rg\th\x01\x1fz";
        QVERIFY(isOk(s1.writeMetaJson(trickyName, "/src/\"path\"\\1", 42, true, true)));
        const std::string meta = readAllFile(s1.dirPath() / "meta.json");
        QVERIFY(meta.find("a\\\\b\\\"c\\bd\\fe\\nf\\rg\\th\\u0001\\u001fz") != std::string::npos);
        QVERIFY(meta.find("\"isComplete\": true") != std::string::npos);
        QVERIFY(meta.find("\"truncated\": true") != std::string::npos);

        // Move-construct s3 from s1, let s3 fall out of scope while active -> auto-discard!
        {
            StagingDir s3(std::move(s1));
            QVERIFY(std::filesystem::exists(s3.dirPath()));
        }
        QVERIFY(!std::filesystem::exists(s2Dir));
    }
}

void TestStdinSpooler::stagingDirCleanupOrphansEvictOrderAndCreateErrors() {
    ScopedTempDir tmp;

    // 1. Nonexistent baseDir returns 0 for both cleanupOrphans and evictToQuota.
    const auto missingBase = tmp.file("does_not_exist");
    auto cMissing = StagingDir::cleanupOrphans(missingBase);
    QVERIFY(isOk(cMissing));
    QCOMPARE(std::get<std::size_t>(cMissing), std::size_t{0});

    auto eMissing = StagingDir::evictToQuota(1024, missingBase);
    QVERIFY(isOk(eMissing));
    QCOMPARE(std::get<std::uint64_t>(eMissing), std::uint64_t{0});

    // 2. cleanupOrphans: stray file ignored, young .tmp kept, stale .tmp removed,
    //    unlocked dir without .lock removed, unlocked dir with .lock removed, locked kept.
    const auto base = tmp.file("cleanup_base");
    std::filesystem::create_directories(base);

    // Create the active locked staging dir FIRST because StagingDir::create() invokes
    // cleanupOrphans(base) internally before creating the new directory.
    StagingOptions opts;
    opts.baseDir = base;
    opts.freeReserveBytes = 0;
    auto lockedRes = StagingDir::create(opts, "locked.log", "/locked");
    QVERIFY(isOk(lockedRes));
    auto lockedHandle = std::get<StagedHandle>(
        std::get<StagingDir>(std::move(lockedRes)).finalize(0, true, false, {}));

    const auto strayFile = base / "stray.txt";
    {
        std::ofstream ofs(strayFile);
        ofs << "ignore me\n";
    }

    const auto youngTmp = base / "100-1-aaaa.tmp";
    std::filesystem::create_directories(youngTmp);

    const auto staleTmp = base / "100-2-bbbb.tmp";
    std::filesystem::create_directories(staleTmp);
    const auto twoHoursAgo = std::filesystem::file_time_type::clock::now() - std::chrono::hours(2);
    std::filesystem::last_write_time(staleTmp, twoHoursAgo);

    const auto unlockedNoLock = base / "100-3-cccc";
    std::filesystem::create_directories(unlockedNoLock);
    {
        std::ofstream ofs(unlockedNoLock / "content.log");
        ofs << "orphan without lock\n";
    }

    auto cleanedRes = StagingDir::cleanupOrphans(base, std::chrono::seconds{60});
    QVERIFY(isOk(cleanedRes));
    QVERIFY(std::get<std::size_t>(cleanedRes) >= 2U);
    QVERIFY(std::filesystem::exists(strayFile));
    QVERIFY(std::filesystem::exists(youngTmp));
    QVERIFY(!std::filesystem::exists(staleTmp));
    QVERIFY(!std::filesystem::exists(unlockedNoLock));
    QVERIFY(std::filesystem::exists(lockedHandle.dirPath));

    // 3. evictToQuota ordering, early-exit break, skipping .tmp / stray file / locked dir.
    const auto evictBase = tmp.file("evict_base");
    std::filesystem::create_directories(evictBase);
    {
        std::ofstream ofs(evictBase / "stray.txt");
        ofs << "stray";
    }
    std::filesystem::create_directories(evictBase / "99-1-ignore.tmp");

    auto makeDirWithBytes = [&](const std::string& name, std::size_t bytes, bool createLock,
                                std::chrono::seconds age) {
        const auto d = evictBase / name;
        std::filesystem::create_directories(d);
        if (createLock) {
            std::ofstream lockOut(d / ".lock");
            lockOut << "";
        }
        std::ofstream dataOut(d / "content.log", std::ios::binary);
        dataOut << std::string(bytes, 'D');
        dataOut.close();
        std::filesystem::last_write_time(d, std::filesystem::file_time_type::clock::now() - age);
        return d;
    };

    const auto dOldest = makeDirWithBytes("1-1-oldest", 4096U, false, std::chrono::seconds{300});
    const auto dMiddle = makeDirWithBytes("1-2-middle", 4096U, true, std::chrono::seconds{200});
    const auto dNewest = makeDirWithBytes("1-3-newest", 4096U, true, std::chrono::seconds{10});

    // Under quota -> early return, nothing evicted.
    auto underRes = StagingDir::evictToQuota(100000U, evictBase);
    QVERIFY(isOk(underRes));
    QCOMPARE(std::get<std::uint64_t>(underRes), std::uint64_t{12288});
    QVERIFY(std::filesystem::exists(dOldest));

    // Evict to 5000 B: removes oldest (8192 left), removes middle (4096 left <= 5000 -> break!),
    // keeps newest!
    auto evRes = StagingDir::evictToQuota(5000U, evictBase);
    QVERIFY(isOk(evRes));
    QCOMPARE(std::get<std::uint64_t>(evRes), std::uint64_t{4096});
    QVERIFY(!std::filesystem::exists(dOldest));
    QVERIFY(!std::filesystem::exists(dMiddle));
    QVERIFY(std::filesystem::exists(dNewest));

    // 4. StagingDir::create error paths: baseDir is a regular file, statVfsFn error, low space,
    //    and cacheQuotaBytes == 0 disabling quota check.
    {
        StagingOptions badBaseOpts;
        badBaseOpts.baseDir = strayFile;
        badBaseOpts.freeReserveBytes = 0;
        QCOMPARE(getError(StagingDir::create(badBaseOpts, "a", "b")).code, ErrorCode::IoError);

        StagingOptions errStatOpts;
        errStatOpts.baseDir = tmp.file("err_stat");
        errStatOpts.statVfsFn = [](const std::filesystem::path&) -> Result<std::uint64_t> {
            return makeError(ErrorCode::IoError, "statvfs boom");
        };
        QCOMPARE(getError(StagingDir::create(errStatOpts, "a", "b")).code, ErrorCode::IoError);

        StagingOptions lowSpaceOpts;
        lowSpaceOpts.baseDir = tmp.file("low_space");
        lowSpaceOpts.freeReserveBytes = 1024;
        lowSpaceOpts.statVfsFn = [](const std::filesystem::path&) -> Result<std::uint64_t> {
            return std::uint64_t{512};
        };
        QCOMPARE(getError(StagingDir::create(lowSpaceOpts, "a", "b")).code, ErrorCode::OutOfSpace);

        StagingOptions noQuotaOpts;
        noQuotaOpts.baseDir = base;
        noQuotaOpts.cacheQuotaBytes = 0;
        noQuotaOpts.freeReserveBytes = 0;
        auto okNoQuota = StagingDir::create(noQuotaOpts, "unlimited", "/unlimited");
        QVERIFY(isOk(okNoQuota));
    }
}

void TestStdinSpooler::stdinSpoolerEdgesErrorsCallbacksAndMidStreamCaps() {
    ScopedTempDir tmp;
    std::stop_source stop;

    // 1. isInteractiveTty(-1) & invalid fd (-1) rejected.
    QVERIFY(!StdinSpooler::isInteractiveTty(-1));
    StagingOptions baseOpts;
    baseOpts.baseDir = tmp.file("spool_base");
    baseOpts.freeReserveBytes = 0;
    QCOMPARE(getError(StdinSpooler::spool(-1, baseOpts, {}, stop.get_token())).code,
             ErrorCode::InvalidInput);

    // 2. StagingDir::create failure propagates (low free space upfront).
    {
        int fds[2]{-1, -1};
        QCOMPARE(::pipe(fds), 0);
        UniqueFd rfd(fds[0]);
        UniqueFd wfd(fds[1]);
        QVERIFY(!StdinSpooler::isInteractiveTty(rfd.get()));

        StagingOptions lowOpts = baseOpts;
        lowOpts.freeReserveBytes = 4096;
        lowOpts.statVfsFn = [](const std::filesystem::path&) -> Result<std::uint64_t> {
            return std::uint64_t{100};
        };
        QCOMPARE(getError(StdinSpooler::spool(rfd.get(), lowOpts, {}, stop.get_token())).code,
                 ErrorCode::OutOfSpace);
    }

    // 3. Normal multi-line CRLF + unterminated final line with onReady + onProgress callbacks.
    {
        int fds[2]{-1, -1};
        QCOMPARE(::pipe(fds), 0);
        UniqueFd rfd(fds[0]);
        const std::string payload = "line1\r\nline2\nlast_no_nl";
        QCOMPARE(::write(fds[1], payload.data(), payload.size()),
                 static_cast<ssize_t>(payload.size()));
        ::close(fds[1]);

        std::filesystem::path readyPath;
        bool sawInProgress = false;
        bool sawComplete = false;
        std::uint64_t finalBytes = 0;

        auto res = StdinSpooler::spool(
            rfd.get(), baseOpts,
            [&](std::uint64_t bytes, bool complete) {
                if (complete) {
                    sawComplete = true;
                    finalBytes = bytes;
                } else {
                    sawInProgress = true;
                }
            },
            stop.get_token(), [](int) { return false; },
            [&](const std::filesystem::path& p) { readyPath = p; });
        QVERIFY(isOk(res));
        auto handle = std::get<StagedHandle>(std::move(res));
        QCOMPARE(readyPath, handle.contentPath);
        QVERIFY(sawInProgress);
        QVERIFY(sawComplete);
        QCOMPARE(finalBytes, static_cast<std::uint64_t>(payload.size()));
        QCOMPARE(readAllFile(handle.contentPath), payload);
    }

    // 4. read() I/O error (reading from a directory fd returns EISDIR) discards staging dir.
    {
        UniqueFd dirFd(::open(tmp.path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        QVERIFY(dirFd.isValid());
        auto errRes = StdinSpooler::spool(dirFd.get(), baseOpts, {}, stop.get_token(),
                                          [](int) { return false; });
        QVERIFY(!isOk(errRes));
        QCOMPARE(getError(errRes).code, ErrorCode::IoError);
    }

    // 5. statVfsFn error mid-stream (2nd call fails before writing first chunk -> OutOfSpace).
    {
        int fds[2]{-1, -1};
        QCOMPARE(::pipe(fds), 0);
        UniqueFd rfd(fds[0]);
        const char* msg = "hello\n";
        QCOMPARE(::write(fds[1], msg, std::strlen(msg)), static_cast<ssize_t>(std::strlen(msg)));
        ::close(fds[1]);

        int calls = 0;
        StagingOptions opts = baseOpts;
        opts.statVfsFn = [&](const std::filesystem::path&) -> Result<std::uint64_t> {
            ++calls;
            if (calls == 1) {
                return std::uint64_t{1024ULL * 1024ULL};
            }
            return makeError(ErrorCode::IoError, "statvfs mid-stream error");
        };
        QCOMPARE(getError(StdinSpooler::spool(rfd.get(), opts, {}, stop.get_token())).code,
                 ErrorCode::OutOfSpace);
    }

    // 6. Free space drops below reserve mid-stream (chunk 1 ok, chunk 2 below reserve) ->
    //    preserves chunk 1 with warning + onProgress(true).
    {
        int fds[2]{-1, -1};
        QCOMPARE(::pipe(fds), 0);
        UniqueFd rfd(fds[0]);
        UniqueFd wfd(fds[1]);

        std::latch chunk1Done(1);
        std::atomic<bool> released{false};
        std::thread writer([&]() {
            const char* c1 = "first_line\n";
            const ssize_t n1 = ::write(wfd.get(), c1, std::strlen(c1));
            (void)n1;
            chunk1Done.wait();
            const char* c2 = "second_line\n";
            const ssize_t n2 = ::write(wfd.get(), c2, std::strlen(c2));
            (void)n2;
            wfd.reset();
        });

        int calls = 0;
        bool sawTruncComplete = false;
        StagingOptions opts = baseOpts;
        opts.freeReserveBytes = 1000;
        opts.statVfsFn = [&](const std::filesystem::path&) -> Result<std::uint64_t> {
            ++calls;
            if (calls <= 2) {
                return std::uint64_t{100000};
            }
            return std::uint64_t{500}; // below freeReserveBytes on chunk 2
        };

        auto res = StdinSpooler::spool(
            rfd.get(), opts,
            [&](std::uint64_t, bool complete) {
                if (complete) {
                    sawTruncComplete = true;
                } else if (!released.exchange(true)) {
                    chunk1Done.count_down();
                }
            },
            stop.get_token());
        if (!released.exchange(true)) {
            chunk1Done.count_down();
        }
        writer.join();

        QVERIFY(isOk(res));
        auto handle = std::get<StagedHandle>(std::move(res));
        QVERIFY(handle.truncated);
        QVERIFY(sawTruncComplete);
        QCOMPARE(readAllFile(handle.contentPath), std::string("first_line\n"));
    }

    // 7. Partial chunk limited by writableBySpace (chunkLen > writableBySpace).
    {
        int fds[2]{-1, -1};
        QCOMPARE(::pipe(fds), 0);
        UniqueFd rfd(fds[0]);
        const char* msg = "alpha\nbeta_partial_tail";
        QCOMPARE(::write(fds[1], msg, std::strlen(msg)), static_cast<ssize_t>(std::strlen(msg)));
        ::close(fds[1]);

        int calls = 0;
        StagingOptions opts = baseOpts;
        opts.freeReserveBytes = 1000;
        opts.statVfsFn = [&](const std::filesystem::path&) -> Result<std::uint64_t> {
            ++calls;
            if (calls == 1) {
                return std::uint64_t{100000};
            }
            // writableBySpace = 10 B -> "alpha\nbeta" -> keeps "alpha\n"
            return std::uint64_t{1010};
        };
        auto res = StdinSpooler::spool(rfd.get(), opts, {}, stop.get_token());
        QVERIFY(isOk(res));
        auto handle = std::get<StagedHandle>(std::move(res));
        QVERIFY(handle.truncated);
        QCOMPARE(readAllFile(handle.contentPath), std::string("alpha\n"));
    }

    // 8. Exact maxUncompressedBytes reached on chunk 1, then chunk 2 triggers
    //    (bytesWritten >= maxUncompressedBytes) break, AND mid-stream cancellation test.
    {
        int fds[2]{-1, -1};
        QCOMPARE(::pipe(fds), 0);
        UniqueFd rfd(fds[0]);
        UniqueFd wfd(fds[1]);

        std::latch chunk1Done(1);
        std::atomic<bool> released{false};
        std::thread writer([&]() {
            const char* c1 = "exact10_b\n"; // 10 bytes == maxUncompressedBytes
            const ssize_t n1 = ::write(wfd.get(), c1, std::strlen(c1));
            (void)n1;
            chunk1Done.wait();
            const char* c2 = "overflow\n";
            const ssize_t n2 = ::write(wfd.get(), c2, std::strlen(c2));
            (void)n2;
            wfd.reset();
        });

        StagingOptions opts = baseOpts;
        opts.maxUncompressedBytes = 10;
        auto res = StdinSpooler::spool(
            rfd.get(), opts,
            [&](std::uint64_t, bool complete) {
                if (!complete && !released.exchange(true)) {
                    chunk1Done.count_down();
                }
            },
            stop.get_token());
        if (!released.exchange(true)) {
            chunk1Done.count_down();
        }
        writer.join();

        QVERIFY(isOk(res));
        auto handle = std::get<StagedHandle>(std::move(res));
        QVERIFY(handle.truncated);
        QCOMPARE(readAllFile(handle.contentPath), std::string("exact10_b\n"));
    }

    // 9. Mid-stream cancellation inside loop (after chunk 1) discards staging dir.
    {
        int fds[2]{-1, -1};
        QCOMPARE(::pipe(fds), 0);
        UniqueFd rfd(fds[0]);
        UniqueFd wfd(fds[1]);

        std::latch chunk1Done(1);
        std::atomic<bool> released{false};
        std::stop_source midStop;
        std::filesystem::path stagedPath;

        std::thread writer([&]() {
            const char* c1 = "chunk1\n";
            const ssize_t n1 = ::write(wfd.get(), c1, std::strlen(c1));
            (void)n1;
            chunk1Done.wait();
            wfd.reset();
        });

        auto res = StdinSpooler::spool(
            rfd.get(), baseOpts,
            [&](std::uint64_t, bool complete) {
                if (!complete && !released.exchange(true)) {
                    midStop.request_stop();
                    chunk1Done.count_down();
                }
            },
            midStop.get_token(), {}, [&](const std::filesystem::path& p) { stagedPath = p; });
        if (!released.exchange(true)) {
            chunk1Done.count_down();
        }
        writer.join();

        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::Cancelled);
        QVERIFY(!stagedPath.empty());
        QVERIFY(!std::filesystem::exists(stagedPath));
    }
}

QTEST_MAIN(TestStdinSpooler)
#include "tst_stdin_spooler.moc"
