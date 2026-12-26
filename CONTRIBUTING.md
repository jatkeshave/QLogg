<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Contributing to QLogg

Thank you for contributing to QLogg (`io.github.jatkeshave.QLogg`). All
contributions are licensed under the **Apache License, Version 2.0** and must
comply with REUSE metadata requirements.

## Coding Conventions

### C++20 (`qlogg_core`, `qlogg_app`)

- Standard: C++20 (`CMAKE_CXX_STANDARD 20`, required).
- Formatting: `clang-format-18` with repository `.clang-format` (`BasedOnStyle: LLVM`,
  4-space indent, attached braces, 100-column limit, left pointer alignment).
- Static analysis: `.clang-tidy` enables `bugprone-*`, `concurrency-*`,
  `cppcoreguidelines-*`, `modernize-*`, `performance-*`, and `readability-*` with
  warnings-as-errors for dangling references, narrowing 64-to-32 conversions, and
  ignored return values.
- `qlogg_core` **must remain strictly Qt-free**.
- Read-only file access: use `pread()` (never `mmap`) for log file data so external
  truncation never triggers `SIGBUS`.
- Every new source, script, config, and doc file requires SPDX headers (or coverage
  in `REUSE.toml`).

### QML (`qlogg_ui`)

- Format with Qt 6.8 `qmlformat` using `.qmlformat.ini` (4 spaces, LF newlines) and
  verify with `scripts/check-qmlformat.sh`.
- Bind visual styles exclusively to `DesignTokens` (no hard-coded hex colors).
- Keep the custom `NavigationRail` at `64 px`, `StatusBar` at `28 px`, and
  `MatchOverviewBarItem` at `24 px`.

### Qt 6.8 API Ceiling

QLogg compiles from a single codebase against **Qt 6.8.3 LTS** (AppImage on Ubuntu
22.04) and **Qt 6.11** (Flatpak `org.kde.Platform//6.11`):

- Do **not** use APIs or modules introduced in Qt 6.9–6.12 (such as
  `QtCanvasPainter` or `QtCanvas2D`).
- Do **not** link GPLv3-only Qt modules (`Qt6::Charts`, `Qt6::DataVisualization`,
  `Qt6::Quick3D`, `Qt6::VirtualKeyboard`, `Qt6::NetworkAuth`,
  `Qt6::WaylandCompositor`).

## Pre-Commit Setup

Install the required Python CLI tools and system packages:

```sh
# Python CLI tools (recommended via uv)
uv tool install pre-commit
uv tool install cmakelang --with pyyaml
uv tool install reuse

# Fedora
sudo dnf install -y clang-tools-extra cppcheck ShellCheck

# Ubuntu / Debian
sudo apt-get install -y --no-install-recommends \
    clang-format-18 clang-tidy-18 cppcheck shellcheck
```

Install the git hook and verify the whole repository:

```sh
pre-commit install
pre-commit run --all-files
```

The repository `.pre-commit-config.yaml` runs standard hygiene checks
(`trailing-whitespace`, `end-of-file-fixer`, `check-yaml`, `check-json`,
`check-toml`, `check-added-large-files`, `check-merge-conflict`) plus local
hooks for `clang-format`, `qmlformat`, `cmake-lint`, `shellcheck`,
`reuse lint`, `static-analysis` (`clang-tidy` + `cppcheck`), and
`build-and-test` (incremental build, `all_qmllint`, and offscreen `ctest`).

### Preset Selection & Emergency Skip Variables

- `QLOGG_PRECOMMIT_PRESET=<preset>`: override the CMake preset used by
  `scripts/check-static-analysis.sh` and `scripts/check-build-and-test.sh`
  (defaults to `local-dev-debug` when `CMakeUserPresets.json` exists, else
  `dev-debug`).
- `QLOGG_SKIP_STATIC_ANALYSIS=1`: skip `clang-tidy` and `cppcheck` during an
  emergency local commit.
- `QLOGG_SKIP_BUILD_TEST=1`: skip incremental build, `all_qmllint`, and `ctest`
  during an emergency local commit.

## Conventional Commits

Use [Conventional Commits](https://www.conventionalcommits.org/) for commit messages
and PR titles:

```text
<type>(<scope>): <imperative summary>
```

Common types: `feat`, `fix`, `perf`, `refactor`, `docs`, `test`, `build`, `ci`,
`chore`. Common scopes: `core`, `app`, `ui`, `search`, `io`, `archive`,
`scratchpad`, `packaging`, `ci`, `docs`.

## Pull Request Checklist

- [ ] SPDX / REUSE license headers added or matched in `REUSE.toml`.
- [ ] Respects Qt 6.8 API ceiling and GPLv3-only Qt module denylist.
- [ ] Dual-Qt CI checks pass (Qt 6.8.3 LTS Ubuntu 22.04 and `org.kde.Sdk//6.11`).
- [ ] `clang-format-18`, `cmake-lint`, `qmllint`/`check-qmlformat.sh` (when QML
      changes), and `reuse lint` pass.
- [ ] Unit/integration/QML tests added or updated; ASan/UBSan and TSan clean.
- [ ] Relevant ADR under `docs/adr/` updated if architectural contracts changed.
- [ ] `.agents/` and `skills-lock.json` left unmodified.
