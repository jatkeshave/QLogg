<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# QLogg Roadmap

Tracks completed releases, planned milestones, and backlog items for **QLogg**
(`io.github.jatkeshave.QLogg`).

> **Platform:** `v0.1.x` supports **Linux** (`x86_64` and `aarch64`).
> Configuring on macOS fails fast in `CMakeLists.txt`; macOS support is scoped
> under `v0.2.0`.

## v0.1.0 (Current — Linux)

Shipped in `v0.1.0` on Linux (`x86_64` and `aarch64`):

- **Core engine (`qlogg_core`):**
  - Stateless `pread()` I/O with a bounded per-tab and global LRU chunk cache
    (`ChunkCacheCoordinator`) and dedicated sequential scan descriptor.
  - Two-tier 64-line sparse checkpoint index with `std::memchr` newline
    scanning, giant-line auxiliary offsets, and dual monotonic snapshot counters
    (`ContentGeneration` / `SnapshotEpoch`).
  - Two-stage single-line regex and literal search using Vectorscan SIMD with
    `libpcre2-8` fallback, thread-local `pcre2_match_data`, and segmented
    `CRoaring` match sets.
  - Disk-backed `libarchive` extraction and `stdin` spooling under
    `$XDG_CACHE_HOME/qlogg/extracted/`, `uchardet` + BOM/NUL encoding detection,
    SHA-256 hashing, and Qt-free Scratchpad transforms.
  - Linux `inotify` + Flatpak Document Portal-aware file watching with
    inode-reuse rotation recovery and folder-portal escalation (`tail -F`).
- **Qt 6.8 application bridge (`qlogg_app`):**
  - Custom 64-bit `LogViewportItem` (`QQuickItem::updatePaintNode()` pooled
    row-tile rendering) and `MatchOverviewBarItem` (`QQuickPaintedItem`).
  - ICU-backed decoding, `StreamingJsonFormatter`, XML formatter, single-instance
    `QLocalServer` IPC, atomic `config.json` (`schemaVersion: 1`), and
    diagnostics reporting.
- **Material 3 UI (`qlogg_ui`):**
  - Five desktop screens under a strict **Qt 6.8 API ceiling**: Main Log & Search
    Split View, Highlighters Configuration, Scratchpad & Payload Decoder,
    Preferences & Encoding Settings, and Predefined Filters & Archives.
  - Shared `QLogg*` Material 3 primitives, monochrome Material Symbols SVG icons,
    persistent active highlighter selection, and Light, Dark, and Follow System
    themes.
- **Packaging and release artifacts:**
  - AppImages bundling Qt 6.8.3 LTS: `x86_64` built on Ubuntu 22.04 LTS
    (`glibc 2.35`, Vectorscan `-DFAT_RUNTIME=ON`) and `aarch64` built on Ubuntu
    24.04 LTS (`glibc 2.39`, ARMv8-A NEON).
  - Flatpak manifest targeting `org.kde.Platform//6.11` with portal-only
    permissions and desktop integration metadata.

## v0.2.0 (Planned — macOS Support & Flathub)

- **`FileWatchService` Darwin backend:**
  - Add a `kqueue` / `FSEvents` backend to replace Linux-only `sys/inotify.h`
    and `sys/eventfd.h`.
  - Support Darwin `st_mtimespec` timestamps and BSD `statfs` (replacing
    Linux-only `sys/vfs.h`).
- **`DiagnosticsReporter` and runtime paths:**
  - Replace `/proc/cpuinfo` parsing with `sysctlbyname` CPU and SIMD detection.
  - Add macOS staging path (`~/Library/Caches/QLogg/extracted`).
  - Place `SingleInstanceService` local sockets in macOS runtime directories.
- **Build, packaging, and CI:**
  - Add `.app` bundle and `.dmg` packaging rules in `CMakeLists.txt`.
  - Configure Apple code signing and notarization.
  - Publish a Homebrew cask formula.
  - Add GitHub Actions `macos-14` / `macos-15` runners (Apple Silicon `arm64`).
- **Linux distribution:**
  - Submit `io.github.jatkeshave.QLogg` to Flathub.

## Future / Backlog

- Multi-file and directory regex search.
- Persistent search history across sessions.
- Windows platform evaluation.
