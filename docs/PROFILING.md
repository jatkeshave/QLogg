<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Profiling Guide

This guide describes how to measure CPU, memory, disk I/O, QML, and Scene Graph
performance across QLogg (`qlogg_core`, `qlogg_app`, and `qlogg_ui`) on Linux
`x86_64` and `aarch64`. It pairs QLogg's built-in benchmarks and diagnostics
with Linux native profilers, `qmlprofiler`, and Qt RHI timing flags.

## Quickstart

Configure a sanitizer-free profiling build with frame pointers, build `qlogg`
and `bench_4gb_log`, and run the 256 MiB smoke benchmark:

```sh
cmake --preset profile-relwithdebinfo
cmake --build --preset profile-relwithdebinfo --target qlogg bench_4gb_log
./build/profile-relwithdebinfo/benchmarks/bench_4gb_log --smoke-256mib
```

If Qt 6 is installed outside system paths (for example
`/opt/Qt/6.8.3/gcc_64`), pass `-DCMAKE_PREFIX_PATH=/opt/Qt/6.8.3/gcc_64` or
inherit `profile-relwithdebinfo` in `CMakeUserPresets.json`.

### Thread and profiler map

```mermaid
flowchart TD
    subgraph GUI["Main / GUI Thread (qlogg_app + qlogg_ui)"]
        QML["QML Engine & Bindings (Screen Loader, DesignTokens, MultiEffect)"]
        Paint["LogViewportItem::paint() & MatchOverviewBarItem::paint()"]
        Fetch["fetchRow(): readSpan, decode, HighlighterEngine, extractVisibleSpans"]
        Paint --> Fetch
    end

    subgraph RHI["QSGRenderThread"]
        Upload["Texture Upload (m_scrollBlitCache QImage)"]
        Compose["Scene Graph Batching, MultiEffect, Swap"]
        Upload --> Compose
    end

    subgraph Core["Background Worker Threads (qlogg_core + Scratchpad)"]
        Idx["LineIndexer (4 MiB sequential scan)"]
        Srch["SearchCoordinator (Vectorscan / PCRE2, 4 MiB slices)"]
        Aux["FileWatchService, ArchiveExtractor, StdinSpooler, Scratchpad jthread"]
    end

    QML -->|"qmlprofiler / QSG_RENDER_TIMING"| RHI
    Paint -->|"perf / nsys (CPU samples)"| Upload
    Core -->|"Qt::QueuedConnection (25 Hz MatchSet)"| GUI
    Core -->|"perf / heaptrack / strace"| Disk["pread64 / Page Cache / NVMe"]
```

### Layer-to-tool selection

| Layer | What it runs | Primary tools |
| --- | --- | --- |
| `qlogg_core` | `pread()` I/O, chunk cache, indexing, Vectorscan/PCRE2 search, `CRoaring`, highlighting | `bench_4gb_log`, `perf`, `hotspot`, FlameGraph, `nsys`, `strace`, `pidstat` |
| Memory & caches | 256 KiB chunks, `CRoaring` buckets, `ViewportRowCache`, `QImage` blit buffer, heap churn | `/usr/bin/time -v`, `/proc/<pid>/status`, `smaps_rollup`, `heaptrack`, Valgrind `massif`/`dhat` |
| `qlogg_app` C++ paint | `LogViewportItem::paint()`, `fetchRow()`, `paintRowText()`, `QPainter`, `QFontMetricsF` | `bench_4gb_log --scroll-bench`, `perf`, `hotspot`, `nsys` |
| `qlogg_ui` QML | Bindings, `screenLoader`, JS previews, signal storms, QV4 allocations, pixmap cache | `qmlprofiler` (`-DQT_QML_DEBUG` build), Qt Creator (or `parse-qmlprofiler-trace.py`) |
| Scene Graph & GPU | Texture uploads, `MultiEffect` batching, RHI backend, Wayland/EGL swap | `QSG_RENDER_TIMING=1`, `QSG_VISUALIZE`, `QSG_INFO=1`, `nsys`, `intel_gpu_top`, `nvidia-smi` |

## Performance budgets and ADR gates

These targets come from `docs/adr/0002`, `docs/adr/0003`, and assertions
in `benchmarks/bench_4gb_log.cpp`:

| Metric | Budget / Gate | Source |
| --- | --- | --- |
| Time to first line rendered (4 GiB) | `< 100 ms` | `bench_4gb_log` (`kMaxLine1LatencyMs`) |
| 4 GiB Vectorscan search (`ERROR\|FATAL\|timeout`) | `< 1000 ms` | `bench_4gb_log` (ADR 0003) |
| Single-tab `VmRSS` (4 GiB open + search) | `<= 350 MiB` | `bench_4gb_log` (ADR 0002) |
| Scroll frame time, direct paint | `p95 <= 12.0 ms` | `bench_4gb_log --scroll-bench` (ADR 0002) |
| Scroll frame time, blit-cache zone | `12.0 ms < p95 <= 16.6 ms` | `bench_4gb_log --scroll-bench` (ADR 0002) |
| Scroll frame time, `updatePaintNode()` upgrade trigger | `p95 > 16.6 ms` or `p99 > 22.0 ms` | `bench_4gb_log --scroll-bench` (ADR 0002) |
| 60 Hz display vsync budget | `16.67 ms` | Qt Quick frame cadence |
| Stutter / stall thresholds | `> 33 ms` stutter, `> 50 ms` stall | 60 Hz frame pacing |

`LogViewportItem` already ships a `QImage m_scrollBlitCache` with
`std::memmove` row shifting. It remains a `QQuickPaintedItem` (`RenderTarget::Image`)
rather than a custom `QSGNode`, and selection, cursor, gutter, bookmarks,
highlighter spans, and search matches all paint inline inside `paintRowText()`.

## Setup and profiling builds

### Install profiling tools

Fedora:

```sh
sudo dnf install -y \
    perf hotspot heaptrack valgrind strace sysstat iotop \
    renderdoc apitrace
git clone https://github.com/brendangregg/FlameGraph.git ~/src/FlameGraph
```

Ubuntu / Debian:

```sh
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
    linux-tools-common linux-tools-generic hotspot heaptrack valgrind \
    strace sysstat iotop renderdoc apitrace
git clone https://github.com/brendangregg/FlameGraph.git ~/src/FlameGraph
```

Tool paths outside standard `PATH`:

- `qmlprofiler`: use the binary shipped with the Qt SDK you build against,
  such as `/opt/Qt/6.8.3/gcc_64/bin/qmlprofiler`. Distribution packages often
  omit `qmlprofiler` or ship a mismatched Qt minor version.
- `nsys` (NVIDIA Nsight Systems): typically located under
  `/opt/nvidia/nsight-systems/<version>/target-linux-x64/nsys` when installed
  from NVIDIA's package repository.

### Kernel permissions and debug symbols

Check kernel settings before running `perf`:

```sh
cat /proc/sys/kernel/perf_event_paranoid
cat /proc/sys/kernel/kptr_restrict
echo "$DEBUGINFOD_URLS"
```

Non-root `perf` sampling requires `perf_event_paranoid <= 1` (or `-1` for full
kernel and call-graph capture):

```sh
sudo sysctl -w kernel.perf_event_paranoid=1
```

On Fedora, `DEBUGINFOD_URLS` defaults to `https://debuginfod.fedoraproject.org/`
so `perf` and `hotspot` resolve libc, ICU, PCRE2, and libstdc++ frames on demand.
Keep `kptr_restrict=0` if you inspect kernel page-cache and VFS frames; restore
tighter sysctls on shared machines when finished.

### CMake build presets compared

| Preset | Build type | Flags / defines | Benchmarks | Intended use |
| --- | --- | --- | --- | --- |
| `profile-relwithdebinfo` | `RelWithDebInfo` | `-O2 -g -fno-omit-frame-pointer` | `ON` | Native CPU, memory, I/O, and Scene Graph profiling |
| `profile-qml` | `RelWithDebInfo` | Inherits `profile-relwithdebinfo` + `-DQT_QML_DEBUG` | `ON` | `qmlprofiler` traces only |
| `dev-debug` | `Debug` | `-O0 -g`, no frame-pointer override | `ON` | Stepping in `gdb`; too slow for timings |
| `ci-release` | `Release` | `-O3`, no debug symbols | `ON` | Final timing confirmation against CI |
| `bench-release` | `Release` | `-O3`, no debug symbols | `ON` | Release-mode benchmark gate runs |
| `ci-asan-ubsan` | `RelWithDebInfo` | ASan + UBSan instrumentation | `OFF` | Memory/UB errors; invalid for perf numbers |
| `ci-tsan` | `RelWithDebInfo` | TSan instrumentation | `OFF` | Data races; invalid for perf numbers |

Configure and build with a preset:

```sh
cmake --preset profile-relwithdebinfo
cmake --build --preset profile-relwithdebinfo

# Separate build strictly for qmlprofiler
cmake --preset profile-qml
cmake --build --preset profile-qml --target qlogg
```

Standalone configure command (for example when pinning a custom Qt SDK):

```sh
cmake -B build/profile-relwithdebinfo -G Ninja \
    -DCMAKE_PREFIX_PATH=/opt/Qt/6.8.3/gcc_64 \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_CXX_FLAGS_RELWITHDEBINFO="-O2 -g -fno-omit-frame-pointer" \
    -DQLOGG_BUILD_BENCHMARKS=ON \
    -DQLOGG_WARNINGS_AS_ERRORS=OFF
cmake --build build/profile-relwithdebinfo --target qlogg bench_4gb_log
```

CMake embeds absolute `DT_RUNPATH` entries into build-tree binaries (starting
with `Qt6::Core`'s library directory), so `./build/profile-relwithdebinfo/qlogg`
runs directly without `LD_LIBRARY_PATH`.

> [!WARNING]
> Never enable `-DQT_QML_DEBUG` in `ci-release`, AppImage, or Flatpak builds.
> It opens the QML debug server socket when requested on the command line and
> adds runtime instrumentation overhead. Keep it strictly inside `profile-qml`.

## Reproducible workloads and fixtures

### CLI launch flags for clean runs

Always inspect the active build configuration first:

```sh
./build/profile-relwithdebinfo/qlogg --diagnostics
```

For interactive or scripted runs, pass `--new-window` to bypass
`SingleInstanceService` IPC forwarding and skip `restoreSession()` /
`saveSession()`:

```sh
./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
```

Pass `-` to profile `stdin` spooling through `StdinSpooler` into
`$XDG_CACHE_HOME/qlogg/extracted/`:

```sh
cat /path/to/large.log | ./build/profile-relwithdebinfo/qlogg --new-window -
```

Some desktop environments export `QT_LOGGING_RULES=*.debug=false` globally.
Override it explicitly per command when enabling QLogg or Qt scene graph logs:

```sh
QT_LOGGING_RULES="qlogg.*.debug=true;qt.scenegraph.time.*=true" \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
```

### Synthetic vs real-world fixtures

- Synthetic fixture (`bench_4gb_log`): writes seeded UTF-8 logs
  (`bench_4gib_seed42.log` or `bench_256mib_seed42.log`, ~100 B/line, ~1.5%
  match density for `ERROR|FATAL|timeout`) under `$XDG_CACHE_HOME/qlogg/bench/`.
  The generator refuses `/tmp`.
- Real-world fixture (`journalctl -o export`): export system journal entries to
  disk to stress length-prefixed binary `MESSAGE` payloads, NUL bytes, invalid
  UTF-8 sequences, short metadata lines, and multi-kilobyte lines:

```sh
mkdir -p "${XDG_CACHE_HOME:-$HOME/.cache}/qlogg/bench"
journalctl -o export > "${XDG_CACHE_HOME:-$HOME/.cache}/qlogg/bench/journal-export.log"
```

### tmpfs vs NVMe and page-cache caveat

Files stored under `/tmp` often live on `tmpfs` (RAM-backed). Runs against
`/tmp` measure memory bandwidth and tmpfs latency rather than NVMe or SSD read
latency. Keep profiling fixtures on disk (such as under
`$XDG_CACHE_HOME/qlogg/bench/`) and note whether runs are warm (page cache hit)
or cold. Record cold-read numbers only when you can safely drop caches on a
dedicated test host:

```sh
df -T /tmp "${XDG_CACHE_HOME:-$HOME/.cache}"
sync
# Dedicated test machine only:
echo 3 | sudo tee /proc/sys/vm/drop_caches
```

### Search pattern density matrix

Match density changes which code path dominates. Vectorscan runs in
`HS_MODE_BLOCK` with stop-and-resume callbacks, so callback overhead scales with
matching lines. Include all six classes when benchmarking search:

| Class | Target density | Example pattern | Primary stress path |
| --- | --- | --- | --- |
| Zero-match | `0%` | `QLOGG_NONEXISTENT_SENTINEL_9f8e7d6c` | Pure SIMD scan throughput, UTF-8 pre-validation |
| Low literal | `< 0.01%` | `^PRIORITY=3$` | Sequential I/O and slice dispatch |
| Medium literal | `0.1% - 1%` | `^SYSLOG_IDENTIFIER=kernel$` | Balanced scan, `MatchSet` bucket merges |
| High regex | `> 10%` | `[0-9a-f]{32}` | Vectorscan `HS_SCAN_TERMINATED` stop-and-resume overhead |
| Complex PCRE2 fallback | `0.1% - 1%` | `^MESSAGE=.*(error\|fail\|timeout\|denied).*[0-9]+` | PCRE2 JIT, backtracking limits, match-data churn |
| Case-insensitive & `NOT` | `0.05% - 1%` | `error` (ci, inverted) | Case folding, `roaring_bitmap_rank()` binary search |

On a `journalctl -o export` dump, `[0-9a-f]{32}` typically matches a large
fraction of lines (ID fields such as `_BOOT_ID` and `_MACHINE_ID`). Use it as a
worst-case test for Vectorscan callback resumption and `CRoaring` writes.

## Built-in benchmarks and app diagnostics

### `bench_4gb_log` modes

`benchmarks/bench_4gb_log.cpp` runs without opening a visible window and
defaults to `QT_QPA_PLATFORM=offscreen` with the software renderer when unset.
It reads `VmRSS` from `/proc/self/statm` and `/proc/self/status`.

| Flag | Workload | Asserts gates? |
| --- | --- | --- |
| (none) | 4 GiB 5-run median (`ERROR\|FATAL\|timeout`) | Yes: line-1 `< 100 ms`, search `< 1000 ms`, `VmRSS <= 350 MiB` |
| `--smoke-256mib` | 256 MiB functional + `VmRSS` check (matches GitHub Actions CI) | `VmRSS <= 350 MiB` only |
| `--baseline` | 1-run 4 GiB PCRE2-JIT baseline | No |
| `--scroll-bench` | 10 warmup + 300 measured frames at `1920x1080` (1x) and `3840x2160` (2x) | Prints ADR 0002 verdict |

```sh
./build/profile-relwithdebinfo/benchmarks/bench_4gb_log
./build/profile-relwithdebinfo/benchmarks/bench_4gb_log --baseline
./build/profile-relwithdebinfo/benchmarks/bench_4gb_log --scroll-bench
```

### Logging categories

Defined in `src/app/LoggingCategories.cpp`:

- `qlogg.io`: `PreadByteSource` opens, `pread()` errors, chunk cache activity
- `qlogg.index`: `LineIndexer` scan timing, checkpoint flushes, giant lines
- `qlogg.search`: backend selection, fallback reasons, slice merges, exports
- `qlogg.watch`: `inotify` events, portal fallback polling, rotations
- `qlogg.encoding`: BOM/NUL detection and `uchardet` choices
- `qlogg.archive`: `libarchive` extraction progress and quota pruning
- `qlogg.ui`: viewport state transitions, screen loads, diagnostics

Enable debug output for all QLogg categories or selected categories with
`QT_LOGGING_RULES`:

```sh
QT_LOGGING_RULES="qlogg.*.debug=true" \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
QT_LOGGING_RULES="qlogg.io.debug=true;qlogg.search.debug=true" \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
```

### `config.json` tuning knobs

Defined in `src/app/AppConfig.h` (persisted atomically via `ConfigStore` under
`QStandardPaths::AppConfigLocation`):

| Key | Default | Notes |
| --- | --- | --- |
| `engine.perTabCacheMiB` | `64` | Per-tab quota in `ChunkCacheCoordinator` |
| `engine.globalCacheMiB` | `512` | Shared LRU budget across all open tabs |
| `engine.enableVectorscan` | `true` | Set `false` to compare PCRE2-JIT against Vectorscan |
| `engine.workerThreads` | `0` | `0` selects `clamp(hw - 2, 1, 12)`; max `16` |
| `encoding.pollIntervalMs` | `250` | Metadata polling interval in portal fallback mode |
| `archives.cacheQuotaGiB` | `8` | Disk quota for extracted archives and `stdin` spools |

## Profiling the core engine (`qlogg_core`)

### CPU sampling with `perf`, `hotspot`, and FlameGraph

Record DWARF or frame-pointer call graphs against `bench_4gb_log` or a live
`qlogg` session:

```sh
mkdir -p profiler/traces
perf record -F 999 --call-graph fp -o profiler/traces/search.perf.data -- \
    ./build/profile-relwithdebinfo/benchmarks/bench_4gb_log --smoke-256mib

# Interactive GUI inspection
hotspot profiler/traces/search.perf.data

# SVG flame graph
perf script -i profiler/traces/search.perf.data \
    | ~/src/FlameGraph/stackcollapse-perf.pl \
    | ~/src/FlameGraph/flamegraph.pl > profiler/traces/search.svg
```

Use `--call-graph dwarf,16384` if third-party libraries (ICU, PCRE2, Vectorscan,
Qt) omit frame pointers and truncate stacks under `fp`.

### CPU and OS runtime tracing with `nsys`

When `perf` is unavailable, NVIDIA Nsight Systems captures per-thread CPU
samples and OS synchronization waits:

```sh
mkdir -p profiler/traces
nsys profile --trace=osrt --sample=cpu \
    -o profiler/traces/core-smoke \
    ./build/profile-relwithdebinfo/benchmarks/bench_4gb_log --smoke-256mib
nsys stats --report osrt_sum profiler/traces/core-smoke.nsys-rep
# Optional SQLite export for custom queries
nsys export --type=sqlite profiler/traces/core-smoke.nsys-rep
```

Place environment variables before `nsys profile` (passing `-- env VAR=val`
fails with `Not executable`). CPU IP/backtrace sampling and symbol resolution
require `kernel.perf_event_paranoid <= 1` (or root) even when
`nsys status --environment` prints `OK`; at `2`, `OSRT_CALLCHAINS` contain raw
hex addresses without `MMAP` symbols.

### Per-thread attribution

In `perf report --sort=comm,dso,symbol` or `hotspot` timeline views, separate
work by thread role:

- `LineIndexer`: detached `std::thread` scanning 4 MiB buffers (`kScanBufferBytes`).
- `SearchCoordinator`: per-search `std::thread` pool running checkpoint-aligned
  4 MiB slices; `appendTailScan()` runs single-threaded on appended bytes.
- `FileWatchService`: `inotify` + `eventfd` thread (or 250 ms / 2000 ms `fstat`
  polling).
- `ArchiveExtractor` / `StdinSpooler`: detached extraction and spooling threads.
- `ScratchpadPipelineController`: `std::jthread` running chained decoders.
- Main GUI thread and `QSGRenderThread`: see the GUI section below.

### Known core hot paths

| Component | Location / symbol | What to watch in samples |
| --- | --- | --- |
| `LineIndexer` | `start()`, `lineByteRange()` | `start()` holds `mutex_` across the 4 MiB byte-by-byte `isLfUnit()` loop (no `memchr`/SIMD). `lineByteRange()` reads through `ChunkCacheCoordinator` into a 64 KiB buffer and scans byte-by-byte. |
| `SearchCoordinator` | `readExactFromSource()`, `isValidUtf8()`, `sanitizeUtf8ToReplacement()`, `buildLineStarts()`, `mergeMutex`, `exportMatches()` | Per-slice sequential cursor opens lock `PreadByteSource::mutex_`. `isValidUtf8()` scans the full 4 MiB slice byte-by-byte before matching. `buildLineStarts()` calls `std::string_view::find('\n')` per line. `exportMatches()` opens a cursor per match row with `fsync` + `rename`. |
| `VectorscanSearchBackend` | `onVectorscanMatch()`, `stripSingleTrailingCrPerLine()`, `sanitizeLineUtf8()` | `HS_MODE_BLOCK` returns `HS_SCAN_TERMINATED` on every match and resumes after `\n`, so call overhead scales as `O(matching lines)`. CR stripping adds a copy on CRLF files when patterns contain `.`. Thread-local `hs_clone_scratch()` caches per `dbId`. |
| `Pcre2SearchBackend` | `scanSingleLine()`, `scanValidatedUtf8Block()`, `scanBlock()`, `extractVisibleSpans()` | Allocates and frees `pcre2_match_data_create_8()` / `pcre2_match_data_free_8()` on every call. Check Stage 1 limits (`100000` / `2500` / `16 MiB`), Stage 2 limits (`10000` / `500` / `4 MiB`), and W^X interpreter fallback. |
| `ChunkCacheCoordinator` | `evictIfNeededLocked()`, `invalidateTabFromOffset()`, `clearTab()`, `releaseTab()` | Single `std::mutex mutex_` guards `entries_`, `lru_`, `tabs_`, and `inFlight_`. Eviction reverse-walks `lru_` up to 3 passes checking `use_count() == 1`. Tab invalidation and release scan the full `entries_` map. |
| `MatchSet` | `buildSnapshot()`, `lineAtDisplayRow()` | `buildSnapshot()` clones dirty 65,536-line `CRoaring` buckets via `roaring_bitmap_copy()` at 25 Hz. Inverted `NOT` lookups run a 16-step binary search calling `roaring_bitmap_rank()`. |
| `HighlighterEngine` | `flattenLastWins()` | Allocates `std::vector<Event>`, sorts, and tracks active intervals in `std::set<std::size_t>` for up to 16 PCRE2 rules and 4096 raw spans per line. |

## Profiling memory and disk I/O

### Process RSS and cache counters

Quick peak RSS and page-fault summary:

```sh
/usr/bin/time -v ./build/profile-relwithdebinfo/benchmarks/bench_4gb_log --smoke-256mib
```

Inspect a running `qlogg` PID:

```sh
grep -E 'VmRSS|VmHWM|VmSwap|Threads' /proc/<pid>/status
cat /proc/<pid>/smaps_rollup
```

Run `qlogg --diagnostics` (or open Screen 4, Preferences) to inspect
`ChunkCache` resident bytes, hits, evictions, and staging-cache usage.

### Heap profiling with `heaptrack` and Valgrind

```sh
mkdir -p profiler/traces
heaptrack -o profiler/traces/qlogg.heaptrack \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
heaptrack_gui profiler/traces/qlogg.heaptrack.*.zst

# Alternative: allocation peaks and lifetimes
valgrind --tool=massif --massif-out-file=profiler/traces/massif.out.qlogg \
    ./build/profile-relwithdebinfo/benchmarks/bench_4gb_log --smoke-256mib
ms_print profiler/traces/massif.out.qlogg

# Alternative: temporary-allocation churn
valgrind --tool=dhat --dhat-out-file=profiler/traces/dhat.out.qlogg \
    ./build/profile-relwithdebinfo/benchmarks/bench_4gb_log --smoke-256mib
```

Primary memory owners to separate in heap profiles:

- 256 KiB random-access chunks inside `ChunkCacheCoordinator` (`kChunkBytes`)
- Segmented 65,536-line `CRoaring` buckets (`buckets` + `excludedBuckets`)
- `ViewportRowCache` (`<= 256` rows, `<= 8 MiB` decoded bytes per pane)
- `QImage m_scrollBlitCache` (`width * height * effectiveScale^2 * 4` bytes)
- Transient allocations from `Pcre2SearchBackend` (`pcre2_match_data_*`) and
  `HighlighterEngine::flattenLastWins()`

### Disk I/O and syscall tracing

```sh
# Syscall counts and time for pread64, openat, and fstat
strace -f -c -e pread64,openat,fstat \
    ./build/profile-relwithdebinfo/benchmarks/bench_4gb_log --smoke-256mib

# Per-process block read throughput (1 s interval)
pidstat -d -p <pid> 1

# Live disk I/O per thread
sudo iotop -o -P -p <pid>
```

Check `openat` counts carefully: `SearchCoordinator::readExactFromSource()` and
`exportMatches()` both open sequential descriptors through `/proc/self/fd/<fd>`.

## Profiling the GUI, QML, custom viewport, and Scene Graph

### QML tracing with `qmlprofiler`

QML profiling requires the `profile-qml` build (`-DQT_QML_DEBUG`). Launch the
app with the QML debug server enabled or invoke it directly via `qmlprofiler`:

```sh
mkdir -p profiler/traces
/opt/Qt/6.8.3/gcc_64/bin/qmlprofiler \
    --record=on \
    --output=profiler/traces/ui-scroll.qtd \
    -- \
    ./build/profile-qml/qlogg --new-window /path/to/large.log
```

Killing `qmlprofiler` with `SIGINT` or `timeout` exits before flushing the
`.qtd` file. Close the application window normally to flush, or run timed
captures with `--interactive -o profiler/traces/ui-scroll.qtd` and send `f`
then `q` on stdin.

Target specific event categories with `--include` when traces grow large:

| Mode | Categories | Best for |
| --- | --- | --- |
| `full` | All default categories | First-pass startup, compile, render, and JS breakdown |
| `rendering` | `scenegraph,animations,painting,pixmapcache` | Frame-time percentiles, SVG caching, `MultiEffect`, animations |
| `logic` | `javascript,binding,handlingsignal,compiling,creating` | `screenLoader` creation, `DesignTokens` cascade, `previewHtml()`, signal storms |
| `memory` | `memory,creating` | QV4 allocation churn on tab/screen switches and `QVariantList` rebuilds |

Open `.qtd` traces in **Qt Creator** (`Analyze > QML Profiler > Load QML Trace`)
to inspect the visual timeline, flame graph, and event details interactively.

For CLI summaries or CI comparisons, this repository also includes an optional
JSON summary helper:

```sh
python3 .agents/skills/qt-qml-profiler/references/scripts/parse-qmlprofiler-trace.py \
    profiler/traces/ui-scroll.qtd
```

Key JSON fields:

- `wall_ms_est` and `by_type[].ms_per_frame`: total trace wall estimate and
  per-frame budget consumed per QML event category.
- `animations.frame_ms_p50`, `frame_ms_p95`, `frame_ms_p99`, `frame_ms_max`:
  quantized frame-time percentiles computed from animation framerates. Idle
  startup records only 1 animation frame, so scroll or interact before exiting
  to collect meaningful `p95` and `p99` values.
- `animations.frames_over_25ms`, `frames_over_33ms`, `frames_over_50ms`: stutter
  and stall counts.
- `memory.heap_pages`, `large_items`, `small_items`: QV4 `HeapPage`, `LargeItem`,
  and `SmallItem` allocation counts, bytes, and peak live bytes.
- `pixmap_cache`: `load_requests`, `loaded`, `failed`, `unaccounted`, and sized
  pixmap list (`cache_count_changes` counts both insertions and removals in Qt 6
  `.qtd` files, not evictions alone).
- `hotspots`: top 30 `(filename, line, type)` entries sorted by total time.

`qmlprofiler` stops at the `QQuickPaintedItem` boundary. It records the outer
`paint` / scene-graph cost, but it does not itemize C++ inside
`LogViewportItem::paint()` (`fetchRow()`, `readSpan()`, decoding, PCRE2
highlighting, `std::memmove`, or `QPainter`). Always pair `qmlprofiler` with
native CPU sampling (`perf` or `nsys`).

### Scene Graph and RHI diagnostics

Separate GUI-thread `polish`/`sync` (where `QQuickPaintedItem::paint()` runs)
from `QSGRenderThread` `render`/`swap` (texture upload of `m_scrollBlitCache`).
`QSG_INFO=1` shows whether Qt selected the `basic` render loop (common on
Wayland, where `polish`, `sync`, `render`, and `swap` all run on the GUI
thread and no `QSGRenderThread` appears) or the `threaded` loop, and whether
RHI fell back to OpenGL when Vulkan headers or runtime support are absent.

```sh
QT_LOGGING_RULES="qt.scenegraph.time.*=true;qt.rhi.general=true;qt.quick.dirty=true;qlogg.ui.debug=true" \
    QSG_RENDER_TIMING=1 \
    QSG_INFO=1 \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
```

Visual overlays (use one mode at a time):

```sh
# Catch MultiEffect batch breaks
QSG_VISUALIZE=batches ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log

# Inspect overdraw, full-viewport dirty texture uploads, or clipping
QSG_VISUALIZE=overdraw ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
QSG_VISUALIZE=changes  ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
QSG_VISUALIZE=clip     ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
```

Isolate platform, RHI backend, and dual-GPU routing:

```sh
# Display platform: wayland | xcb | offscreen
QT_QPA_PLATFORM=wayland QSG_RHI_BACKEND=vulkan \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log

# Force OpenGL or Qt Quick software renderer comparison
QT_QPA_PLATFORM=xcb QSG_RHI_BACKEND=opengl \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
QT_QUICK_BACKEND=software \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log

# Dual-GPU laptops (NVIDIA PRIME or Mesa DRI_PRIME)
__NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
DRI_PRIME=1 \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log
```

### Native CPU split: GUI thread vs `QSGRenderThread`

Record the interactive app with `perf` and filter by thread name in `hotspot`
or `perf report`:

- GUI thread symbols: `LogViewportItem::paint`, `fetchRow`, `paintRowText`
  (`O(chars * spans)` loop over `row.spans` plus `QString::fromUtf8` and
  `painter->drawText` per run), `QPainter`, `QFontMetricsF`,
  `HighlighterEngine::evaluateLine`, `ISearchBackend::extractVisibleSpans`, and
  `MatchOverviewBarItem::paint`.
- `QSGRenderThread` symbols: `m_scrollBlitCache` texture upload, `MultiEffect`
  shader passes, swapchain waits, and Wayland/EGL frame sync.

### GUI scenario checklist

Test each scenario individually so traces stay attributable:

- Cold startup: `loadBundledFontsAndCjkFallbacks()` (7 TTFs),
  `DiagnosticsReporter::refresh()` before `Main.qml` loads, and synchronous
  `screenLoader` creation of `MainLogViewerScreen`.
- Continuous scroll (no-wrap vs soft-wrap): compare `m_scrollBlitCache`
  `std::memmove` row shifting against `paintWrappedFull()`, which bypasses the
  blit cache and recomputes `computeWrapBreaks()` every frame.
- Fractional HiDPI scaling: test `QT_SCALE_FACTOR=1.25` and `1.5`. When
  `m_rowHeight * effectiveScale` is non-integer (`exactRowPx` check in
  `LogViewportItem.cpp`), scroll-blit shifting turns off and `QImage` memory
  grows with `effectiveScale^2`.
- Live 25 Hz search: `LogTabController::matchSetUpdated` wipes `m_rowCache` and
  invalidates `m_scrollBlitCache`; `MatchOverviewBarItem::paint()` recomputes
  overview bins and copies `marks->all()`.
- Regex highlighting: `HighlighterEngine::evaluateLine()` runs synchronously on
  the GUI thread on cache miss; `highlighterChanged` clears both caches.
- Drag selection and cursor movement: `cursorLine`, `selAnchor`, and `selActive`
  belong to `ScrollBlitKey`, so each mouse move or arrow key invalidates the
  entire scroll-blit buffer.
- Tab and screen switches: switching tabs clears `m_rowCache` and frees
  `m_scrollBlitCache`. `screenLoader` uses `asynchronous: false`, destroying and
  recreating screens synchronously (Screen 4 instantiates
  `PreferencesSettingsScreen.qml` and calls `DiagnosticsReporter.refresh()`).
- Theme toggles: `DesignTokens.isDark` triggers 11 color-setter invalidations per
  `LogViewportItem`, 5 on `MatchOverviewBarItem`, and re-colorization across all
  `MultiEffect` icons.
- Window resize: `geometryChange()` reallocates `QImage m_scrollBlitCache` when
  the pixel size changes.

### GPU and compositor tools

`LogViewportItem` rasterizes text on the CPU into a `QImage`, so frame captures
in RenderDoc or apitrace rarely help with text painting itself. Use them only
when `QSGRenderThread` compositing, `MultiEffect` passes, or Wayland/EGL swap
stalls dominate `QSG_RENDER_TIMING=1`.

```sh
# Vulkan/OpenGL API + OS wait timeline
nsys profile --trace=opengl,vulkan,osrt \
    -o profiler/traces/gui-rhi \
    ./build/profile-relwithdebinfo/qlogg --new-window /path/to/large.log

# GPU utilization monitors
intel_gpu_top
nvidia-smi dmon -s u -d 1
```

## Symptom-to-tool troubleshooting matrix

| Symptom | Check first | Escalate to |
| --- | --- | --- |
| Line 1 opens `> 100 ms` | `bench_4gb_log`, `strace -c -e pread64,openat,fstat` | `perf` on `LineIndexer::start()` |
| Search `> 1000 ms` | `bench_4gb_log`, match density class | `perf` comparing `VectorscanSearchBackend` vs `Pcre2SearchBackend` |
| `VmRSS > 350 MiB` | `qlogg --diagnostics`, `/proc/<pid>/status` | `heaptrack`, Valgrind `massif` |
| High scroll `p95` / `p99` | `bench_4gb_log --scroll-bench`, `QSG_RENDER_TIMING=1` | `perf` on `LogViewportItem::paint()` & `paintRowText()` |
| Scroll stutters only at 1.25x / 1.5x | `QT_SCALE_FACTOR=1.25`, `QSG_VISUALIZE=changes` | Inspect `exactRowPx` and `QImage` allocation size |
| Tab/screen switch freeze | `qmlprofiler` (`logic` mode) | Qt Creator `Creating`/`Compiling` timeline (or `parse-qmlprofiler-trace.py`) |
| Theme toggle hitch | `qmlprofiler` (`rendering` + `logic`), `QSG_VISUALIZE=batches` | Count `LogViewportItem` setter updates & `MultiEffect` passes |
| Live search UI lag | `QSG_RENDER_TIMING=1` during active search | Check `matchSetUpdated` wiping `m_rowCache` & `m_scrollBlitCache` |
| High disk reads or `openat` spikes | `strace -c -e pread64,openat,fstat`, `pidstat -d` | Check `ChunkCacheCoordinator` eviction & sequential cursor opens |

## Gotchas

- `bench_4gb_log` refuses `/tmp`; keep synthetic and real-world logs on disk
  under `$XDG_CACHE_HOME/qlogg/bench/`.
- `tmpfs` latency hides real NVMe/SSD cold-read costs. Report filesystem type
  (`df -T`) alongside every I/O benchmark number.
- `QT_LOGGING_RULES=*.debug=false` in shell profiles suppresses both QLogg and
  `qt.scenegraph.time.*` logs unless overridden on the command line.
- `qmlprofiler` cannot see inside `LogViewportItem::paint()`, and killing it
  with `SIGINT` drops the `.qtd` file. Always close normally (or use
  `--interactive` with `f` then `q`) and pair it with `perf` or `nsys`.
- On Wayland, Qt often selects the `basic` render loop (no `QSGRenderThread`).
  Check `QSG_INFO=1` before assuming rendering runs off the GUI thread.
- `QQuickPaintedItem::Image` uploads the full viewport texture when dirty;
  `QSG_VISUALIZE=changes` makes unexpected invalidations obvious immediately.
- Never copy `build/profile-qml/` binaries into release packages, AppImages, or
  Flatpaks.
- Profiling artifacts (`profiler/`, `perf.data*`, `*.qtd`, `*.nsys-rep`,
  `*.sqlite`, `heaptrack.*`, `massif.out.*`, `dhat.out.*`, `callgrind.out.*`)
  are gitignored; do not force-add large traces to Git.

## Repository hygiene

Store traces, flame graphs, and reports under `profiler/traces/`. Check
`git status` before committing; `.gitignore` excludes profiling outputs, and the
repository pre-commit hook blocks added files larger than `1024 KiB`. Keep
shared findings as short Markdown summaries or benchmark numbers in PR notes.

---

Last reviewed: 2026-12-26
