<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# QLogg

**QLogg** (`io.github.jatkeshave.QLogg`) is an Apache-2.0 licensed, read-only Linux
desktop log viewer built with C++20 and Qt 6 QML following the `QLogg — Material 3`
design system. It is designed for inspecting, live-tailing, regex-searching, and
decoding log files and compressed archives up to `4 GiB` on `x86_64` and `aarch64`.

> **Project Status:** Phase 0 (Foundation, governance, ADRs, design references, CI
> skeleton, and bootstrap binary). See [docs/designs/qlogg.md](docs/designs/qlogg.md)
> for the full specification and delivery phases.

## Three-Layer Architecture

QLogg separates engine logic, Qt integration, and presentation under a strict
**Qt 6.8 API ceiling** (no Qt 6.9–6.12-only modules):

1. **`qlogg_core` (Qt-free C++20 Engine):** Aligned `pread()` I/O with a bounded
   random-access LRU chunk cache (`ChunkCacheCoordinator`) and dedicated sequential
   scan descriptor, `libarchive` disk-backed extraction and `stdin` spooling under
   `$XDG_CACHE_HOME/qlogg/extracted/`, `uchardet` + BOM/NUL encoding detection,
   two-tier 64-line sparse checkpoint indexing, Vectorscan SIMD + `libpcre2-8`
   regex search with `CRoaring` segmented match sets, `inotify`/portal file
   watching, SHA-256, and Qt-free Scratchpad transforms.
2. **`qlogg_app` (C++20 Qt 6.8 Bridge):** ICU-backed text decoding, custom 64-bit
   `LogViewportItem` and `MatchOverviewBarItem` (`QQuickPaintedItem`), view
   controllers, `StreamingJsonFormatter`, XML formatter, single-instance
   `QLocalServer` IPC, atomic `config.json` (`schemaVersion: 1`), and diagnostics.
3. **`qlogg_ui` (Qt 6.8 QML Material 3):** `DesignTokens` singleton, `64 px`
   `NavigationRail`, `28 px` status bar, non-blocking `StatusBanner`, and all five
   screens (Main Log & Search Split View, Highlighters Configuration, Scratchpad &
   Payload Decoder, Preferences & Encoding Settings, Predefined Filters & Archives).

## Installation & Folder-Portal Escalation

### Flatpak (planned Phase 4)

QLogg targets `org.kde.Platform//6.11` with portal-only permissions (no
`--filesystem=host` and no `--share=network`):

```sh
flatpak install flathub io.github.jatkeshave.QLogg
flatpak run io.github.jatkeshave.QLogg /path/to/app.log
```

**Folder-Portal Escalation for Log Rotation:** When a file is opened through a
Flatpak single-file Document Portal mount (`/run/user/$UID/doc/<hash>/<file>`),
parent directories are hidden and rename-based rotation (`tail -F`) cannot be
detected automatically. QLogg switches to bounded metadata polling and displays a
non-blocking `StatusBanner` with a one-click **Grant folder access** action
(`FolderDialog`). After confirming `<folder>/<basename>`, QLogg re-anchors the
`(st_dev, st_ino)` baseline and monitors rotated inodes via `fstatat`/`openat`.

### AppImage (planned Phase 4)

AppImages bundle Qt 6.8.3 LTS built on Ubuntu 22.04 LTS (`glibc 2.35`) for
Ubuntu 22.04+ on `x86_64` (Vectorscan `-DFAT_RUNTIME=ON`) and `aarch64` (baseline
ARMv8-A NEON). Qt and `uchardet` remain dynamically linked for LGPL replacement:

```sh
chmod +x QLogg-<version>-<arch>.AppImage
./QLogg-<version>-<arch>.AppImage --version
./QLogg-<version>-<arch>.AppImage --diagnostics
```

## Building from Source

Prerequisites for Phase 0: CMake `>= 3.25`, Ninja, a C++20 compiler (`gcc-12+`),
and Qt `>= 6.8` (`Qt6::Core`, `Qt6::Test`).

```sh
cmake --preset ci-release
cmake --build --preset ci-release
ctest --preset ci-release --output-on-failure
```

Available Ninja presets in `CMakePresets.json`: `dev-debug`, `ci-release`,
`ci-asan-ubsan`, `ci-tsan`, `ci-coverage`, and `bench-release`.

## CLI Usage (Target Interface)

- `qlogg --version` — print version and exit `0`.
- `qlogg --diagnostics` — print build, Qt, engine, and SIMD diagnostics and exit `0`.
- `qlogg <file...>` — open files in the active instance (Phase 1+).
- `qlogg --new-window [file...]` — launch an independent window (Phase 1+).
- `qlogg -` — spool `stdin` into `$XDG_CACHE_HOME/qlogg/extracted/` (Phase 1+).

## Documentation

- Specification: [docs/designs/qlogg.md](docs/designs/qlogg.md)
- Architecture Decision Records: [docs/adr/](docs/adr/)
  - [0001: `pread()` I/O and LRU Chunk Cache](docs/adr/0001-pread-lru-chunk-cache.md)
  - [0002: Custom C++ 64-Bit Viewport and Sparse Index](docs/adr/0002-custom-cpp-64bit-viewport-and-sparse-index.md)
  - [0003: Vectorscan, `libpcre2-8`, and `CRoaring` Search](docs/adr/0003-vectorscan-pcre2-croaring-search.md)
  - [0004: Qt 6.8 Ceiling, Dual Packaging, and Portal Watch](docs/adr/0004-qt68-ceiling-dual-packaging-and-portal-watch.md)
- Design System Reference: [docs/design/DESIGN.md](docs/design/DESIGN.md)
- Contributing: [CONTRIBUTING.md](CONTRIBUTING.md)
- Security Policy: [SECURITY.md](SECURITY.md)
- Third-Party Notices: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)

## License

Licensed under the Apache License, Version 2.0. See [LICENSE](LICENSE),
[NOTICE](NOTICE), and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
