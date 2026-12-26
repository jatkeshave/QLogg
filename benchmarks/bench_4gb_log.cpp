// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "LogViewportItem.h"

#include "qlogg/core/ChunkCacheCoordinator.h"
#include "qlogg/core/DocumentSnapshot.h"
#include "qlogg/core/ISearchBackend.h"
#include "qlogg/core/LineIndexer.h"
#include "qlogg/core/MatchSet.h"
#include "qlogg/core/PreadByteSource.h"
#include "qlogg/core/SearchCoordinator.h"
#include "qlogg/core/Types.h"

#include <QByteArray>
#include <QColor>
#include <QGuiApplication>
#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSize>
#include <QSizeF>
#include <QString>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
constexpr std::uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kLog4GiBBytes = 4ULL * kGiB;
constexpr std::uint64_t kLog256MiBBytes = 256ULL * kMiB;
constexpr std::uint64_t kMaxSingleTabRssBytes = 350ULL * kMiB;
constexpr double kMaxLine1LatencyMs = 100.0;
constexpr double kMaxSearchLatencyMs = 1000.0;
constexpr double kStayDirectP95Ms = 12.0;
constexpr double kUpgradeP95Ms = 16.6;
constexpr double kUpgradeP99Ms = 22.0;
constexpr std::uint64_t kDefaultSeed = 42ULL;
constexpr int kDefaultRuns = 5;
constexpr int kScrollWarmupFrames = 10;
constexpr int kScrollTimedFrames = 300;
constexpr std::string_view kBenchQueryPattern = "ERROR|FATAL|timeout";

enum class BenchMode : std::uint8_t {
    Default4GiB,
    Baseline4GiB,
    ScrollBench,
    Smoke256MiB,
};

struct RssSample {
    std::uint64_t statmBytes = 0;
    std::uint64_t statusBytes = 0;
    bool statmOk = false;
    bool statusOk = false;

    [[nodiscard]] std::uint64_t effectiveBytes() const noexcept {
        return std::max(statmBytes, statusBytes);
    }
};

struct SingleRunMetrics {
    double line1RasterMs = 0.0;
    double indexMs = 0.0;
    double searchMs = 0.0;
    std::int64_t totalLines = 0;
    std::int64_t matchCount = 0;
    std::uint64_t indexedBytes = 0;
    std::size_t workerCount = 0;
    qlogg::core::SearchEngineKind activeEngine = qlogg::core::SearchEngineKind::Pcre2Jit;
    qlogg::core::FallbackReason fallback = qlogg::core::FallbackReason::None;
    RssSample rss{};
    bool line1ImageValid = false;
};

struct FrameStats {
    double minMs = 0.0;
    double p50Ms = 0.0;
    double p95Ms = 0.0;
    double p99Ms = 0.0;
    double maxMs = 0.0;
};

enum class ScrollGateVerdict : std::uint8_t {
    StayDirect,
    AddScrollBlitCache,
    UpgradeToUpdatePaintNode,
};

[[nodiscard]] double elapsedMs(Clock::time_point start, Clock::time_point end) noexcept {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

[[nodiscard]] double bytesToMiB(std::uint64_t bytes) noexcept {
    return static_cast<double>(bytes) / static_cast<double>(kMiB);
}

[[nodiscard]] const char* engineKindName(qlogg::core::SearchEngineKind kind) noexcept {
    switch (kind) {
    case qlogg::core::SearchEngineKind::VectorscanSimd:
        return "Vectorscan SIMD";
    case qlogg::core::SearchEngineKind::Pcre2Jit:
        return "PCRE2-JIT";
    case qlogg::core::SearchEngineKind::Pcre2Interpreter:
        return "PCRE2-Interp";
    }
    return "Unknown";
}

[[nodiscard]] const char* fallbackReasonName(qlogg::core::FallbackReason reason) noexcept {
    switch (reason) {
    case qlogg::core::FallbackReason::None:
        return "None";
    case qlogg::core::FallbackReason::DisabledByUser:
        return "DisabledByUser";
    case qlogg::core::FallbackReason::UnsupportedVectorscanSyntax:
        return "UnsupportedVectorscanSyntax";
    case qlogg::core::FallbackReason::JitBlockedByPolicy:
        return "JitBlockedByPolicy";
    }
    return "Unknown";
}

[[nodiscard]] const char* verdictText(ScrollGateVerdict verdict) noexcept {
    switch (verdict) {
    case ScrollGateVerdict::StayDirect:
        return "STAY DIRECT (QQuickPaintedItem direct visible-row painting)";
    case ScrollGateVerdict::AddScrollBlitCache:
        return "ADD SCROLL-BLIT CACHE (12.0 ms < p95 <= 16.6 ms)";
    case ScrollGateVerdict::UpgradeToUpdatePaintNode:
        return "UPGRADE TO QQuickItem::updatePaintNode() (p95 > 16.6 ms or p99 > 22.0 ms)";
    }
    return "UNKNOWN";
}

[[nodiscard]] ScrollGateVerdict evaluateScrollGate(const FrameStats& stats) noexcept {
    if (stats.p95Ms > kUpgradeP95Ms || stats.p99Ms > kUpgradeP99Ms) {
        return ScrollGateVerdict::UpgradeToUpdatePaintNode;
    }
    if (stats.p95Ms > kStayDirectP95Ms) {
        return ScrollGateVerdict::AddScrollBlitCache;
    }
    return ScrollGateVerdict::StayDirect;
}

[[nodiscard]] double computePercentile(const std::vector<double>& sorted,
                                       double fraction) noexcept {
    if (sorted.empty()) {
        return 0.0;
    }
    const double clamped = std::clamp(fraction, 0.0, 1.0);
    const double pos = clamped * static_cast<double>(sorted.size() - 1U);
    const auto lo = static_cast<std::size_t>(std::floor(pos));
    const auto hi = static_cast<std::size_t>(std::ceil(pos));
    if (lo == hi) {
        return sorted[lo];
    }
    const double t = pos - static_cast<double>(lo);
    return sorted[lo] + t * (sorted[hi] - sorted[lo]);
}

[[nodiscard]] double computeMedian(std::vector<double> values) noexcept {
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    return computePercentile(values, 0.5);
}

[[nodiscard]] FrameStats summarizeFrameTimes(std::vector<double> samples) noexcept {
    FrameStats out;
    if (samples.empty()) {
        return out;
    }
    std::sort(samples.begin(), samples.end());
    out.minMs = samples.front();
    out.p50Ms = computePercentile(samples, 0.50);
    out.p95Ms = computePercentile(samples, 0.95);
    out.p99Ms = computePercentile(samples, 0.99);
    out.maxMs = samples.back();
    return out;
}

// Reads resident memory from /proc/self/statm (column 2 * page size) and cross-checks
// against /proc/self/status VmRSS.
[[nodiscard]] RssSample readProcessRss() {
    RssSample sample;

    const long rawPageSize = ::sysconf(_SC_PAGESIZE);
    const std::uint64_t pageSize =
        (rawPageSize > 0) ? static_cast<std::uint64_t>(rawPageSize) : 4096ULL;

    {
        std::ifstream statm("/proc/self/statm");
        std::uint64_t sizePages = 0;
        std::uint64_t residentPages = 0;
        if (statm >> sizePages >> residentPages) {
            sample.statmBytes = residentPages * pageSize;
            sample.statmOk = true;
        }
    }

    {
        std::ifstream status("/proc/self/status");
        std::string line;
        while (std::getline(status, line)) {
            if (line.rfind("VmRSS:", 0) == 0) {
                std::istringstream iss(line.substr(6));
                std::uint64_t kib = 0;
                std::string unit;
                if ((iss >> kib >> unit) && (unit == "kB" || unit == "KB")) {
                    sample.statusBytes = kib * 1024ULL;
                    sample.statusOk = true;
                }
                break;
            }
        }
    }

    return sample;
}

void printRssSample(std::string_view label, const RssSample& rss) {
    std::cout << label << ": statm=" << std::fixed << std::setprecision(2)
              << bytesToMiB(rss.statmBytes) << " MiB" << (rss.statmOk ? "" : " (unreadable)")
              << ", status_VmRSS=" << bytesToMiB(rss.statusBytes) << " MiB"
              << (rss.statusOk ? "" : " (unreadable)");
    if (rss.statmOk && rss.statusOk) {
        const std::uint64_t diff = (rss.statmBytes > rss.statusBytes)
                                       ? (rss.statmBytes - rss.statusBytes)
                                       : (rss.statusBytes - rss.statmBytes);
        std::cout << ", delta=" << bytesToMiB(diff) << " MiB";
        if (diff > 16ULL * kMiB) {
            std::cout << " [WARN: cross-check divergence > 16 MiB]";
        }
    }
    std::cout << '\n';
}

// Resolves $XDG_CACHE_HOME/qlogg/bench/, falling back to $HOME/.cache/qlogg/bench/.
// Never uses /tmp (commonly RAM-backed tmpfs on Linux).
[[nodiscard]] std::filesystem::path resolveBenchCacheDir() {
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg != nullptr && xdg[0] != '\0') {
        std::filesystem::path xdgPath(xdg);
        if (xdgPath.is_absolute()) {
            return xdgPath / "qlogg" / "bench";
        }
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        std::filesystem::path homePath(home);
        if (homePath.is_absolute()) {
            return homePath / ".cache" / "qlogg" / "bench";
        }
    }
    return {};
}

// Fast deterministic SplitMix64 PRNG for reproducible synthetic log generation.
class SplitMix64 {
public:
    explicit SplitMix64(std::uint64_t seed) noexcept : state_(seed) {}

    [[nodiscard]] std::uint64_t next() noexcept {
        std::uint64_t z = (state_ += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31U);
    }

private:
    std::uint64_t state_ = 0;
};

[[nodiscard]] bool writeAll(int fd, const char* data, std::size_t size) {
    std::size_t offset = 0;
    while (offset < size) {
        const ssize_t written = ::write(fd, data + offset, size - offset);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        offset += static_cast<std::size_t>(written);
    }
    return true;
}

// Generates a seeded UTF-8 log with ~100 B average line length (>= 64 B floor per line)
// and ~1.5% match density for "ERROR|FATAL|timeout" (within Goal G3's <= 5% envelope).
// Reuses an existing file when its size matches targetBytes exactly.
[[nodiscard]] bool ensureSyntheticLog(const std::filesystem::path& path, std::uint64_t targetBytes,
                                      std::uint64_t seed) {
    std::error_code ec;
    if (std::filesystem::exists(path, ec) && !ec) {
        const std::uint64_t existingSize = std::filesystem::file_size(path, ec);
        if (!ec && existingSize == targetBytes) {
            std::cout << "Reusing existing synthetic log: " << path << " (" << std::fixed
                      << std::setprecision(2) << bytesToMiB(existingSize)
                      << " MiB, generation excluded from timing)\n";
            return true;
        }
    }

    const auto parent = path.parent_path();
    std::filesystem::create_directories(parent, ec);
    if (ec) {
        std::cerr << "Failed to create benchmark cache dir " << parent << ": " << ec.message()
                  << '\n';
        return false;
    }

    const auto tmpPath = std::filesystem::path(path.string() + ".tmp");
    const int fd = ::open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        std::cerr << "Failed to open " << tmpPath << " for writing: " << std::strerror(errno)
                  << '\n';
        return false;
    }

    constexpr std::size_t kWriteBufBytes = 4ULL * kMiB;
    std::string buf;
    buf.reserve(kWriteBufBytes + 512U);

    constexpr std::array<std::string_view, 6> kServices = {
        "auth-gateway", "order-service", "ingest-worker",
        "cache-proxy",  "billing-api",   "metrics-relay",
    };
    constexpr std::array<std::string_view, 8> kNormalMsgs = {
        "request completed normally within budget latency=12ms",
        "heartbeat acknowledged by peer cluster node=worker-03",
        "batch flush committed cleanly records=256 shard=4",
        "connection pool refreshed idle=14 active=6",
        "session token validated issuer=internal-idp",
        "checkpoint sync completed lag_ms=2 replica=west-2",
        "configuration snapshot loaded revision=1842",
        "metrics exported cleanly series=412 bytes=19480",
    };

    SplitMix64 rng(seed);
    std::uint64_t totalWritten = 0;
    std::uint64_t lineIdx = 0;
    std::uint64_t expectedMatches = 0;

    const auto genStart = Clock::now();

    char lineBuf[256];
    while (totalWritten < targetBytes) {
        const std::uint64_t r = rng.next();
        const std::uint64_t bucket = r % 1000ULL;
        const std::string_view svc = kServices[(r >> 10U) % kServices.size()];
        const unsigned int sec = static_cast<unsigned int>(lineIdx % 60ULL);
        const unsigned int min = static_cast<unsigned int>((lineIdx / 60ULL) % 60ULL);
        const unsigned int hour = static_cast<unsigned int>((lineIdx / 3600ULL) % 24ULL);
        const unsigned int ms = static_cast<unsigned int>((r >> 16U) % 1000ULL);
        const unsigned int reqId = static_cast<unsigned int>((r >> 28U) & 0xFFFFFU);

        std::string_view level;
        std::string_view msg;
        if (bucket < 8ULL) {
            level = "ERROR";
            msg = "database query failed code=500 retry=scheduled";
            ++expectedMatches;
        } else if (bucket < 10ULL) {
            level = "FATAL";
            msg = "unrecoverable worker panic initiating graceful drain";
            ++expectedMatches;
        } else if (bucket < 15ULL) {
            level = "WARN ";
            msg = "upstream rpc deadline timeout after 3000ms attempt=2";
            ++expectedMatches;
        } else if (bucket < 135ULL) {
            level = "WARN ";
            msg = "high queue depth observed waiting for slot release";
        } else if (bucket < 400ULL) {
            level = "DEBUG";
            msg = kNormalMsgs[(r >> 20U) % kNormalMsgs.size()];
        } else {
            level = "INFO ";
            msg = kNormalMsgs[(r >> 24U) % kNormalMsgs.size()];
        }

        const int len = std::snprintf(lineBuf, sizeof(lineBuf),
                                      "2026-12-20T%02u:%02u:%02u.%03uZ %.*s [%.*s] req=%05x %.*s\n",
                                      hour, min, sec, ms, static_cast<int>(level.size()),
                                      level.data(), static_cast<int>(svc.size()), svc.data(), reqId,
                                      static_cast<int>(msg.size()), msg.data());

        if (len <= 0 || static_cast<std::size_t>(len) >= sizeof(lineBuf)) {
            ::close(fd);
            std::filesystem::remove(tmpPath, ec);
            std::cerr << "Formatting error while generating synthetic log line\n";
            return false;
        }

        const auto lineLen = static_cast<std::uint64_t>(len);
        const std::uint64_t remaining = targetBytes - totalWritten;
        if (remaining < lineLen) {
            // Pad final line cleanly so exact file size matches targetBytes with trailing LF.
            if (remaining >= 1ULL) {
                if (remaining > 1ULL) {
                    buf.append(static_cast<std::size_t>(remaining - 1ULL), '.');
                }
                buf.push_back('\n');
                totalWritten += remaining;
            }
        } else {
            buf.append(lineBuf, static_cast<std::size_t>(lineLen));
            totalWritten += lineLen;
        }
        ++lineIdx;

        if (buf.size() >= kWriteBufBytes || totalWritten >= targetBytes) {
            if (!writeAll(fd, buf.data(), buf.size())) {
                const int savedErr = errno;
                ::close(fd);
                std::filesystem::remove(tmpPath, ec);
                std::cerr << "Failed writing synthetic log to " << tmpPath << ": "
                          << std::strerror(savedErr) << '\n';
                return false;
            }
            buf.clear();
        }
    }

    if (::close(fd) != 0) {
        std::filesystem::remove(tmpPath, ec);
        std::cerr << "Failed closing " << tmpPath << ": " << std::strerror(errno) << '\n';
        return false;
    }

    std::filesystem::rename(tmpPath, path, ec);
    if (ec) {
        std::filesystem::remove(tmpPath, ec);
        std::cerr << "Failed renaming " << tmpPath << " to " << path << ": " << ec.message()
                  << '\n';
        return false;
    }

    const double genMs = elapsedMs(genStart, Clock::now());
    const double avgLineBytes =
        (lineIdx > 0) ? static_cast<double>(totalWritten) / static_cast<double>(lineIdx) : 0.0;
    const double densityPct =
        (lineIdx > 0)
            ? (100.0 * static_cast<double>(expectedMatches) / static_cast<double>(lineIdx))
            : 0.0;

    std::cout << "Generated synthetic log: " << path << " (" << std::fixed << std::setprecision(2)
              << bytesToMiB(totalWritten) << " MiB, " << lineIdx << " lines, avg=" << avgLineBytes
              << " B/line, match_density=" << densityPct << "%, gen_time=" << genMs
              << " ms [excluded from timing])\n";
    return true;
}

void configureViewportAppearance(qlogg::app::LogViewportItem& viewport, int logicalW, int logicalH,
                                 double dpr) {
    viewport.setShowGutter(true);
    viewport.setWrapLines(false);
    viewport.setFilteredMode(false);
    viewport.setMonoFontSizePx(13);
    viewport.setSize(QSizeF(static_cast<double>(logicalW), static_cast<double>(logicalH)));
    viewport.setTransformOrigin(QQuickItem::TopLeft);
    viewport.setScale(dpr);
}

[[nodiscard]] bool runSingleBenchmarkPass(const std::filesystem::path& logPath,
                                          bool preferVectorscan, QQuickWindow& window,
                                          qlogg::app::LogViewportItem& viewport,
                                          SingleRunMetrics& out) {
    out = SingleRunMetrics{};

    qlogg::core::ChunkCacheCoordinator cache;
    cache.setActiveTab(1);
    cache.setPerTabQuotaBytes(1, qlogg::core::kDefaultPerTabCacheBytes);
    cache.setGlobalCeilingBytes(qlogg::core::kDefaultGlobalCacheCeilingBytes);

    const auto openStart = Clock::now();

    auto openRes = qlogg::core::PreadByteSource::open(logPath.string(), 1, cache);
    if (!qlogg::core::isOk(openRes)) {
        std::cerr << "PreadByteSource::open failed: " << qlogg::core::getError(openRes).message
                  << '\n';
        return false;
    }
    std::shared_ptr<qlogg::core::PreadByteSource> source =
        std::move(std::get<std::unique_ptr<qlogg::core::PreadByteSource>>(openRes));

    auto indexer = std::make_shared<qlogg::core::LineIndexer>();
    std::stop_source stopSource;

    bool line1Captured = false;
    const auto indexStart = Clock::now();
    auto indexRes = indexer->start(
        *source, qlogg::core::EncodingId::Utf8, qlogg::core::FramingClass::AsciiSuperset, 1,
        [&](const std::shared_ptr<const qlogg::core::DocumentSnapshot>& snap) {
            if (!line1Captured && snap && snap->totalLines > 0) {
                viewport.setDirectSource(source, indexer, snap, nullptr, nullptr);
                viewport.setTopLine(0);
                viewport.update();
                const QImage frame = window.grabWindow();
                const auto line1Done = Clock::now();
                out.line1RasterMs = elapsedMs(openStart, line1Done);
                out.line1ImageValid = !frame.isNull() && frame.width() > 0 && frame.height() > 0;
                line1Captured = true;
            }
        },
        stopSource.get_token());
    if (!qlogg::core::isOk(indexRes)) {
        std::cerr << "LineIndexer::start failed: " << qlogg::core::getError(indexRes).message
                  << '\n';
        return false;
    }
    indexer->markSourceComplete();
    out.indexMs = elapsedMs(indexStart, Clock::now());

    const auto snapshot = indexer->snapshot();
    if (!snapshot || snapshot->totalLines <= 0) {
        std::cerr << "Indexer produced empty snapshot\n";
        return false;
    }
    out.totalLines = snapshot->totalLines;
    out.indexedBytes = snapshot->indexedBytes;

    // Fallback in case the file was smaller than 16 MiB and triggered no intermediate callback.
    if (!line1Captured) {
        viewport.setDirectSource(source, indexer, snapshot, nullptr, nullptr);
        viewport.setTopLine(0);
        viewport.update();
        const QImage frame = window.grabWindow();
        out.line1RasterMs = elapsedMs(openStart, Clock::now());
        out.line1ImageValid = !frame.isNull() && frame.width() > 0 && frame.height() > 0;
    }

    qlogg::core::SearchCoordinatorOptions opts;
    opts.workerThreads = 0; // auto clamp(hw > 2 ? hw - 2 : 1, 1, 12)
    qlogg::core::SearchCoordinator search(*source, *indexer, opts);
    out.workerCount = search.workerThreadCount();

    qlogg::core::SearchQuery query;
    query.pattern = std::string(kBenchQueryPattern);
    query.isRegex = true;
    query.caseSensitive = true;
    query.invertMatch = false;
    query.preferVectorscan = preferVectorscan;

    const auto searchStart = Clock::now();
    auto searchRes = search.startSearch(*snapshot, query, qlogg::core::LineEndingMode::Lf, nullptr,
                                        stopSource.get_token());
    out.searchMs = elapsedMs(searchStart, Clock::now());

    if (!qlogg::core::isOk(searchRes)) {
        std::cerr << "SearchCoordinator::startSearch failed: "
                  << qlogg::core::getError(searchRes).message << '\n';
        return false;
    }

    const auto plan = std::get<qlogg::core::CompiledSearchPlan>(searchRes);
    out.activeEngine = plan.activeEngine;
    out.fallback = plan.fallback;

    const auto matchSet = search.latestMatchSet();
    if (!matchSet) {
        std::cerr << "SearchCoordinator produced null MatchSet\n";
        return false;
    }
    out.matchCount = matchSet->totalMatches(false);

    // Attach final snapshot + match set to viewport and measure steady-state single-tab RSS.
    viewport.setDirectSource(source, indexer, snapshot, matchSet, search.activeBackend());
    out.rss = readProcessRss();

    // Detach before local objects leave scope so viewport holds no dangling references.
    viewport.setDirectSource(nullptr, nullptr, nullptr, nullptr, nullptr);
    viewport.clearRowCache();
    return true;
}

[[nodiscard]] bool runScrollResolutionPass(const char* label, int logicalW, int logicalH,
                                           double dpr, QQuickWindow& window,
                                           qlogg::app::LogViewportItem& viewport,
                                           qlogg::core::LineNumber totalLines, FrameStats& outStats,
                                           ScrollGateVerdict& outVerdict) {
    const int physW = static_cast<int>(std::llround(static_cast<double>(logicalW) * dpr));
    const int physH = static_cast<int>(std::llround(static_cast<double>(logicalH) * dpr));

    window.setGeometry(0, 0, physW, physH);
    configureViewportAppearance(viewport, logicalW, logicalH, dpr);
    viewport.clearRowCache();

    const qlogg::core::LineNumber maxTopLine =
        std::max<qlogg::core::LineNumber>(0, totalLines - 80);
    const qlogg::core::LineNumber step = 17;

    // Warmup frames (excluded from percentile stats).
    for (int i = 0; i < kScrollWarmupFrames; ++i) {
        const qlogg::core::LineNumber nextLine =
            (maxTopLine > 0) ? ((static_cast<qlogg::core::LineNumber>(i) * step) % maxTopLine) : 0;
        viewport.setTopLine(nextLine);
        viewport.update();
        const QImage img = window.grabWindow();
        if (img.isNull() || img.width() <= 0 || img.height() <= 0) {
            std::cerr << "Scroll warmup failed for " << label << ": got null/empty image\n";
            return false;
        }
        if (i == 0 && (img.width() != physW || img.height() != physH)) {
            std::cout << "  note: grabbed framebuffer size is " << img.width() << 'x'
                      << img.height() << " (requested " << physW << 'x' << physH << ")\n";
        }
    }

    std::vector<double> frameMs;
    frameMs.reserve(kScrollTimedFrames);

    for (int i = 0; i < kScrollTimedFrames; ++i) {
        const qlogg::core::LineNumber nextLine =
            (maxTopLine > 0)
                ? ((static_cast<qlogg::core::LineNumber>(kScrollWarmupFrames + i) * step) %
                   maxTopLine)
                : 0;
        const auto start = Clock::now();
        viewport.setTopLine(nextLine);
        viewport.update();
        const QImage img = window.grabWindow();
        const auto end = Clock::now();
        if (img.isNull()) {
            std::cerr << "Scroll frame " << i << " returned null image for " << label << '\n';
            return false;
        }
        frameMs.push_back(elapsedMs(start, end));
    }

    outStats = summarizeFrameTimes(std::move(frameMs));
    outVerdict = evaluateScrollGate(outStats);

    std::cout << "[scroll-bench] " << label << " (" << physW << 'x' << physH << ", " << dpr
              << "x DPR, " << kScrollTimedFrames << " frames): " << std::fixed
              << std::setprecision(2) << "min=" << outStats.minMs << " ms, p50=" << outStats.p50Ms
              << " ms, p95=" << outStats.p95Ms << " ms, p99=" << outStats.p99Ms
              << " ms, max=" << outStats.maxMs << " ms\n"
              << "  verdict: " << verdictText(outVerdict) << '\n';
    return true;
}

[[nodiscard]] int runScrollBench(const std::filesystem::path& cacheDir) {
    // Prefer an already-present 4 GiB log on disk; otherwise generate 256 MiB (~2.68M lines).
    const auto path4GiB = cacheDir / "bench_4gib_seed42.log";
    const auto path256MiB = cacheDir / "bench_256mib_seed42.log";
    std::error_code ec;
    std::filesystem::path targetPath = path256MiB;
    if (std::filesystem::exists(path4GiB, ec) && !ec &&
        std::filesystem::file_size(path4GiB, ec) == kLog4GiBBytes && !ec) {
        targetPath = path4GiB;
        std::cout << "Reusing existing 4 GiB log for --scroll-bench: " << targetPath << '\n';
    } else if (!ensureSyntheticLog(path256MiB, kLog256MiBBytes, kDefaultSeed)) {
        return 1;
    }

    qlogg::core::ChunkCacheCoordinator cache;
    cache.setActiveTab(1);
    cache.setPerTabQuotaBytes(1, qlogg::core::kDefaultPerTabCacheBytes);
    cache.setGlobalCeilingBytes(qlogg::core::kDefaultGlobalCacheCeilingBytes);

    auto openRes = qlogg::core::PreadByteSource::open(targetPath.string(), 1, cache);
    if (!qlogg::core::isOk(openRes)) {
        std::cerr << "PreadByteSource::open failed: " << qlogg::core::getError(openRes).message
                  << '\n';
        return 1;
    }
    std::shared_ptr<qlogg::core::PreadByteSource> source =
        std::move(std::get<std::unique_ptr<qlogg::core::PreadByteSource>>(openRes));

    auto indexer = std::make_shared<qlogg::core::LineIndexer>();
    std::stop_source stopSource;
    auto indexRes = indexer->start(*source, qlogg::core::EncodingId::Utf8,
                                   qlogg::core::FramingClass::AsciiSuperset, 1, nullptr,
                                   stopSource.get_token());
    if (!qlogg::core::isOk(indexRes)) {
        std::cerr << "LineIndexer::start failed: " << qlogg::core::getError(indexRes).message
                  << '\n';
        return 1;
    }
    indexer->markSourceComplete();
    const auto snapshot = indexer->snapshot();
    if (!snapshot || snapshot->totalLines <= 0) {
        std::cerr << "Indexer produced empty snapshot\n";
        return 1;
    }

    QQuickWindow window;
    window.setColor(QColor(QStringLiteral("#031427")));
    window.setGeometry(0, 0, 1920, 1080);
    window.show();

    qlogg::app::LogViewportItem viewport(window.contentItem());
    viewport.setDirectSource(source, indexer, snapshot, nullptr, nullptr);

    FrameStats stats1080{};
    ScrollGateVerdict verdict1080 = ScrollGateVerdict::StayDirect;
    if (!runScrollResolutionPass("1920x1080", 1920, 1080, 1.0, window, viewport,
                                 snapshot->totalLines, stats1080, verdict1080)) {
        return 1;
    }

    FrameStats stats125{};
    ScrollGateVerdict verdict125 = ScrollGateVerdict::StayDirect;
    if (!runScrollResolutionPass("2400x1350", 1920, 1080, 1.25, window, viewport,
                                 snapshot->totalLines, stats125, verdict125)) {
        return 1;
    }

    FrameStats stats150{};
    ScrollGateVerdict verdict150 = ScrollGateVerdict::StayDirect;
    if (!runScrollResolutionPass("2880x1620", 1920, 1080, 1.5, window, viewport,
                                 snapshot->totalLines, stats150, verdict150)) {
        return 1;
    }

    FrameStats stats4k{};
    ScrollGateVerdict verdict4k = ScrollGateVerdict::StayDirect;
    if (!runScrollResolutionPass("3840x2160", 1920, 1080, 2.0, window, viewport,
                                 snapshot->totalLines, stats4k, verdict4k)) {
        return 1;
    }

    const auto overall = static_cast<ScrollGateVerdict>(
        std::max({static_cast<std::uint8_t>(verdict1080), static_cast<std::uint8_t>(verdict125),
                  static_cast<std::uint8_t>(verdict150), static_cast<std::uint8_t>(verdict4k)}));
    std::cout << "[scroll-bench] OVERALL GATE VERDICT: " << verdictText(overall) << '\n';

    viewport.setDirectSource(nullptr, nullptr, nullptr, nullptr, nullptr);
    return 0;
}

[[nodiscard]] int runSmoke256MiB(const std::filesystem::path& cacheDir) {
    const auto path = cacheDir / "bench_256mib_seed42.log";
    if (!ensureSyntheticLog(path, kLog256MiBBytes, kDefaultSeed)) {
        return 1;
    }

    QQuickWindow window;
    window.setColor(QColor(QStringLiteral("#031427")));
    window.setGeometry(0, 0, 1920, 1080);
    window.show();

    qlogg::app::LogViewportItem viewport(window.contentItem());
    configureViewportAppearance(viewport, 1920, 1080, 1.0);

    SingleRunMetrics metrics{};
    if (!runSingleBenchmarkPass(path, true, window, viewport, metrics)) {
        return 1;
    }

    std::cout << "[smoke-256mib] engine=" << engineKindName(metrics.activeEngine)
              << " fallback=" << fallbackReasonName(metrics.fallback)
              << " workers=" << metrics.workerCount << '\n'
              << "[smoke-256mib] lines=" << metrics.totalLines << " bytes=" << metrics.indexedBytes
              << " matches=" << metrics.matchCount << std::fixed << std::setprecision(2)
              << " line1_ms=" << metrics.line1RasterMs << " index_ms=" << metrics.indexMs
              << " search_ms=" << metrics.searchMs << '\n';
    printRssSample("[smoke-256mib] VmRSS", metrics.rss);

    bool ok = true;
    if (!metrics.line1ImageValid) {
        std::cerr << "FAIL [smoke-256mib]: line-1 offscreen render produced invalid image\n";
        ok = false;
    }
    if (metrics.totalLines <= 0) {
        std::cerr << "FAIL [smoke-256mib]: totalLines <= 0\n";
        ok = false;
    }
    if (metrics.matchCount <= 0) {
        std::cerr << "FAIL [smoke-256mib]: expected > 0 matches for '" << kBenchQueryPattern
                  << "'\n";
        ok = false;
    }
    if (!metrics.rss.statmOk && !metrics.rss.statusOk) {
        std::cerr << "FAIL [smoke-256mib]: could not read process VmRSS from /proc/self\n";
        ok = false;
    }
    if (metrics.rss.effectiveBytes() > kMaxSingleTabRssBytes) {
        std::cerr << "FAIL [smoke-256mib]: VmRSS " << std::fixed << std::setprecision(2)
                  << bytesToMiB(metrics.rss.effectiveBytes()) << " MiB > 350.00 MiB\n";
        ok = false;
    }

    if (ok) {
        std::cout << "PASS [smoke-256mib] (no timing gates enforced)\n";
        return 0;
    }
    return 1;
}

[[nodiscard]] int run4GiB(const std::filesystem::path& cacheDir, bool baselineOnly) {
    const auto path = cacheDir / "bench_4gib_seed42.log";
    if (!ensureSyntheticLog(path, kLog4GiBBytes, kDefaultSeed)) {
        return 1;
    }

    const int runs = baselineOnly ? 1 : kDefaultRuns;
    const bool preferVectorscan = !baselineOnly;
    const char* modeTag = baselineOnly ? "baseline" : "4gib";

    QQuickWindow window;
    window.setColor(QColor(QStringLiteral("#031427")));
    window.setGeometry(0, 0, 1920, 1080);
    window.show();

    qlogg::app::LogViewportItem viewport(window.contentItem());
    configureViewportAppearance(viewport, 1920, 1080, 1.0);

    std::vector<double> line1Samples;
    std::vector<double> indexSamples;
    std::vector<double> searchSamples;
    std::vector<double> rssMiBSamples;
    line1Samples.reserve(static_cast<std::size_t>(runs));
    indexSamples.reserve(static_cast<std::size_t>(runs));
    searchSamples.reserve(static_cast<std::size_t>(runs));
    rssMiBSamples.reserve(static_cast<std::size_t>(runs));

    SingleRunMetrics last{};
    for (int i = 0; i < runs; ++i) {
        SingleRunMetrics run{};
        if (!runSingleBenchmarkPass(path, preferVectorscan, window, viewport, run)) {
            return 1;
        }
        line1Samples.push_back(run.line1RasterMs);
        indexSamples.push_back(run.indexMs);
        searchSamples.push_back(run.searchMs);
        rssMiBSamples.push_back(bytesToMiB(run.rss.effectiveBytes()));

        std::cout << '[' << modeTag << "] run " << (i + 1) << '/' << runs
                  << " engine=" << engineKindName(run.activeEngine)
                  << " fallback=" << fallbackReasonName(run.fallback)
                  << " workers=" << run.workerCount << " lines=" << run.totalLines
                  << " matches=" << run.matchCount << std::fixed << std::setprecision(2)
                  << " line1_ms=" << run.line1RasterMs << " index_ms=" << run.indexMs
                  << " search_ms=" << run.searchMs << '\n';
        printRssSample(baselineOnly ? "[baseline] VmRSS" : "[4gib] VmRSS", run.rss);
        last = run;
    }

    const double medLine1Ms = computeMedian(line1Samples);
    const double medIndexMs = computeMedian(indexSamples);
    const double medSearchMs = computeMedian(searchSamples);
    const double medRssMiB = computeMedian(rssMiBSamples);
    const auto medRssBytes =
        static_cast<std::uint64_t>(std::llround(medRssMiB * static_cast<double>(kMiB)));

    std::cout << '[' << modeTag << "] SUMMARY (median of " << runs << " run"
              << (runs == 1 ? "" : "s") << "): engine=" << engineKindName(last.activeEngine)
              << " fallback=" << fallbackReasonName(last.fallback)
              << " workers=" << last.workerCount << " query=\"" << kBenchQueryPattern << "\""
              << std::fixed << std::setprecision(2) << " line1_ms=" << medLine1Ms
              << " index_ms=" << medIndexMs << " search_ms=" << medSearchMs
              << " VmRSS=" << medRssMiB << " MiB\n";

    if (baselineOnly) {
        std::cout << "PASS [baseline] (non-asserting Phase 1 PCRE2-JIT baseline recorded)\n";
        return 0;
    }

    bool ok = true;
    if (!last.line1ImageValid) {
        std::cerr << "FAIL [4gib]: line-1 offscreen render produced invalid image\n";
        ok = false;
    }
    if (last.matchCount <= 0) {
        std::cerr << "FAIL [4gib]: expected > 0 matches for '" << kBenchQueryPattern << "'\n";
        ok = false;
    }
    if (!last.rss.statmOk && !last.rss.statusOk) {
        std::cerr << "FAIL [4gib]: could not read process VmRSS from /proc/self\n";
        ok = false;
    }
    if (medLine1Ms >= kMaxLine1LatencyMs) {
        std::cerr << "FAIL [4gib]: median line-1 rasterization " << std::fixed
                  << std::setprecision(2) << medLine1Ms << " ms >= " << kMaxLine1LatencyMs
                  << " ms\n";
        ok = false;
    }
    if (medSearchMs >= kMaxSearchLatencyMs) {
        std::cerr << "FAIL [4gib]: median warm-cache search " << std::fixed << std::setprecision(2)
                  << medSearchMs << " ms >= " << kMaxSearchLatencyMs << " ms\n";
        ok = false;
    }
    if (medRssBytes > kMaxSingleTabRssBytes) {
        std::cerr << "FAIL [4gib]: median single-tab VmRSS " << std::fixed << std::setprecision(2)
                  << medRssMiB << " MiB > 350.00 MiB\n";
        ok = false;
    }

    if (ok) {
        std::cout << "PASS [4gib]\n";
        return 0;
    }
    return 1;
}

void printUsage(const char* argv0) {
    std::cout << "Usage: " << argv0 << " [--baseline | --scroll-bench | --smoke-256mib | --help]\n"
              << "  (default)        4 GiB 5-run median with G1/G2/G3 assertions\n"
              << "  --baseline       Phase 1 non-asserting 4 GiB PCRE2-JIT baseline recording\n"
              << "  --scroll-bench   300-frame scroll gate at 1920x1080 (1x) and 3840x2160 (2x)\n"
              << "  --smoke-256mib   Shared PR CI 256 MiB VmRSS and functional smoke check\n";
}

} // namespace

int main(int argc, char* argv[]) {
    BenchMode mode = BenchMode::Default4GiB;
    bool modeSelected = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        }
        if (modeSelected) {
            std::cerr << "Only one benchmark mode flag may be specified.\n";
            printUsage(argv[0]);
            return 2;
        }
        if (arg == "--baseline") {
            mode = BenchMode::Baseline4GiB;
            modeSelected = true;
        } else if (arg == "--scroll-bench") {
            mode = BenchMode::ScrollBench;
            modeSelected = true;
        } else if (arg == "--smoke-256mib") {
            mode = BenchMode::Smoke256MiB;
            modeSelected = true;
        } else {
            std::cerr << "Unknown argument: " << arg << '\n';
            printUsage(argv[0]);
            return 2;
        }
    }

    // Default to offscreen QPA when unset so CI and headless environments work without a display.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    }
    if (qgetenv("QT_QPA_PLATFORM") == QByteArrayLiteral("offscreen")) {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    }

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("bench_4gb_log"));

    const auto cacheDir = resolveBenchCacheDir();
    if (cacheDir.empty()) {
        std::cerr << "Neither XDG_CACHE_HOME nor HOME is set to an absolute path; refusing to "
                     "fall back to /tmp.\n";
        return 1;
    }

    std::cout << "QLogg bench_4gb_log cache_dir=" << cacheDir
              << " qpa=" << qgetenv("QT_QPA_PLATFORM").constData() << '\n';

    switch (mode) {
    case BenchMode::Default4GiB:
        return run4GiB(cacheDir, false);
    case BenchMode::Baseline4GiB:
        return run4GiB(cacheDir, true);
    case BenchMode::ScrollBench:
        return runScrollBench(cacheDir);
    case BenchMode::Smoke256MiB:
        return runSmoke256MiB(cacheDir);
    }
    return 1;
}
