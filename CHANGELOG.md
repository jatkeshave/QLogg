<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Changelog

All notable changes to QLogg will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).
Entries are curated from [Conventional Commits](https://www.conventionalcommits.org/).

## [Unreleased]

Target release: **0.1.0**

### Added

- Repository governance, Apache-2.0 / REUSE licensing (`LICENSE`, `NOTICE`,
  `REUSE.toml`, `LICENSES/`, `THIRD_PARTY_NOTICES.md`).
- Documentation (`README.md`, `ROADMAP.md`, `CONTRIBUTING.md`, `SECURITY.md`,
  `CHANGELOG.md`, `docs/DEVELOPMENT.md`).
- Formatting, static analysis, and GitHub governance configs (`.editorconfig`,
  `.gitattributes`, `.gitignore`, `.clang-format`, `.clang-tidy`, `.cmake-format.yaml`,
  `.pre-commit-config.yaml`, `.github/`).
- Architecture Decision Records `0001`–`0004` under `docs/adr/`.
- Offline `QLogg — Material 3` design reference docs and 5-screen HTML mockups under
  `docs/design/`.
- CMake project, Ninja presets, compiler warning/sanitizer/dependency modules,
  CI/CD workflows (including static analysis and CodeQL), Ubuntu 22.04 Qt 6.8.3 LTS
  toolchain Dockerfile, and `qlogg` CLI (`--version`, `--diagnostics`).
