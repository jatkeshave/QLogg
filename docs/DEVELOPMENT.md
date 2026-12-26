<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Development & Building from Source

This guide covers QLogg's internal architecture, build dependencies, CMake
presets, and local build-tree runtime configuration.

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
[packaging/appimage/Dockerfile.ubuntu2204](../packaging/appimage/Dockerfile.ubuntu2204)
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
`ci-asan-ubsan`, `ci-tsan`, `ci-coverage`, `bench-release`,
`profile-relwithdebinfo`, and `profile-qml`.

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

## Related Docs

- Contributing & Pre-Commit Checks: [CONTRIBUTING.md](../CONTRIBUTING.md)
- Profiling Guide: [docs/PROFILING.md](PROFILING.md)
- Architecture Decision Records: [docs/adr/](adr/)
- Design System Reference: [docs/design/DESIGN.md](design/DESIGN.md)
