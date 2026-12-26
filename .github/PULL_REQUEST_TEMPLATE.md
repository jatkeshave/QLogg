<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

## Summary

<!-- Briefly describe the change and the delivery phase (Phase 0–4) or issue it addresses. -->

## Type of Change

- [ ] `feat` (new feature)
- [ ] `fix` (bug fix)
- [ ] `perf` (performance improvement)
- [ ] `refactor` (code restructuring without behavior change)
- [ ] `docs` / `test` / `build` / `ci` / `chore`

## Verification & Governance Checklist

- [ ] All new/modified files carry SPDX / REUSE headers (or match `REUSE.toml`) and `reuse lint` passes.
- [ ] Changes stay strictly within the **Qt 6.8 API ceiling** (no Qt 6.9–6.12-only APIs/modules).
- [ ] No GPLv3-only Qt modules linked (`Charts`, `DataVisualization`, `Quick3D`, `VirtualKeyboard`, `NetworkAuth`, `WaylandCompositor`).
- [ ] Dual-Qt CI checks pass: Qt 6.8.3 LTS (Ubuntu 22.04) and `org.kde.Sdk//6.11` (Flatpak).
- [ ] Formatting & linting pass (`clang-format-18`, `cmake-lint`, `qmllint` / `scripts/check-qmlformat.sh` if QML changed).
- [ ] Unit/integration/QML tests added or updated; ASan/UBSan and TSan suites pass.
- [ ] Relevant ADR under `docs/adr/` added or updated if architectural contracts changed.
- [ ] `.agents/`, `skills-lock.json`, and `docs/designs/qlogg.md` are untouched.
