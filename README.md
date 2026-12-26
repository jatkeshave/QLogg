<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# QLogg

**QLogg** (`io.github.jatkeshave.QLogg`) is an Apache-2.0 licensed, read-only Linux
desktop log viewer built with C++20 and Qt 6 QML following the `QLogg — Material 3`
design system. It is designed for inspecting, live-tailing, regex-searching, and
decoding log files and compressed archives up to `4 GiB` on `x86_64` and `aarch64`.

> **Platform Status:** `v0.1.0` — Linux (`x86_64` and `aarch64`). **macOS is not
> supported at this moment**; see [ROADMAP.md](ROADMAP.md) for planned macOS
> support and upcoming milestones.

## Highlights

- **Large-file viewing:** Opens multi-gigabyte logs up to `4 GiB` with bounded memory,
  a custom 64-bit virtualized viewport, bookmarks, horizontal windowing, and soft wrap.
- **Live tailing:** Safe read-only `pread()` access handles appends, in-place
  truncation, and log rotation without crashing on `SIGBUS`.
- **Fast regex search:** Two-stage Vectorscan SIMD and `libpcre2-8` regex search with
  case-sensitive and inverted (`NOT`) modes in a synchronized split view.
- **Encoding support:** Automatic BOM, NUL-byte, and `uchardet` detection with
  one-click per-tab encoding override.
- **Power workflows:** Ordered regex highlighters with live preview, an offline
  chained Scratchpad payload decoder (Base64, URL, Hex, gzip/zlib, JWT, HTML entities,
  Unix timestamps, JSON/XML formatting), and disk-staged archive inspection (`.gz`,
  `.bz2`, `.xz`, `.zst`, `.zip`, `.tar.*`).
- **Material 3 UI:** Five desktop screens with bundled OFL-1.1 fonts and light/dark
  themes.

## Installation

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
Ubuntu 22.04+ on `x86_64` and `aarch64`:

```sh
chmod +x QLogg-<version>-<arch>.AppImage
./QLogg-<version>-<arch>.AppImage --version
./QLogg-<version>-<arch>.AppImage --diagnostics
```

## CLI Usage

- `qlogg --version` — print version and exit `0`.
- `qlogg --diagnostics` — print build, Qt, engine, and SIMD diagnostics and exit `0`.
- `qlogg <file...>` — open files in the active instance.
- `qlogg --new-window [file...]` — launch an independent window.
- `qlogg -` — spool `stdin` into `$XDG_CACHE_HOME/qlogg/extracted/`.

## Roadmap

**Platform Support:** QLogg `v0.1.x` supports **Linux only** (`x86_64` and
`aarch64`). **macOS is not supported at this moment.**

Planned milestones — including macOS support (`v0.2.0`), Flathub submission, and
future backlog items — are tracked in [ROADMAP.md](ROADMAP.md).

## Documentation

- [Roadmap](ROADMAP.md)
- [Development & Building from Source](docs/DEVELOPMENT.md)
- [Profiling Guide](docs/PROFILING.md)
- [Contributing](CONTRIBUTING.md)
- [Architecture Decision Records](docs/adr/)
- [Design System Reference](docs/design/DESIGN.md)
- [Security Policy](SECURITY.md)
- [Third-Party Notices](THIRD_PARTY_NOTICES.md)

## License

Licensed under the Apache License, Version 2.0. See [LICENSE](LICENSE),
[NOTICE](NOTICE), and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
