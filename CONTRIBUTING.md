<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Contributing to QLogg

All contributions to QLogg (`io.github.jatkeshave.QLogg`) are licensed under the
**Apache License, Version 2.0** and must satisfy REUSE metadata rules.

## Coding Conventions

### C++20 (`qlogg_core`, `qlogg_app`)

- Target C++20 (`CMAKE_CXX_STANDARD 20`, required).
- Format with `clang-format-18` using `.clang-format` (`LLVM`, 4-space indent,
  attached braces, 100-column limit, left pointer alignment).
- Pass `.clang-tidy` (`bugprone-*`, `concurrency-*`, `cppcoreguidelines-*`,
  `modernize-*`, `performance-*`, `readability-*`); dangling handles,
  narrowing 64-to-32 conversions, and ignored return values fail as errors.
- Keep `qlogg_core` strictly Qt-free.
- Read log data with `pread()` (never `mmap`) so external truncation cannot
  raise `SIGBUS`.
- Add SPDX headers (or matching `REUSE.toml` entries) to every new source,
  script, config, and doc file.

### QML (`qlogg_ui`)

- Format with Qt 6.8 `qmlformat` using `.qmlformat.ini` (4 spaces, LF newlines)
  and verify with `scripts/check-qmlformat.sh`.
- Bind visual styles to `DesignTokens`; avoid hard-coded hex colors.
- Keep `NavigationRail` at `64 px`, `StatusBar` at `28 px`, and
  `MatchOverviewBarItem` at `24 px`.

### Qt 6.8 API Ceiling

One codebase compiles against **Qt 6.8.3 LTS** (AppImages: Ubuntu 22.04
`x86_64` and Ubuntu 24.04 `aarch64`) and **Qt 6.11** (Flatpak
`org.kde.Platform//6.11`):

- Avoid APIs or modules introduced in Qt 6.9–6.12 (such as `QtCanvasPainter` or
  `QtCanvas2D`).
- Never link GPLv3-only Qt modules (`Qt6::Charts`, `Qt6::DataVisualization`,
  `Qt6::Quick3D`, `Qt6::VirtualKeyboard`, `Qt6::NetworkAuth`,
  `Qt6::WaylandCompositor`).

## Pre-Commit Setup

Install the Python CLI tools and system analyzers:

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

Enable the hook and check the repository:

```sh
pre-commit install
pre-commit run --all-files
```

`.pre-commit-config.yaml` runs hygiene checks (`trailing-whitespace`,
`end-of-file-fixer`, `check-yaml`, `check-json`, `check-toml`,
`check-added-large-files`, `check-merge-conflict`) and local hooks for
`clang-format`, `qmlformat`, `cmake-lint`, `shellcheck`, `reuse lint`,
`static-analysis` (`clang-tidy` + `cppcheck`), and `build-and-test`
(incremental build, `all_qmllint`, and offscreen `ctest`).

### Preset Override and Emergency Skip Variables

- `QLOGG_PRECOMMIT_PRESET=<preset>` overrides the CMake preset for
  `scripts/check-static-analysis.sh` and `scripts/check-build-and-test.sh`
  (defaults to `local-dev-debug` if `CMakeUserPresets.json` exists, else
  `dev-debug`).
- `QLOGG_SKIP_STATIC_ANALYSIS=1` skips `clang-tidy` and `cppcheck` locally.
- `QLOGG_SKIP_BUILD_TEST=1` skips incremental build, `all_qmllint`, and `ctest`
  locally.

## Conventional Commits

Format commit messages and PR titles as
[Conventional Commits](https://www.conventionalcommits.org/):

```text
<type>(<scope>): <imperative summary>
```

Common types: `feat`, `fix`, `perf`, `refactor`, `docs`, `test`, `build`, `ci`,
`chore`. Common scopes: `core`, `app`, `ui`, `search`, `io`, `archive`,
`scratchpad`, `packaging`, `ci`, `docs`.

## Pull Request Checklist

- [ ] Add SPDX headers or matching `REUSE.toml` rules.
- [ ] Respect the Qt 6.8 API ceiling and GPLv3-only Qt module denylist.
- [ ] Pass dual-Qt CI (Qt 6.8.3 LTS Ubuntu 22.04/24.04 and `org.kde.Sdk//6.11`).
- [ ] Pass `clang-format-18`, `cmake-lint`, `qmllint`/`check-qmlformat.sh`, and
      `reuse lint`.
- [ ] Add or update tests and keep ASan/UBSan and TSan clean.
- [ ] Update the matching ADR in `docs/adr/` when architecture contracts change.
- [ ] Leave `.agents/` and `skills-lock.json` unmodified.
