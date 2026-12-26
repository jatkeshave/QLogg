<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Changelog

All notable changes to QLogg will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).
Entries are curated from [Conventional Commits](https://www.conventionalcommits.org/).

## [Unreleased]

## [0.1.0] - 2026-12-26

### Added

- Repository governance, Apache-2.0 / REUSE licensing (`LICENSE`, `NOTICE`,
  `REUSE.toml`, `LICENSES/`, `THIRD_PARTY_NOTICES.md`).
- Documentation (`README.md`, `ROADMAP.md`, `CONTRIBUTING.md`, `SECURITY.md`,
  `CHANGELOG.md`, `docs/DEVELOPMENT.md`, `docs/PROFILING.md`).
- Formatting, static analysis, and GitHub governance configs (`.editorconfig`,
  `.gitattributes`, `.gitignore`, `.clang-format`, `.clang-tidy`, `.cmake-format.yaml`,
  `.pre-commit-config.yaml`, `.github/`).
- Architecture Decision Records `0001`–`0004` under `docs/adr/`.
- Offline `QLogg — Material 3` design reference docs and 5-screen HTML mockups under
  `docs/design/`.
- CMake project, Ninja presets, compiler warning/sanitizer/dependency modules,
  CI/CD workflows (including static analysis, CodeQL, AppImage, and Flatpak),
  Ubuntu 22.04 Qt 6.8.3 LTS toolchain Dockerfile, and `qlogg` CLI (`--version`,
  `--diagnostics`, `--new-window`, stdin spooling).
- Read-only `pread()` LRU chunk cache, 64-bit sparse line index, Vectorscan SIMD and
  `libpcre2-8` regex search with CRoaring compressed match sets, live tailing with
  Flatpak folder-portal escalation, multi-encoding detection and per-tab override,
  and disk-staged compressed archive inspection.
- Material 3 Qt 6.8 QML UI aligned with the QLogg design system (`DesignTokens`,
  shared `QLoggButton`/`QLoggIconButton`/`QLoggTextField`/`QLoggChip`/
  `QLoggPageHeader`/`QLoggCard` primitives, monochrome Material Symbols SVG icons,
  `Follow System` theme option, overview match density bar toggle, Scratchpad
  JSON syntax highlighting, contextual status bar summaries, and full-precision
  locale-formatted line counts).
- Persistent active highlighter selection (`activeHighlighterId` /
  `highlighterDisabled` in `config.json`) with explicit **Applied** vs. editing
  indicators and an **Apply to logs** action in Highlighters Configuration.

### Changed

- Optimized core line indexing, chunk caching, search backends, and scene-graph
  row-tile viewport rendering alongside expanded 64-bit benchmarks and tests.
- Aligned `HighlightersConfigScreen` table column widths so long regex patterns
  scroll cleanly and `#RRGGBB` color fields do not clip.

### Fixed

- Removed default `= nullptr` constructor parameters from all six `QML_SINGLETON`
  controllers (`ApplicationController`, `PreferencesController`,
  `HighlightersController`, `PredefinedFiltersController`,
  `ScratchpadPipelineController`, `DiagnosticsReporter`) so Qt 6.8 invokes
  `create(QQmlEngine*, QJSEngine*)` instead of instantiating disconnected duplicate
  copies inside QML.
- Rendered `WholeLine` highlighter backgrounds flush from the gutter divider to
  the right viewport edge with a translucent cursor-line tint so highlighted rows
  keep their background color when selected.
- Guarded `PredefinedFiltersController::reloadFromStore()` to emit change signals
  only when filters, favorites, or cache quota actually changed.
- Fixed large file line counts and cursor coordinates rendering in scientific
  notation (`e+07`) and clipping in `StatusBar`.
- Fixed `FileWatchService` inode-reuse rotation recovery inside the `ENOENT`
  retry window and synchronized `start()` until watches arm.
- Fixed `qlogg_app` CMake target linkage so `CRoaring` headers retain
  `-isystem` flags in `CodeQL` builds, and switched `aarch64` Qt 6.8.3 builds
  to Ubuntu 24.04 (`glibc 2.39`) to match upstream `linux_gcc_arm64` binaries.
