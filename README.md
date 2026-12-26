<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# QLogg

**QLogg** (`io.github.jatkeshave.QLogg`) is an Apache-2.0 licensed, read-only Linux
desktop log viewer built with C++20 and Qt 6 QML following the `QLogg — Material 3`
design system. It is designed for inspecting, live-tailing, regex-searching, and
decoding log files and compressed archives up to `4 GiB` on `x86_64` and `aarch64`.

> **Project Status:** `v0.1.0` — Linux (`x86_64` & `aarch64`), Phases 0–4
> complete. **macOS is not supported at this moment**; see [ROADMAP.md](ROADMAP.md)
> for planned macOS support and future milestones.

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

### Flatpak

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

### AppImage

AppImages bundle Qt 6.8.3 LTS built on Ubuntu 22.04 LTS (`glibc 2.35`) for
Ubuntu 22.04+ on `x86_64` (Vectorscan `-DFAT_RUNTIME=ON`) and `aarch64` (baseline
ARMv8-A NEON). Qt and `uchardet` remain dynamically linked for LGPL replacement:

```sh
chmod +x QLogg-<version>-<arch>.AppImage
./QLogg-<version>-<arch>.AppImage --version
./QLogg-<version>-<arch>.AppImage --diagnostics
```

## Building from Source

### Dependencies

#### Build Toolchain

- CMake `>= 3.25`
- Ninja
- C++20 and C compiler (`gcc-12+` or Clang with C++20 support)
- `pkg-config`
- POSIX threads (`Threads::Threads`)

#### Qt 6 (`>= 6.8`, strict Qt 6.8 API ceiling)

- Required modules: `Qt6::Core`, `Qt6::Gui`, `Qt6::Qml`, `Qt6::Quick`,
  `Qt6::QuickControls2`, `Qt6::QuickDialogs2`, `Qt6::QmlIntegration`, `Qt6::Svg`,
  `Qt6::Network` (local-socket IPC only), and `Qt6::ShaderTools` (runtime/QML
  shaders).
- Test modules (when `QLOGG_BUILD_TESTS=ON`): `Qt6::Test`, `Qt6::QuickTest`.
- System graphics/windowing development headers required by `Qt6::Gui`:
  OpenGL/GLVND (`libglvnd`/`mesa-libGL`) and `libxkbcommon`.

#### Required Native C/C++ Libraries

- `zlib >= 1.2.11`
- `libpcre2-8 >= 10.40` (with JIT and Unicode enabled)
- `CRoaring >= 4.0.0` (CMake package `roaring::roaring` or pkg-config `roaring`)
- `libarchive >= 3.6.0` with native `gzip`, `bzip2`, `xz`, and `zstd` filter
  support (verified at CMake configure time via `check_c_source_runs`)
- `uchardet >= 0.0.8` (kept dynamically linked for `LGPL-2.1-or-later`)

#### Optional Native Libraries

- `Vectorscan` (`libhs >= 5.4.11`) for SIMD-accelerated search
  (`-DQLOGG_ENABLE_VECTORSCAN=ON` by default; falls back to `libpcre2-8` only
  when absent). Building Vectorscan from source additionally requires `ragel 6.10`
  and `boost` headers.

### Installing Dependencies

#### Fedora

When using a standalone Qt 6.8 SDK (for example under `/opt/Qt/6.8.3/gcc_64`):

```sh
sudo dnf install -y \
    cmake ninja-build gcc-c++ pkgconf-pkg-config \
    libglvnd-devel mesa-libGL-devel libxkbcommon-devel \
    zlib-devel pcre2-devel croaring-devel libarchive-devel uchardet-devel \
    vectorscan-devel
```

To build against Fedora's system Qt 6 packages instead of a standalone SDK, also
install:

```sh
sudo dnf install -y \
    qt6-qtbase-devel qt6-qtdeclarative-devel \
    qt6-qtsvg-devel qt6-qtshadertools-devel
```

*(Omit `vectorscan-devel` if you prefer to fall back to `libpcre2-8` only.)*

#### Ubuntu / Debian

On Ubuntu 24.04+ / Debian with matching package versions:

```sh
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
    cmake ninja-build g++ pkg-config \
    libgl1-mesa-dev libxkbcommon-dev libfontconfig1-dev libdbus-1-dev libicu-dev \
    zlib1g-dev libzstd-dev liblzma-dev libbz2-dev \
    libpcre2-dev libarchive-dev libuchardet-dev libroaring-dev libvectorscan-dev
```

On **Ubuntu 22.04 LTS**, distro `apt` repositories ship older versions of
several dependencies (`CRoaring`, `libpcre2-8`, `uchardet`, `Vectorscan`, and
Qt 6). See
[packaging/appimage/Dockerfile.ubuntu2204](packaging/appimage/Dockerfile.ubuntu2204)
for the pinned source builds (`pcre2-10.44`, `boost 1.86.0`, `ragel 6.10`,
`vectorscan 5.4.11`, `CRoaring v4.2.1`, `uchardet v0.0.8`) and `aqtinstall`
Qt 6.8.3 LTS setup.

### Configuring, Building, and Testing

```sh
cmake --preset ci-release
cmake --build --preset ci-release
ctest --preset ci-release --output-on-failure
```

Available Ninja presets in `CMakePresets.json`: `dev-debug`, `ci-release`,
`ci-asan-ubsan`, `ci-tsan`, `ci-coverage`, and `bench-release`.

#### Custom Qt SDK & Build-Tree RUNPATH

When Qt 6 is installed outside standard system paths (such as
`/opt/Qt/6.8.3/gcc_64`), pass `-DCMAKE_PREFIX_PATH=/path/to/Qt/6.8.x/gcc_64` or
define inherited presets in a gitignored `CMakeUserPresets.json` (do not
hardcode machine-specific paths in `CMakePresets.json`).

On Linux/Unix, CMake embeds absolute `DT_RUNPATH` entries into build-tree
binaries (starting with `Qt6::Core`'s library directory and any non-system
dependency directories), so `ldd` and running `./build/<preset>/qlogg` work
directly from the build tree without setting `LD_LIBRARY_PATH`. Install-tree
targets (`cmake --install`) continue to use `$ORIGIN`-relative RPATH via
`qt_standard_project_setup()` for portable AppImage and Flatpak packaging.

## CLI Usage

- `qlogg --version` — print version and exit `0`.
- `qlogg --diagnostics` — print build, Qt, engine, and SIMD diagnostics and exit `0`.
- `qlogg <file...>` — open files in the active instance.
- `qlogg --new-window [file...]` — launch an independent window.
- `qlogg -` — spool `stdin` into `$XDG_CACHE_HOME/qlogg/extracted/`.

## Roadmap

**Platform Support:** QLogg `v0.1.x` supports **Linux only** (`x86_64` and
`aarch64`). **macOS is not supported at this moment** (configuring on macOS fails
fast in `CMakeLists.txt`).

Planned milestones — including macOS support (`v0.2.0`), Flathub submission, and
future backlog items — are tracked in [ROADMAP.md](ROADMAP.md).

## Documentation

- Roadmap: [ROADMAP.md](ROADMAP.md)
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
