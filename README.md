<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# QLogg

**QLogg** (`io.github.jatkeshave.QLogg`) reads, live-tails, regex-searches, and
decodes multi-gigabyte log files and compressed archives on Linux. Built with
C++20 and Qt 6 QML following the `QLogg — Material 3` design system.

[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![CI](https://img.shields.io/github/actions/workflow/status/jatkeshave/QLogg/ci.yml?branch=master)](https://github.com/jatkeshave/QLogg/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/jatkeshave/QLogg)](https://github.com/jatkeshave/QLogg/releases)

> **Platform:** `v0.1.0` targets **Linux** (`x86_64` and `aarch64`).
> macOS support is planned for `v0.2.0`; see [ROADMAP.md](ROADMAP.md).

## Features

- **Large-file viewing:** Opens logs up to `4 GiB` with bounded memory using a
  custom 64-bit `QQuickItem` scene-graph viewport (pooled row tiles), bookmarks,
  horizontal windowing, and soft wrap.
- **Safe live tailing:** Uses stateless read-only `pread()` access so appends,
  in-place truncation, and log rotation never trigger `SIGBUS`.
- **Fast regex search:** Combines Vectorscan SIMD and `libpcre2-8` regex search
  with case-sensitive and inverted (`NOT`) modes in a synchronized split view.
- **Encoding detection:** Detects BOM, NUL-byte, and `uchardet` encodings with
  one-click per-tab override.
- **Power workflows:** Includes ordered regex highlighters with live preview, an
  offline chained Scratchpad decoder (Base64, URL, Hex, gzip/zlib, JWT, HTML
  entities, Unix timestamps, JSON/XML formatting), and disk-staged archive
  inspection (`.gz`, `.bz2`, `.xz`, `.zst`, `.zip`, `.tar.*`).
- **Material 3 UI:** Ships five desktop screens with bundled OFL-1.1 fonts,
  monochrome SVG icons, and Light, Dark, and Follow System themes.

## Installation

Prebuilt Linux packages (`x86_64` and `aarch64`) and `SHA256SUMS` are published
on [GitHub Releases](https://github.com/jatkeshave/QLogg/releases).

### Flatpak

QLogg targets `org.kde.Platform//6.11` with portal-only permissions (no
`--filesystem=host` and no `--share=network`). Download the single-file
`.flatpak` bundle for your architecture from
[GitHub Releases](https://github.com/jatkeshave/QLogg/releases) (Flathub
submission is planned for `v0.2.0`; see [ROADMAP.md](ROADMAP.md)):

```sh
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install --user QLogg-<version>-<arch>.flatpak
flatpak run io.github.jatkeshave.QLogg /path/to/app.log
```

**Folder-Portal Escalation for Log Rotation:** When you open a file through a
Flatpak single-file Document Portal mount (`/run/user/$UID/doc/<hash>/<file>`),
the sandbox hides the parent directory and prevents automatic rename-rotation
detection (`tail -F`). QLogg switches to bounded metadata polling and displays a
non-blocking `StatusBanner` with a **Grant folder access** action. Confirm
`<folder>/<basename>` in `FolderDialog` to re-anchor the `(st_dev, st_ino)`
baseline and monitor rotated inodes via `fstatat`/`openat`.

### AppImage

Download an AppImage from
[GitHub Releases](https://github.com/jatkeshave/QLogg/releases). AppImages
bundle Qt 6.8.3 LTS for `x86_64` (built on Ubuntu 22.04 LTS, `glibc 2.35`) and
`aarch64` (built on Ubuntu 24.04 LTS, `glibc 2.39`):

```sh
chmod +x QLogg-<version>-<arch>.AppImage
./QLogg-<version>-<arch>.AppImage --version
./QLogg-<version>-<arch>.AppImage --diagnostics
```

### Verifying Release Artifacts

Each release publishes `QLogg-<version>-<arch>.AppImage`,
`QLogg-<version>-<arch>.flatpak` (`x86_64` and `aarch64`), `SHA256SUMS`, and
GitHub SLSA Build Provenance Attestations:

```sh
# Verify SHA-256 checksums for downloaded files
sha256sum -c --ignore-missing SHA256SUMS

# Verify SLSA build provenance with GitHub CLI (gh >= 2.49)
gh attestation verify QLogg-<version>-<arch>.AppImage --repo jatkeshave/QLogg
gh attestation verify QLogg-<version>-<arch>.flatpak --repo jatkeshave/QLogg
```

## Usage

```sh
qlogg --version            # print version and exit 0
qlogg --diagnostics        # print build, Qt, engine, and SIMD diagnostics
qlogg /var/log/syslog      # open files in the active instance
qlogg --new-window app.log # launch an independent window
journalctl -o export | qlogg -  # spool stdin to $XDG_CACHE_HOME/qlogg/extracted/
```

## Contributing

Contributions are welcome under the Apache License, Version 2.0. See
[CONTRIBUTING.md](CONTRIBUTING.md) for coding standards, REUSE licensing, and
pre-commit hooks.

```sh
cmake --preset ci-release
cmake --build --preset ci-release
ctest --preset ci-release --output-on-failure
```

For distro dependencies and custom Qt SDK paths, read
[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## Roadmap

Planned milestones — including macOS support and Flathub submission — live in
[ROADMAP.md](ROADMAP.md).

## Documentation

- [Roadmap](ROADMAP.md)
- [Development & Building from Source](docs/DEVELOPMENT.md)
- [CI/CD Architecture](docs/CI_CD.md)
- [Release Process](docs/RELEASING.md)
- [Profiling Guide](docs/PROFILING.md)
- [Contributing](CONTRIBUTING.md)
- [Architecture Decision Records](docs/adr/)
- [Design System Reference](docs/design/DESIGN.md)
- [Security Policy](SECURITY.md)
- [Third-Party Notices](THIRD_PARTY_NOTICES.md)

## License

Licensed under the Apache License, Version 2.0. See [LICENSE](LICENSE),
[NOTICE](NOTICE), and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
