<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# ADR 0005: CI/CD Pipeline Architecture, GHCR Toolchain Images, and Supply-Chain Hardening

- **Status:** Accepted
- **Date:** 2026-12-26
- **Author:** Keshav Jat (`jatkeshave`)
- **Area:** CI/CD, Release Engineering & Supply-Chain Security

## Context

The initial `v0.1.0` CI/CD workflows validated QLogg across Qt 6.8.3 LTS
(`x86_64` / `aarch64`) and `org.kde.Sdk//6.11`, but operational experience
during `v0.1.0` exposed five structural weaknesses:

1. **Workflow duplication and uncached builds:** Docker Buildx setup, Linux
   metadata validation, and Flatpak SDK installation were copy-pasted across
   `ci.yml` and `release.yml`. Flatpak builds recompiled all bundled native
   dependencies on every run (`~15m32s` on `x86_64`, `~10m33s` on `aarch64`),
   and every Qt 6.8.3 job re-invoked `docker/build-push-action` (which also
   generated stray `.dockerbuild` artifacts that broke the first `v0.1.0`
   release upload).
2. **Supply-chain and runtime gaps:** Workflows referenced mutable major tags
   (`@v3`/`@v4`/`@v6`) and `:latest` (`flatpak-external-data-checker`), omitted
   `persist-credentials: false`, placed write permissions at workflow scope,
   installed the LLVM 18 GPG key into `/etc/apt/trusted.gpg.d/` without SHA-256
   verification, left Python lint tools unpinned, and triggered Node 20 runtime
   deprecation warnings on every run.
3. **Release safety gaps:** `release.yml` published live immediately on tag
   push with no draft review, no `workflow_dispatch` dry-run mode, no
   prerelease SemVer support, no `origin/master` ancestry gate, no SLSA build
   provenance attestations, and no `v*` tag-protection ruleset.
4. **Branch-protection coverage gap:** `Protect master` required only lint,
   static analysis, and CodeQL, omitting the dual-Qt build matrix, while
   lacking path-gating for docs-only pull requests.
5. **Documentation gap:** Contributors and maintainers had no `docs/CI_CD.md`
   or `docs/RELEASING.md`, `README.md` pointed users to Flathub ahead of the
   `v0.2.0` submission, and `SECURITY.md` omitted CI/CD supply-chain controls.

## Decision

1. **Composite actions and prebuilt GHCR toolchain images:**
   - Extract `.github/actions/setup-toolchain-image`,
     `.github/actions/setup-flatpak`, and
     `.github/actions/validate-linux-metadata` to eliminate duplication between
     `ci.yml` and `release.yml`.
   - Publish `ghcr.io/jatkeshave/qlogg-ubuntu2204:x86_64`,
     `ghcr.io/jatkeshave/qlogg-ubuntu2404:aarch64`, and
     `ghcr.io/jatkeshave/qlogg-static-analysis:x86_64` via
     `.github/workflows/toolchain-images.yml`.
   - Configure `setup-toolchain-image` to pull from GHCR first and fall back
     automatically to Buildx (`type=gha` cache) when a pull misses or a pull
     request modifies Dockerfiles (`force-build: 'true'`).
   - Add `ccache` caching in `build-qt68`, `.flatpak-builder/cache` OSTree
     caching in `setup-flatpak`, and `LINUXDEPLOY_CACHE_DIR` caching in
     `build-appimage.sh` / `release.yml`.

2. **Path-gated CI with a `CI Gate` aggregator:**
   - Add a native `git diff --name-only` `changes` job in `ci.yml` and
     `codeql.yml` so docs-only pull requests skip heavy build/CodeQL jobs
     without third-party path-filter actions.
   - Add an `if: always()` `CI Gate` job in `ci.yml` that fails unless every
     upstream job succeeds or is skipped, and enforce `CI Gate`, `Static checks
     and formatting`, `Static analysis (clang-tidy, cppcheck, qmllint,
     qmlformat)`, and `Analyze (c-cpp)` in `scripts/setup-github-project.sh`.

3. **Draft-first, idempotent release pipeline:**
   - Default `release.yml` to `--draft` on `v*` tag pushes and add
     `workflow_dispatch` inputs (`tag`, `draft`, `dry_run`).
   - Support SemVer prereleases (`vX.Y.Z-rc.N` -> `--prerelease`, comparing
     `CMakeLists.txt` against `core_version`), require `origin/master` ancestry
     for stable tags, run `flatpak-builder-lint repo`, enrich release notes
     with install snippets and `SHA256SUMS`, and make draft updates idempotent.
   - Add a `v*` tag-protection ruleset in `scripts/setup-github-project.sh`
     blocking tag deletion and force-updates.

4. **Supply-chain hardening and SLSA provenance:**
   - Upgrade all Actions to Node 24-compatible majors and pin every `uses:` to
     full 40-character commit SHAs (plus `@sha256:` digest pinning for
     `flatpak-external-data-checker`).
   - Enforce top-level `permissions: {}` with job-level least privilege and
     `persist-credentials: false` on every `actions/checkout`.
   - Move `clang-tidy-18` into `packaging/appimage/Dockerfile.static-analysis`
     with a SHA-256-verified LLVM 18 signing key scoped via `signed-by=`, and
     pin Python linters in `.github/lint-requirements.txt`.
   - Attach SLSA Build Provenance Attestations via
     `actions/attest-build-provenance` alongside `SHA256SUMS` for all release
     assets (deferring Cosign/SBOM to a future release if needed).
   - Group weekly Dependabot `github-actions` updates and ignore `ubuntu` major
     bumps in `/packaging/appimage` to preserve the Ubuntu 22.04 (`glibc 2.35`)
     AppImage baseline.

5. **Dedicated CI/CD and Releasing documentation:**
   - Split reference architecture (`docs/CI_CD.md`) from operational release
     and recovery procedures (`docs/RELEASING.md`), cross-link them from
     `README.md`, `CONTRIBUTING.md`, `docs/DEVELOPMENT.md`, and `SECURITY.md`,
     and align `README.md` with GitHub Release `.flatpak` bundles until Flathub
     launches in `v0.2.0`.

## Consequences

- **Positive:** Cuts routine CI and release wall-clock time via GHCR images,
  `ccache`, and Flatpak OSTree caching; removes Node 20 deprecation warnings;
  hardens token, action, and binary supply chains with verifiable SLSA
  provenance; prevents accidental live publishing of broken releases; closes
  the `master` branch-protection gap without slowing docs-only PRs.
- **Negative:** Maintainers must explicitly promote draft releases after
  verification and keep SHA-pinned Actions updated through weekly grouped
  Dependabot pull requests.
