<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# CI/CD Architecture

This document explains QLogg's GitHub Actions workflows, toolchain containers,
caching strategy, supply-chain security controls, and local verification
workflow on Linux `x86_64` and `aarch64`.

For step-by-step release execution and recovery procedures, see
[Release Process](RELEASING.md). For architectural rationale, see
[ADR 0004](adr/0004-qt68-ceiling-dual-packaging-and-portal-watch.md) and
[ADR 0005](adr/0005-ci-cd-architecture-and-supply-chain-hardening.md).

## Workflow inventory

| Workflow | File | Triggers | Runners | Purpose |
| --- | --- | --- | --- | --- |
| **CI** | `.github/workflows/ci.yml` | `push` (`master`), `pull_request` (`master`), `workflow_dispatch` | `ubuntu-24.04`, `ubuntu-24.04-arm` | Path-gated lint, static analysis, dual-Qt matrix (`Qt 6.8.3` + `org.kde.Sdk//6.11`), sanitizers, coverage, and `CI Gate` |
| **Release** | `.github/workflows/release.yml` | `push` (`tags: ['v*']`), `workflow_dispatch` | `ubuntu-24.04`, `ubuntu-24.04-arm` | Metadata validation, multi-arch AppImage and Flatpak builds, smoke tests, `SHA256SUMS`, SLSA provenance, and draft/published GitHub Releases |
| **Toolchain Images** | `.github/workflows/toolchain-images.yml` | `push` (Dockerfile changes on `master`), schedule, `workflow_dispatch` | `ubuntu-24.04`, `ubuntu-24.04-arm` | Builds and pushes pinned Qt 6.8.3 and static-analysis images to GHCR |
| **CodeQL** | `.github/workflows/codeql.yml` | `push` (`master`), `pull_request` (`master`), weekly Monday `03:30 UTC`, `workflow_dispatch` | `ubuntu-24.04` | Path-gated C/C++ CodeQL Action v4 (`build-mode: manual`, `security-extended,security-and-quality`) |
| **Flatpak External Data Checker** | `.github/workflows/flatpak-ext-data-checker.yml` | Weekly Monday `06:00 UTC`, `workflow_dispatch` | `ubuntu-24.04` | Checks pinned external sources in `packaging/flatpak/io.github.jatkeshave.QLogg.yml` |
| **Dependabot** | `.github/dependabot.yml` | Weekly | GitHub managed | Grouped `github-actions` updates and `/packaging/appimage` Docker updates (ignoring `ubuntu` major bumps) |

### Reusable composite actions and pinned requirements

Shared setup logic lives in local composite actions so `ci.yml` and
`release.yml` stay aligned:

| Path | Role |
| --- | --- |
| `.github/actions/setup-toolchain-image` | Pulls the matching `ghcr.io/jatkeshave/qlogg-*` image; falls back to Buildx (`type=gha` cache) on pull miss or `force-build: 'true'` |
| `.github/actions/setup-flatpak` | Installs `flatpak`/`flatpak-builder`, adds Flathub, installs `org.kde.Platform//6.11` + `org.kde.Sdk//6.11` (and optional `org.flatpak.Builder`), and restores/saves `.flatpak-builder/cache` |
| `.github/actions/validate-linux-metadata` | Validates `packaging/linux/io.github.jatkeshave.QLogg.metainfo.xml` (`appstreamcli validate --no-net`) and rendered `io.github.jatkeshave.QLogg.desktop.in` (`desktop-file-validate`) |
| `.github/lint-requirements.txt` | Pins exact Python package versions (`reuse`, `cmakelang`, `pyyaml`) for the `lint` job |

## CI pipeline architecture

`ci.yml` uses a lightweight `changes` job (`Detect changed paths`) that inspects
`git diff --name-only` on pull requests. On `push` to `master`, it enables
`code`, `flatpak`, and `workflows` while computing `dockerfiles` via `git diff`
so non-Dockerfile pushes still pull prebuilt GHCR images; on
`workflow_dispatch`, it sets `code`, `flatpak`, and `workflows` to `true` and
`dockerfiles` to `false`. Documentation-only pull requests skip heavy
C++/Flatpak/CodeQL builds while still running `lint` and passing `CI Gate`.

```mermaid
flowchart LR
    Trigger(["push (master) / PR / dispatch"]) --> Changes["changes: Detect changed paths"]
    Trigger --> CQLChanges["codeql: changes"]

    Changes --> Lint["lint: Static checks and formatting"]
    Changes -->|"code or dockerfiles"| SA["static-analysis (clang-tidy, cppcheck, qmllint, qmlformat)"]
    Changes -->|"code or dockerfiles"| Qt68["build-qt68 (x86_64 Ubuntu 22.04 / aarch64 Ubuntu 24.04)"]
    Changes -->|"code or flatpak"| Flatpak["build-flatpak-kde611 (x86_64 / aarch64)"]

    Lint --> Gate["ci-gate: CI Gate"]
    SA --> Gate
    Qt68 --> Gate
    Flatpak --> Gate

    CQLChanges -->|"code"| CodeQL["Analyze (c-cpp)"]
```

### Concurrency policy

- `ci.yml` and `codeql.yml` cancel superseded runs only on pull requests
  (`cancel-in-progress: ${{ github.event_name == 'pull_request' }}`). Pushes to
  `master` always run to completion.
- `release.yml`, `toolchain-images.yml`, and `flatpak-ext-data-checker.yml` set
  `cancel-in-progress: false` to prevent interrupted publishes or partial image
  pushes.

### CI job contracts and quality gates

| Job | Display name | Scope and enforced gates |
| --- | --- | --- |
| `changes` | `Detect changed paths` | Sets `code`, `flatpak`, `dockerfiles`, and `workflows` via `git diff --name-only` on PRs; on `push`, sets `code`/`flatpak`/`workflows` to `true` and computes `dockerfiles` via `git diff`; on `workflow_dispatch`, sets `dockerfiles=false` |
| `lint` | `Static checks and formatting` | Always runs: `./scripts/check-clang-format.sh`, dynamic `cmake-lint` across all CMake files, `reuse lint`, `shellcheck -S warning`, `actionlint .github/workflows/*.yml`, and `validate-linux-metadata` |
| `static-analysis` | `Static analysis (clang-tidy, cppcheck, qmllint, qmlformat)` | Runs inside `qlogg-static-analysis:x86_64`: parallel `clang-tidy-18` (`-p build/ci-release`), `all_qmllint`, `./scripts/check-qmlformat.sh`, plus `cppcheck` with Markdown job summary |
| `build-qt68` | `Qt 6.8.3 LTS / Ubuntu 22.04 (x86_64)` & `Qt 6.8.3 LTS / Ubuntu 24.04 (aarch64)` | Runs inside pinned toolchain images with `ccache`: `ci-release` build + `ctest`, `bench_4gb_log --smoke-256mib`, `ci-asan-ubsan`, `ci-tsan`, `ci-coverage` + `gcovr` (`src/core/` `>= 85%` line / `>= 80%` branch; `src/app/` `>= 75%` line) |
| `build-flatpak-kde611` | `Flatpak org.kde.Sdk//6.11 (x86_64 / aarch64)` | Uses `setup-flatpak`: runs `flatpak-builder-lint` on both the manifest and exported `repo`, builds QLogg with `-DQLOGG_FLATPAK_BUILD=ON`, and runs offscreen `ctest` |
| `ci-gate` | `CI Gate` | `if: always()` aggregator across `changes`, `lint`, `static-analysis`, `build-qt68`, and `build-flatpak-kde611`; requires `changes` and `lint` to be `success`, and `static-analysis`, `build-qt68`, and `build-flatpak-kde611` to be `success` or `skipped` |
| `analyze` (`codeql.yml`) | `Analyze (c-cpp)` | Builds `ci-release` (`Vectorscan=OFF`, tests/benchmarks off) under CodeQL Action v4 (`build-mode: manual`) with `security-extended,security-and-quality` |

> [!NOTE]
> `flatpak-builder-lint repo` currently excludes only the two pre-Flathub
> (`v0.2.0`) screenshot checks (`metainfo-missing-screenshots` and
> `appstream-screenshots-not-mirrored-in-ostree`) while gating on all other
> repository lint errors.

### Branch and tag protection

`scripts/setup-github-project.sh` configures two GitHub repository rulesets:

1. **`Protect master` (branch ruleset):** Blocks deletion and non-fast-forward
   pushes, requires pull requests, and enforces four required status checks:
   - `CI Gate`
   - `Static checks and formatting`
   - `Static analysis (clang-tidy, cppcheck, qmllint, qmlformat)`
   - `Analyze (c-cpp)`
2. **`Protect release tags` (tag ruleset):** Prevents deletion and
   non-fast-forward updates on `refs/tags/v*` so released tags remain immutable.

## Toolchain containers and caching strategy

QLogg ships AppImages built against **Qt 6.8.3 LTS** on two glibc baselines
([ADR 0004](adr/0004-qt68-ceiling-dual-packaging-and-portal-watch.md)):

- `x86_64`: Ubuntu 22.04 LTS (`glibc 2.35`, `GLIBCXX <= 3.4.30`)
- `aarch64`: Ubuntu 24.04 LTS (`glibc 2.39`, `GLIBCXX <= 3.4.32`, required by
  official Qt 6.8.3 `linux_gcc_arm64` binaries)

Rebuilding Qt, Boost, Ragel, Vectorscan, PCRE2, CRoaring, and uchardet in every
workflow run is slow. Instead, `.github/workflows/toolchain-images.yml`
prebuilds and pushes three images to GitHub Container Registry (GHCR), and
`.github/actions/setup-toolchain-image` pulls them on demand with an automatic
Buildx fallback.

```mermaid
flowchart TD
    subgraph Sources["Dockerfiles (packaging/appimage/)"]
        DF22["Dockerfile.ubuntu2204 (x86_64)"]
        DF24["Dockerfile.ubuntu2404 (aarch64)"]
        DFSA["Dockerfile.static-analysis (x86_64)"]
        DF22 --> DFSA
    end

    subgraph Publish["toolchain-images.yml"]
        GHCR["GHCR: ghcr.io/jatkeshave/qlogg-*"]
    end

    Sources -->|"push to master / schedule / dispatch"| Publish

    subgraph Resolve[".github/actions/setup-toolchain-image"]
        Check{"force-build == false and GHCR pull ok?"}
        Pull["docker pull + tag local image"]
        Fallback["Buildx local build (type=gha cache)"]
        Check -->|Yes| Pull
        Check -->|No| Fallback
    end

    GHCR --> Check
    Sources -.->|"PR edits Dockerfiles (force-build=true)"| Fallback

    Pull --> Consumers
    Fallback --> Consumers

    subgraph Consumers["Workflow Consumers"]
        C1["ci.yml: static-analysis & build-qt68"]
        C2["release.yml: build-appimage"]
    end
```

### GHCR toolchain image matrix

| Image tag | Dockerfile | Runner | Contents and role |
| --- | --- | --- | --- |
| `ghcr.io/jatkeshave/qlogg-ubuntu2204:x86_64` | [Dockerfile.ubuntu2204](../packaging/appimage/Dockerfile.ubuntu2204) | `ubuntu-24.04` | Ubuntu 22.04, `gcc-12`, `ccache`, CMake 3.30.5, Qt 6.8.3 LTS, Vectorscan (`-DFAT_RUNTIME=ON`), PCRE2, CRoaring, uchardet |
| `ghcr.io/jatkeshave/qlogg-ubuntu2404:aarch64` | [Dockerfile.ubuntu2404](../packaging/appimage/Dockerfile.ubuntu2404) | `ubuntu-24.04-arm` | Ubuntu 24.04, system `gcc`/`g++` (GCC 13), `ccache`, CMake 3.30.5, Qt 6.8.3 LTS, Vectorscan (NEON), PCRE2, CRoaring, uchardet |
| `ghcr.io/jatkeshave/qlogg-static-analysis:x86_64` | [Dockerfile.static-analysis](../packaging/appimage/Dockerfile.static-analysis) | `ubuntu-24.04` | Thin layer on `qlogg-ubuntu2204:x86_64` adding SHA-256-verified LLVM 18 `signed-by` keyring, `clang-tidy-18`, and `git` |

### Caching layers

| Layer | Cache mechanism | Key scope | Purpose |
| --- | --- | --- | --- |
| Toolchain images | GHCR registry + Buildx `type=gha` fallback | Per `distro` and `arch` | Eliminates rebuilding Qt 6.8.3 and native deps on every run |
| C/C++ object files | `actions/cache` (`.ccache` mounted into Docker) | `ccache-<distro>-<arch>-...` | Accelerates `ci-release`, ASan/UBSan, TSan, and coverage builds in `build-qt68` |
| Flatpak OSTree | `actions/cache` (`.flatpak-builder/cache`) | `flatpak-ostree-<arch>-<manifest-hash>` | Avoids recompiling `ragel`, `boost`, `vectorscan`, `CRoaring`, and `uchardet` inside Flatpak |
| `linuxdeploy` tools | `actions/cache` (`LINUXDEPLOY_CACHE_DIR`) | `linuxdeploy-<arch>-<hash of packaging/appimage/build-appimage.sh>` | Reuses SHA-256-verified `linuxdeploy` and `linuxdeploy-plugin-qt` binaries |
| Python lint venv | `actions/cache` (pip cache) | `.github/lint-requirements.txt` hash | Speeds up `reuse`, `cmakelang`, and `pyyaml` setup in `lint` |
| CodeQL deps | `actions/cache` + Qt action cache | `CRoaring 4.2.1` + `Qt 6.8.3` | Avoids rebuilding `CRoaring` on every CodeQL run |

## CD pipeline overview

`.github/workflows/release.yml` runs on `v*` tag pushes and manual
`workflow_dispatch` invocations (`tag`, `draft`, `dry_run`). By default,
`publish-release` creates a **draft** GitHub Release (`draft: true`) so a
maintainer can verify assets and attestations before publishing.

```mermaid
flowchart TD
    Start(["v* tag push or workflow_dispatch"]) --> Validate["validate-release-metadata (SemVer, 3-file sync, origin/master ancestry, AppStream/desktop)"]

    Validate --> AI64["build-appimage (x86_64)"]
    Validate --> AIArm["build-appimage (aarch64)"]
    Validate --> FP64["build-flatpak (x86_64)"]
    Validate --> FPArm["build-flatpak (aarch64)"]

    AI64 --> Publish["publish-release: SHA256SUMS + rich notes"]
    AIArm --> Publish
    FP64 --> Publish
    FPArm --> Publish

    Publish --> DryCheck{"dry_run == true?"}
    DryCheck -->|Yes| Summary["Write SHA256SUMS and notes to Step Summary (no release mutated)"]
    DryCheck -->|No| Attest["actions/attest-build-provenance (SLSA)"]
    Attest --> GHRel["Idempotent GitHub Release (--draft / --prerelease)"]
```

See [Release Process](RELEASING.md) for the version-sync contract, dry-run
commands, artifact verification, and failure recovery runbook.

## Supply-chain security model

QLogg enforces defense-in-depth across all GitHub Actions workflows:

- **Least-privilege tokens:** Every workflow sets top-level `permissions: {}`
  and grants only the minimum scope required per job (`contents: read` for
  builds; `contents: write`, `id-token: write`, `attestations: write` isolated
  to `publish-release`; `security-events: write` isolated to CodeQL `analyze`;
  `contents: write`, `pull-requests: write` isolated to
  `flatpak-ext-data-checker`).
- **No persisted Git credentials:** Every `actions/checkout` sets
  `persist-credentials: false`, preventing `GITHUB_TOKEN` from sitting in
  `.git/config` inside Docker-mounted workspaces.
- **Full commit SHA and digest pinning:** Every third-party and first-party
  GitHub Action is pinned to a full 40-character commit SHA (with version tag
  comments), and container actions such as `flatpak-external-data-checker` are
  pinned to immutable `@sha256:` digests. All actions run on Node 24-compatible
  major versions.
- **SHA-256 verification of downloaded binaries and keys:** `actionlint`,
  `CRoaring`, `linuxdeploy`, `linuxdeploy-plugin-qt`, source dependencies in
  `Dockerfile.ubuntu2204` / `Dockerfile.ubuntu2404`, and the LLVM 18 APT
  signing key (`signed-by=/etc/apt/keyrings/apt.llvm.org.asc`) are verified
  against pinned SHA-256 digests before use.
- **Script-injection defenses:** Untrusted or dynamic workflow values (tag
  names, `workflow_dispatch` inputs, git refs) are passed through `env:` blocks
  rather than interpolated directly into `run:` shell commands.
- **Pinned Python linters:** `lint` installs `reuse`, `cmakelang`, and `pyyaml`
  from `.github/lint-requirements.txt` instead of floating PyPI versions.
- **Artifact integrity and SLSA provenance:** `publish-release` generates
  `SHA256SUMS` and attaches signed SLSA build provenance attestations via
  `actions/attest-build-provenance` to every `.AppImage`, `.flatpak`, and
  `SHA256SUMS` file.
- **Immutable release tags and draft review:** The `v*` tag-protection ruleset
  blocks tag deletion and force-pushes; stable releases verify `origin/master`
  ancestry and default to `--draft` until verified.

## Running checks locally

### Fast native scripts and pre-commit

Run the full local hook suite before opening a pull request (see
[CONTRIBUTING.md](../CONTRIBUTING.md#pre-commit-setup) for tool installation):

```sh
pre-commit run --all-files
```

Individual checks mirror CI directly:

```sh
./scripts/check-clang-format.sh
./scripts/check-qmlformat.sh
QLOGG_JOBS="$(nproc)" ./scripts/check-static-analysis.sh --all
./scripts/check-build-and-test.sh
reuse lint
shellcheck -S warning scripts/*.sh packaging/appimage/build-appimage.sh
actionlint .github/workflows/*.yml
appstreamcli validate --no-net packaging/linux/io.github.jatkeshave.QLogg.metainfo.xml
```

### Container parity (Ubuntu 22.04 / 24.04 toolchain)

To reproduce the exact CI Qt 6.8.3 environment or build an AppImage locally:

```sh
# Pull the prebuilt GHCR image (or build locally from packaging/appimage/)
docker pull ghcr.io/jatkeshave/qlogg-ubuntu2204:x86_64
docker tag ghcr.io/jatkeshave/qlogg-ubuntu2204:x86_64 qlogg-ubuntu2204:x86_64

# Run release build + tests inside the CI container
docker run --rm -v "$PWD:/workspace" -w /workspace qlogg-ubuntu2204:x86_64 \
    bash -euo pipefail -c 'cmake --preset ci-release && cmake --build --preset ci-release && ctest --preset ci-release --output-on-failure'

# Build and smoke-test the x86_64 AppImage locally
mkdir -p "$PWD/dist"
docker run --rm -e OUTPUT_DIR=/workspace/dist -v "$PWD:/workspace" -w /workspace \
    qlogg-ubuntu2204:x86_64 bash -euo pipefail -c './packaging/appimage/build-appimage.sh'
```

### Local workflow testing with `act`

`act` (`0.2.99+`) can parse workflows and dry-run lightweight jobs locally.
Pass `-P ubuntu-24.04=catthehacker/ubuntu:act-24.04` to skip the interactive
runner-image prompt:

```sh
# List all parsed workflows and jobs
act -l

# Dry-run the CI lint job (no containers started)
act -n -W .github/workflows/ci.yml -j lint \
    -P ubuntu-24.04=catthehacker/ubuntu:act-24.04

# Execute the CI lint job locally
act -W .github/workflows/ci.yml -j lint \
    -P ubuntu-24.04=catthehacker/ubuntu:act-24.04

# Dry-run release metadata validation with a synthetic tag event
printf '{"ref": "refs/tags/v0.1.0", "ref_name": "v0.1.0"}\n' > /tmp/qlogg-tag-event.json
act -n -W .github/workflows/release.yml -j validate-release-metadata \
    -e /tmp/qlogg-tag-event.json \
    -P ubuntu-24.04=catthehacker/ubuntu:act-24.04
```

#### Local `act` feasibility by job

| Workflow / Job | Local `act` feasibility | Recommended local alternative |
| --- | --- | --- |
| `ci.yml` / `changes`, `lint` | **Works locally** | Native `pre-commit` + `scripts/check-*.sh` + `actionlint` |
| `ci.yml` / `static-analysis` | **Heavy** (requires Docker-in-Docker and lacks `type=gha` cache) | `./scripts/check-static-analysis.sh --all` or `docker run` with `qlogg-static-analysis:x86_64` |
| `ci.yml` / `build-qt68` (`x86_64`) | **Heavy** (Docker-in-Docker) | `docker run` directly against `qlogg-ubuntu2204:x86_64` |
| `ci.yml` / `build-qt68` (`aarch64`) | **Impractical** (QEMU emulation is `10–30x` slower per ADR 0004) | Native GitHub `ubuntu-24.04-arm` runner |
| `ci.yml` & `release.yml` / Flatpak jobs | **Unsupported in `act`** (`flatpak-builder` / `bwrap` fails inside unprivileged containers per ADR 0004) | Run `flatpak-builder` directly on a Linux host |
| `codeql.yml` / `analyze` | **GitHub runner only** (requires CodeQL bundle and `security-events: write`) | Local `clang-tidy` + `cppcheck` |
| `flatpak-ext-data-checker.yml` | **Dry-run locally** (pass `--no-update` or read-only token) | Run `flatpak-external-data-checker` container directly |
| `release.yml` / `validate-release-metadata` | **Works locally** (with `-e` tag event JSON) | Run `appstreamcli` and `desktop-file-validate` directly |
| `release.yml` / `publish-release` | **GitHub runner only** (requires GitHub artifact backend and OIDC token for SLSA attestations) | Trigger `workflow_dispatch` with `dry_run=true` |

## Troubleshooting CI failures

| Symptom | Check first | Fix |
| --- | --- | --- |
| `lint` fails on formatting or CMake | Run `./scripts/check-clang-format.sh` or `cmake-lint` locally | Format changed files with `clang-format-18` / `cmake-format` |
| `lint` fails on `reuse lint` | Inspect missing SPDX headers in job log | Add `SPDX-FileCopyrightText` and `SPDX-License-Identifier` headers (or update `REUSE.toml` for non-Apache assets) |
| `lint` fails on `actionlint` | Run `actionlint .github/workflows/*.yml` | Fix invalid expression syntax, shellcheck warnings inside `run:`, or undeclared job outputs |
| `static-analysis` fails on `qmlformat` or `all_qmllint` | Run `./scripts/check-qmlformat.sh` and `cmake --build build/<preset> --target all_qmllint` | Reformat QML with Qt 6.8 `qmlformat` and fix Qt 6.8 API-ceiling violations |
| `build-qt68` fails on `gcovr` coverage gate | Check `src/core/` (`85%` line / `80%` branch) and `src/app/` (`75%` line) summary | Add unit/integration tests covering the new branches |
| `build-appimage` fails on `objdump -T` gate | Read offending `GLIBC_*` or `GLIBCXX_*` symbol and ELF path in log | Ensure the binary builds inside `Dockerfile.ubuntu2204` (`x86_64`) or `Dockerfile.ubuntu2404` (`aarch64`) and links no newer host symbols |
| `build-flatpak` fails `flatpak-builder-lint` | Inspect manifest vs `repo` lint error message | Fix AppStream metadata, sandbox finish-args, or module permissions in `packaging/flatpak/io.github.jatkeshave.QLogg.yml` |
| GHCR image pull fails in `setup-toolchain-image` | Check `toolchain-images.yml` status and GHCR package visibility | Action falls back to Buildx automatically; run `toolchain-images.yml` via `workflow_dispatch` to refresh GHCR |

## Maintenance automation

- **Dependabot (`.github/dependabot.yml`):** Opens weekly grouped pull requests
  for `github-actions` SHA updates and weekly Docker digest/tag updates in
  `/packaging/appimage`. Major version bumps on `ubuntu` are explicitly ignored
  so `Dockerfile.ubuntu2204` stays on Ubuntu 22.04 LTS (`glibc 2.35`).
- **Flatpak External Data Checker (`.github/workflows/flatpak-ext-data-checker.yml`):**
  Runs weekly on Monday at `06:00 UTC` using a digest-pinned container image to
  detect upstream source updates for bundled Flatpak dependencies.
- **Repository bootstrap (`scripts/setup-github-project.sh`):** Idempotently
  configures labels, milestones, project board, `Protect master` required
  status checks, and the `v*` tag-protection ruleset.

## Related docs

- [Release Process](RELEASING.md)
- [Development & Building from Source](DEVELOPMENT.md)
- [Profiling Guide](PROFILING.md)
- [Contributing & Pre-Commit Checks](../CONTRIBUTING.md)
- [Security Policy](../SECURITY.md)
- [ADR 0004: Qt 6.8 Ceiling, Dual Packaging & Portal Watch](adr/0004-qt68-ceiling-dual-packaging-and-portal-watch.md)
- [ADR 0005: CI/CD Architecture & Supply-Chain Hardening](adr/0005-ci-cd-architecture-and-supply-chain-hardening.md)

---

Last reviewed: 2026-12-26
