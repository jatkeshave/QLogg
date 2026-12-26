# Third-Party Notices

This document lists third-party software, libraries, fonts, icons, and build-time
tools referenced or distributed with **QLogg** (`io.github.jatkeshave.QLogg`,
licensed under `Apache-2.0`).

> **Note on Checksums:** Source-archive SHA-256 digests marked `TODO(verify-sha256)`
> below must be populated and verified against official upstream release tarballs
> when locking packaging digests online (Phase 0/4 release preparation). No
> placeholder or unverified digests are fabricated in this file.

---

## Runtime / Distributed Dependencies

### 1. Qt 6 (`6.8.3 LTS` AppImage / `6.11` Flatpak)

- **SPDX License:** `LGPL-3.0-only` (selected open-source license; also available commercially from The Qt Company Ltd.)
- **Modules Used:** `Qt6::Core`, `Qt6::Gui`, `Qt6::Qml`, `Qt6::Quick`, `Qt6::QuickControls2`, `Qt6::QuickDialogs2`, `Qt6::QmlIntegration`, `Qt6::Svg`, `Qt6::Network` (local-socket IPC only; TLS/bearer plugins excluded).
- **GPLv3-Only Denylist (Excluded):** `Qt6::Charts`, `Qt6::DataVisualization`, `Qt6::Quick3D`, `Qt6::VirtualKeyboard`, `Qt6::NetworkAuth`, `Qt6::WaylandCompositor`.
- **Dynamic Linking & Replacement Notice (LGPLv3 §4(d)(1)):**
  - In **AppImage** builds, Qt 6.8.3 LTS shared libraries (`libQt6*.so.6` and plugins) remain **dynamically linked** to permit user modification and library replacement. Users may replace any bundled Qt shared library by running:
    ```sh
    ./QLogg-<version>-<arch>.AppImage --appimage-extract
    # Replace the target library under squashfs-root/usr/lib/ (or plugins under squashfs-root/usr/plugins/)
    ./squashfs-root/AppRun
    ```
  - In **Flatpak** builds, Qt 6.11 is supplied externally by the `org.kde.Platform//6.11` runtime.
- **Upstream Source Archive:**
  - Qt 6.8.3 LTS: `https://download.qt.io/official_releases/qt/6.8/6.8.3/single/qt-everywhere-src-6.8.3.tar.xz`
  - SHA-256: `cdd3a69967208276bb01af7ace7dba0ba53e679f886a4cbe624225c60fb73f2c`
  - Qt 6.11 (Flatpak): supplied by `org.kde.Platform//6.11` (see KDE/Flathub runtime manifest for corresponding sources).

### 2. Vectorscan `5.4.11`

- **SPDX License:** `BSD-3-Clause`
- **Linkage:** Static library (`-DFAT_RUNTIME=ON` runtime dispatch on `x86_64`; baseline ARMv8-A NEON on `aarch64`).
- **Upstream Repository:** `https://github.com/VectorCamp/vectorscan`
- **Source Archive:** `https://github.com/VectorCamp/vectorscan/archive/refs/tags/vectorscan/5.4.11.tar.gz`
- **SHA-256:** `905f76ad1fa9e4ae0eb28232cac98afdb96c479666202c5a4c27871fb30a2711`

### 3. `libpcre2-8` (`pcre2-10.44` in AppImage; runtime-supplied in Flatpak)

- **SPDX License:** `BSD-3-Clause WITH PCRE2-exception`
- **Linkage:** Shared/system library (`libpcre2-8>=10.40`, JIT + Unicode enabled).
- **Upstream Repository:** `https://github.com/PCRE2Project/pcre2`
- **Source Archive:** `https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.44/pcre2-10.44.tar.gz`
- **SHA-256:** `86b9cb0aa3bcb7994faa88018292bc704cdbb708e785f7c74352ff6ea7d3175b`

### 4. CRoaring `v4.2.1`

- **SPDX License:** `Apache-2.0 OR MIT` (used under `Apache-2.0`)
- **Linkage:** Static library (`-DBUILD_SHARED_LIBS=OFF`).
- **Upstream Repository:** `https://github.com/RoaringBitmap/CRoaring`
- **Source Archive:** `https://github.com/RoaringBitmap/CRoaring/archive/refs/tags/v4.2.1.tar.gz`
- **SHA-256:** `3514728e9eb8c90dbc00a9e337302eb458c65be2f9501a3e882d051599c4a74c`

### 5. `libarchive` (`>= 3.6.0`)

- **SPDX License:** `BSD-2-Clause`
- **Linkage:** Dynamic library (Ubuntu 22.04 system library in AppImage; `org.kde.Platform//6.11` in Flatpak).
- **Upstream Repository:** `https://github.com/libarchive/libarchive`
- **Source Archive:** Corresponding distro/runtime source package (`TODO(verify-sha256: libarchive tarball pinned by distro/runtime)`).

### 6. `uchardet` `v0.0.8`

- **SPDX License:** `MPL-1.1 OR GPL-2.0-or-later OR LGPL-2.1-or-later`
- **Distribution Choice:** Distributed **dynamically linked** (`-DBUILD_SHARED_LIBS=ON`) under **`LGPL-2.1-or-later`**.
- **Replacement Notice (LGPLv2.1 §6):** Because `libuchardet.so*` is dynamically linked in both AppImage and Flatpak bundles, users may replace it with a compatible modified version (in AppImage via `--appimage-extract` and `./squashfs-root/AppRun`).
- **Upstream Repository:** `https://gitlab.freedesktop.org/uchardet/uchardet`
- **Source Archive:** `https://www.freedesktop.org/software/uchardet/releases/uchardet-0.0.8.tar.xz`
- **SHA-256:** `e97a60cfc00a1c147a674b097bb1422abd9fa78a2d9ce3f3fdcc2e78a34ac5f0`
- **Additional License Texts:** Upstream `MPL-1.1` / `LGPL-2.1-or-later` texts accompany the upstream source archive at the URL above.

### 7. Compression Filter Libraries (runtime via `libarchive` and `zlib`)

| Library | SPDX License | Role | Upstream / Source Availability | SHA-256 |
| :--- | :--- | :--- | :--- | :--- |
| `zlib` (`>= 1.2.11`) | `Zlib` | `gzip`/`zlib` Scratchpad decompression & `libarchive` filter | `https://zlib.net/` (system/runtime package) | `TODO(verify-sha256: zlib)` |
| `zstd` (`libzstd`) | `BSD-3-Clause` | `.zst` archive filter via `libarchive` | `https://github.com/facebook/zstd` (system/runtime package) | `TODO(verify-sha256: zstd)` |
| `liblzma` (XZ Utils) | `0BSD` | `.xz` archive filter via `libarchive` | `https://tukaani.org/xz/` (system/runtime package) | `TODO(verify-sha256: xz/liblzma)` |
| `libbz2` (bzip2) | `bzip2-1.0.6` | `.bz2` archive filter via `libarchive` | `https://sourceware.org/bzip2/` (system/runtime package) | `TODO(verify-sha256: bzip2)` |

### 8. Bundled Fonts (`src/ui/QLogg/Ui/assets/fonts/`)

| Font Family | SPDX License | Upstream |
| :--- | :--- | :--- |
| Space Grotesk | `OFL-1.1` | `https://github.com/floriankarsten/space-grotesk` |
| Inter | `OFL-1.1` | `https://github.com/rsms/inter` |
| JetBrains Mono | `OFL-1.1` | `https://github.com/JetBrains/JetBrainsMono` |

Full license text: `LICENSES/OFL-1.1.txt`.

### 9. Bundled Icons (`src/ui/QLogg/Ui/assets/icons/`)

| Asset Set | SPDX License | Upstream |
| :--- | :--- | :--- |
| Material Symbols | `Apache-2.0` | `https://github.com/google/material-design-icons` |

Full license text: `LICENSES/Apache-2.0.txt`.

---

## Build-Time-Only Dependencies (Not Distributed)

The following tools and header-only libraries are used solely to compile Vectorscan
and are **not** bundled or distributed in QLogg AppImage or Flatpak runtime payloads:

| Tool / Library | Version | SPDX License | Purpose | Source Archive / SHA-256 |
| :--- | :--- | :--- | :--- | :--- |
| `ragel` | `6.10` | `GPL-2.0-only` (build-time code generator; output not linked as GPL library) | Vectorscan parser generator | `https://www.colm.net/files/ragel/ragel-6.10.tar.gz` (`5f156edb65d20b856d638dd9ee2dfb43285914d9aa2b6ec779dac0270cd56c3f`) |
| `boost` (headers only) | `1.86.0` | `BSL-1.0` | Vectorscan build-time headers | `https://archives.boost.io/release/1.86.0/source/boost_1_86_0.tar.gz` (`2575e74ffc3ef1cd0babac2c1ee8bdb5782a0ee672b1912da40e5b4b591ca01f`) |

---

## Vendored Development Agent Skills (Repository Only, Not Distributed)

Files under `.agents/skills/**` are development-time agent skills from
`TheQtCompanyRnD/agent-skills` (pinned in `skills-lock.json`). They are **not**
compiled into or distributed with QLogg binaries.

- **SPDX License:** `LicenseRef-Qt-Commercial OR BSD-3-Clause` (used under `BSD-3-Clause`).
- **License Texts:** `LICENSES/BSD-3-Clause.txt` and `LICENSES/LicenseRef-Qt-Commercial.txt`.
