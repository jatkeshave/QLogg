<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# QLogg Roadmap

This document tracks completed releases, planned milestones, and backlog ideas
for **QLogg** (`io.github.jatkeshave.QLogg`).

> **Platform Notice:** QLogg `v0.1.x` supports **Linux only** (`x86_64` and
> `aarch64`). **macOS is not supported at this moment** — configuring on Darwin
> fails fast in `CMakeLists.txt`. Planned macOS support is scoped under `v0.2.0`
> below.

## v0.1.0 (Current — Linux)

Delivered in `v0.1.0` on Linux (`x86_64` and `aarch64`):

- **Architecture & Core Engine (`qlogg_core`):**
  - Stateless `pread()` I/O with a bounded random-access LRU chunk cache
    (`ChunkCacheCoordinator`) and dedicated sequential scan descriptor.
  - Two-tier 64-line sparse checkpoint index with giant-line auxiliary offsets
    and dual monotonic snapshot counters (`ContentGeneration` / `SnapshotEpoch`).
  - Two-stage single-line regex and literal search powered by Vectorscan SIMD
    with `libpcre2-8` fallback and segmented `CRoaring` match sets.
  - `libarchive` disk-backed extraction and `stdin` spooling under
    `$XDG_CACHE_HOME/qlogg/extracted/`, `uchardet` + BOM/NUL encoding detection,
    SHA-256 hashing, and Qt-free Scratchpad transforms.
  - Linux `inotify` + Flatpak Document Portal-aware file watching with
    folder-portal escalation for rename-based log rotation (`tail -F`).
- **Qt 6.8 Application Bridge (`qlogg_app`):**
  - Custom 64-bit `LogViewportItem` and `MatchOverviewBarItem`
    (`QQuickPaintedItem`), ICU-backed text decoding, `StreamingJsonFormatter`,
    XML formatter, single-instance `QLocalServer` IPC, atomic `config.json`
    (`schemaVersion: 1`), and diagnostics reporting.
- **Material 3 UI (`qlogg_ui`):**
  - All five screens under a strict **Qt 6.8 API ceiling**: Main Log & Search
    Split View, Highlighters Configuration, Scratchpad & Payload Decoder,
    Preferences & Encoding Settings, and Predefined Filters & Archives.
- **Packaging & Release Artifacts:**
  - AppImage builds on Ubuntu 22.04 LTS (`glibc 2.35`) bundling Qt 6.8.3 LTS
    for `x86_64` (Vectorscan `-DFAT_RUNTIME=ON`) and `aarch64` (ARMv8-A NEON).
  - Flatpak manifest targeting `org.kde.Platform//6.11` with portal-only
    permissions and desktop integration metadata.

## v0.2.0 (Planned — macOS Support & Platform Polish)

> **Status:** Planned. **macOS is not supported at this moment.**

- **`FileWatchService` Darwin Backend:**
  - Implement a `kqueue` / `FSEvents` file-watching backend to replace
    Linux-only `sys/inotify.h` and `sys/eventfd.h`.
  - Support Darwin `st_mtimespec` stat timestamps and BSD `statfs` semantics
    (replacing Linux-only `sys/vfs.h`).
- **`DiagnosticsReporter` & Runtime Paths:**
  - Replace `/proc/cpuinfo` parsing with `sysctlbyname` CPU/SIMD feature
    detection on macOS.
  - Add macOS `StagingDir` path (`~/Library/Caches/QLogg/extracted`).
  - Configure `SingleInstanceService` local-socket placement for macOS runtime
    directories.
- **Build, Packaging & CI:**
  - Add macOS `.app` bundle and `.dmg` packaging rules in `CMakeLists.txt`.
  - Set up Apple code signing and notarization.
  - Publish a Homebrew cask formula.
  - Add GitHub Actions `macos-14` / `macos-15` CI runners (Apple Silicon
    `arm64`).
- **Performance & Rendering Polish:**
  - Upgrade `LogViewportItem` toward `QQuickItem::updatePaintNode()` / GPU-friendly rendering and fix fractional-DPI scroll-blit invalidation to maintain 60 Hz (`p95 <= 16.6 ms`) at 4K 2x HiDPI and 1.25x/1.5x scaling.
  - Accelerate `LineIndexer` newline scanning (SIMD / `memchr` and reduced lock scope) to bring indexing throughput closer to parallel search speed.
  - Reduce Vectorscan dense-match callback overhead and reuse thread-local `pcre2_match_data` allocations on high-density regex workloads.
  - Preserve viewport caches across live 25 Hz search updates, cursor/selection changes, and screen switches, and optimize `ChunkCacheCoordinator` tab eviction/invalidation.
- **Linux Distribution:**
  - Official Flathub submission for `io.github.jatkeshave.QLogg`.

## Future / Backlog

- Multi-file and directory regex search.
- Persistent search history across sessions.
- Windows platform evaluation.
