// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "TestFixtures.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/FileWatchService.h"
#include "qlogg/core/PreadByteSource.h"

#include <QtTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace qlogg::core;
using qlogg::test::ScopedTempDir;

class TestFileWatchRotation final : public QObject {
    Q_OBJECT

private:
    struct EventRecorder {
        std::mutex mutex;
        std::condition_variable cv;
        std::vector<WatchEventKind> events;

        void push(WatchEventKind kind) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                events.push_back(kind);
            }
            cv.notify_all();
        }

        bool waitFor(WatchEventKind kind, int timeoutMs = 2000) {
            std::unique_lock<std::mutex> lock(mutex);
            return cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&]() {
                return std::find(events.begin(), events.end(), kind) != events.end();
            });
        }

        bool contains(WatchEventKind kind) {
            std::lock_guard<std::mutex> lock(mutex);
            return std::find(events.begin(), events.end(), kind) != events.end();
        }

        void clear() {
            std::lock_guard<std::mutex> lock(mutex);
            events.clear();
        }
    };

private slots:
    void inotifyRotationAndReregistration();
    void copytruncateDetected();
    void transientEnoentRecoversAsRotated();
    void deletedEmittedAfterEnoentWindow();
    void portalPrefixAndInjectableStatFs();
    void switchToDirectoryPortalReanchorsAndPolls();
    void inotifyFallbackActivated();
    void reopenFromDirectoryRejectsFifo();
    void startStopPollControlsAndErrorPaths();
};

void TestFileWatchRotation::inotifyRotationAndReregistration() {
    ScopedTempDir tmp;
    const auto path = tmp.file("app.log");
    {
        std::ofstream ofs(path);
        ofs << "line1\n";
    }

    FileWatchService watcher;
    EventRecorder rec;
    QVERIFY(isOk(watcher.start(path.string(), WatchOptions{100, {}},
                               [&](WatchEventKind k, const FileIdentity&) { rec.push(k); })));
    QCOMPARE(watcher.backendKind(), WatchBackendKind::HostInotify);

    // Rotate once via rename.
    const auto replacement1 = tmp.file("app.new1");
    {
        std::ofstream ofs(replacement1);
        ofs << "new1\n";
    }
    std::filesystem::rename(replacement1, path);
    QVERIFY(rec.waitFor(WatchEventKind::Rotated));

    // Append after rotation to verify watch descriptor was re-registered on the new inode.
    rec.clear();
    {
        std::ofstream ofs(path, std::ios::app);
        ofs << "after-rotation-extra-data\n";
    }
    QVERIFY(rec.waitFor(WatchEventKind::Appended));
    watcher.stop();
}

void TestFileWatchRotation::copytruncateDetected() {
    ScopedTempDir tmp;
    const auto path = tmp.file("copytrunc.log");
    {
        std::ofstream ofs(path);
        ofs << std::string(1024, 'L');
    }

    FileWatchService watcher;
    EventRecorder rec;
    QVERIFY(isOk(watcher.start(path.string(), WatchOptions{100, {}},
                               [&](WatchEventKind k, const FileIdentity&) { rec.push(k); })));

    QCOMPARE(::truncate(path.c_str(), 10), 0);
    QVERIFY(rec.waitFor(WatchEventKind::Truncated));
    watcher.stop();
}

void TestFileWatchRotation::transientEnoentRecoversAsRotated() {
    ScopedTempDir tmp;
    const auto path = tmp.file("transient.log");
    {
        std::ofstream ofs(path);
        ofs << "initial\n";
    }

    FileWatchService watcher;
    EventRecorder rec;
    QVERIFY(isOk(watcher.start(path.string(), WatchOptions{100, {}},
                               [&](WatchEventKind k, const FileIdentity&) { rec.push(k); })));

    // Remove and recreate within the 500 ms ENOENT retry window.
    std::filesystem::remove(path);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    {
        std::ofstream ofs(path);
        ofs << "recreated\n";
    }

    QVERIFY(rec.waitFor(WatchEventKind::Rotated, 2000));
    QVERIFY(!rec.contains(WatchEventKind::Deleted));
    watcher.stop();
}

void TestFileWatchRotation::deletedEmittedAfterEnoentWindow() {
    ScopedTempDir tmp;
    const auto path = tmp.file("gone.log");
    {
        std::ofstream ofs(path);
        ofs << "bye\n";
    }

    FileWatchService watcher;
    EventRecorder rec;
    QVERIFY(isOk(watcher.start(path.string(), WatchOptions{100, {}},
                               [&](WatchEventKind k, const FileIdentity&) { rec.push(k); })));

    std::filesystem::remove(path);
    QVERIFY(rec.waitFor(WatchEventKind::Deleted, 2000));
    watcher.stop();
}

void TestFileWatchRotation::portalPrefixAndInjectableStatFs() {
    QVERIFY(FileWatchService::isPortalPathPrefix("/run/user/1000/doc/abc123/app.log"));
    QVERIFY(FileWatchService::isPortalPathPrefix("/run/flatpak/doc/xyz789/app.log"));
    QVERIFY(!FileWatchService::isPortalPathPrefix("/var/log/syslog"));
    QVERIFY(!FileWatchService::isPortalPathPrefix("/run/user/notanumber/doc/x/app.log"));

    FileWatchService watcher;
    WatchOptions opts;
    opts.pollIntervalMs = 100;
    opts.statFsFn = [](const std::string&) -> Result<std::uint64_t> { return kFuseSuperMagic; };
    QVERIFY(isOk(watcher.start("/run/user/1000/doc/deadbeef/app.log", opts,
                               [](WatchEventKind, const FileIdentity&) {})));
    QCOMPARE(watcher.backendKind(), WatchBackendKind::PortalFstatPoll);
    watcher.stop();

    // Non-FUSE magic should remain HostInotify.
    opts.statFsFn = [](const std::string&) -> Result<std::uint64_t> { return 0xEF53ULL; };
    QVERIFY(isOk(watcher.start("/run/user/1000/doc/deadbeef/app.log", opts,
                               [](WatchEventKind, const FileIdentity&) {})));
    QCOMPARE(watcher.backendKind(), WatchBackendKind::HostInotify);
    watcher.stop();
}

void TestFileWatchRotation::switchToDirectoryPortalReanchorsAndPolls() {
    ScopedTempDir tmp;
    const auto path = tmp.file("portal.log");
    {
        std::ofstream ofs(path);
        ofs << "seed\n";
    }

    FileWatchService watcher;
    EventRecorder rec;
    QVERIFY(isOk(watcher.start(path.string(), WatchOptions{50, {}},
                               [&](WatchEventKind k, const FileIdentity&) { rec.push(k); })));

    UniqueFd dirFd(::open(tmp.path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    QVERIFY(dirFd.isValid());
    watcher.switchToDirectoryPortal(dirFd.get(), "portal.log");
    QCOMPARE(watcher.backendKind(), WatchBackendKind::PortalFstatPoll);

    // Caller still owns dirFd.
    struct stat st = {};
    QCOMPARE(::fstatat(dirFd.get(), "portal.log", &st, 0), 0);

    // No spurious rotation right after switch.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    QVERIFY(!rec.contains(WatchEventKind::Rotated));

    // Appending triggers Appended via fstatat polling.
    {
        std::ofstream ofs(path, std::ios::app);
        ofs << "appended via dir portal\n";
    }
    QVERIFY(rec.waitFor(WatchEventKind::Appended, 2000));
    watcher.stop();
}

void TestFileWatchRotation::inotifyFallbackActivated() {
    ScopedTempDir tmp;
    const auto path = tmp.file("fallback.log");
    {
        std::ofstream ofs(path);
        ofs << "init\n";
    }

    detail::setForceInotifyFallbackForTesting(true);
    FileWatchService watcher;
    EventRecorder rec;
    QVERIFY(isOk(watcher.start(path.string(), WatchOptions{100, {}},
                               [&](WatchEventKind k, const FileIdentity&) { rec.push(k); })));
    detail::setForceInotifyFallbackForTesting(false);

    QVERIFY(rec.waitFor(WatchEventKind::WatchFallbackActivated));
    QVERIFY(watcher.isFallbackActive());
    watcher.stop();
}

void TestFileWatchRotation::reopenFromDirectoryRejectsFifo() {
    ScopedTempDir tmp;
    const auto regPath = tmp.file("regular.log");
    {
        std::ofstream ofs(regPath);
        ofs << "ok\n";
    }
    const auto fifoPath = tmp.file("evil.fifo");
    QCOMPARE(::mkfifo(fifoPath.c_str(), 0600), 0);

    ChunkCacheCoordinator cache;
    auto srcRes = PreadByteSource::open(regPath.string(), 1, cache);
    QVERIFY(isOk(srcRes));
    auto src = std::get<std::unique_ptr<PreadByteSource>>(std::move(srcRes));

    UniqueFd dirFd(::open(tmp.path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    QVERIFY(dirFd.isValid());
    auto reopenRes = src->reopenFromDirectory(dirFd.get(), "evil.fifo");
    QVERIFY(!isOk(reopenRes));
    QCOMPARE(getError(reopenRes).code, ErrorCode::UnsupportedFormat);
}

void TestFileWatchRotation::startStopPollControlsAndErrorPaths() {
    ScopedTempDir tmp;

    // Empty path rejected.
    {
        FileWatchService watcher;
        auto res = watcher.start("", WatchOptions{}, nullptr);
        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::InvalidInput);
        watcher.stop();
        watcher.stop();
    }

    // queryFsMagic valid and nonexistent paths.
    {
        auto okMagic = FileWatchService::queryFsMagic(tmp.path().string());
        QVERIFY(isOk(okMagic));
        auto badMagic = FileWatchService::queryFsMagic(tmp.file("missing_dir").string());
        QVERIFY(!isOk(badMagic));
        QCOMPARE(getError(badMagic).code, ErrorCode::IoError);
    }

    // Portal prefix edge cases and statFsFn error / default queryFsMagic fallback.
    {
        QVERIFY(!FileWatchService::isPortalPathPrefix("/run/user/1000/other/a.log"));
        QVERIFY(!FileWatchService::isPortalPathPrefix("/run/user/"));
        FileWatchService watcher;
        WatchOptions opts;
        opts.pollIntervalMs = 20;
        opts.statFsFn = [](const std::string&) -> Result<std::uint64_t> {
            return makeError(ErrorCode::IoError, "statfs boom");
        };
        QVERIFY(isOk(watcher.start("/run/flatpak/doc/missing/a.log", opts, nullptr)));
        QCOMPARE(watcher.backendKind(), WatchBackendKind::HostInotify);
        watcher.stop();

        // Real queryFsMagic path on non-existent portal prefix (stays HostInotify).
        opts.statFsFn = {};
        QVERIFY(isOk(watcher.start("/run/flatpak/doc/nonexistent/a.log", opts, nullptr)));
        QCOMPARE(watcher.backendKind(), WatchBackendKind::HostInotify);
        watcher.stop();
    }

    // Nonexistent host path starts with !baselineValid, then creating the file anchors identity.
    {
        const auto path = tmp.file("late_create.log");
        FileWatchService watcher;
        EventRecorder rec;
        QVERIFY(isOk(watcher.start(path.string(), WatchOptions{25, {}},
                                   [&](WatchEventKind k, const FileIdentity&) { rec.push(k); })));
        QCOMPARE(watcher.lastIdentity().size, 0ULL);

        // Double start cleanly restarts watcher.
        QVERIFY(isOk(watcher.start(path.string(), WatchOptions{25, {}},
                                   [&](WatchEventKind k, const FileIdentity&) { rec.push(k); })));

        // Exercise invalid switchToDirectoryPortal args and poll/focus/followTail setters.
        watcher.switchToDirectoryPortal(-1, "late_create.log");
        watcher.switchToDirectoryPortal(999999, "late_create.log");
        watcher.setPollIntervalMs(1); // clamped to 10 ms
        watcher.setWindowFocused(false);
        watcher.setFollowTail(false);
        watcher.setWindowFocused(true);
        watcher.setFollowTail(true);

        {
            std::ofstream ofs(path);
            ofs << "created\n";
        }
        // Wait until baseline identity catches up to the full 8-byte file (inotify can fire
        // when the empty file is first created, before the 8-byte write flushes).
        const auto waitDeadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
        while (watcher.lastIdentity().size < 8ULL &&
               std::chrono::steady_clock::now() < waitDeadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        QCOMPARE(watcher.lastIdentity().size, 8ULL);
        rec.clear();
        {
            std::ofstream ofs(path, std::ios::app);
            ofs << "more bytes\n";
        }
        QVERIFY(rec.waitFor(WatchEventKind::Appended, 2000));
        QCOMPARE(watcher.lastIdentity().size, 19ULL);

        // Switch to a directory portal for a different file so poll loop hits portal path.
        UniqueFd dirFd(::open(tmp.path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        QVERIFY(dirFd.isValid());
        watcher.switchToDirectoryPortal(dirFd.get(), ""); // ignored
        watcher.switchToDirectoryPortal(dirFd.get(), "late_create.log");
        QCOMPARE(watcher.backendKind(), WatchBackendKind::PortalFstatPoll);
        watcher.setWindowFocused(false);
        watcher.setFollowTail(false);
        watcher.setPollIntervalMs(15);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        watcher.stop();
    }

    // Fallback poll loop with unfocused/non-followTail and live file append/truncate.
    {
        const auto path = tmp.file("fallback_poll.log");
        {
            std::ofstream ofs(path);
            ofs << std::string(128, 'F');
        }
        detail::setForceInotifyFallbackForTesting(true);
        FileWatchService watcher;
        EventRecorder rec;
        QVERIFY(isOk(watcher.start(path.string(), WatchOptions{20, {}},
                                   [&](WatchEventKind k, const FileIdentity&) { rec.push(k); })));
        detail::setForceInotifyFallbackForTesting(false);
        QVERIFY(rec.waitFor(WatchEventKind::WatchFallbackActivated));
        watcher.setPollIntervalMs(20);
        watcher.setWindowFocused(false);
        watcher.setFollowTail(false);
        // Truncate and verify fallback poll loop detects it.
        QCOMPARE(::truncate(path.c_str(), 10), 0);
        QVERIFY(rec.waitFor(WatchEventKind::Truncated, 2000));
        watcher.stop();
    }
}

QTEST_MAIN(TestFileWatchRotation)
#include "tst_file_watch_rotation.moc"
