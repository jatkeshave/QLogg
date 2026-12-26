<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Release Process

This runbook covers how QLogg versions, validates, builds, attests, publishes,
and recovers releases on Linux (`x86_64` and `aarch64`).

For CI workflow internals, toolchain containers, and caching details, see
[CI/CD Architecture](CI_CD.md).

## Versioning and release channels

QLogg follows [Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html):

- **Stable releases:** `vX.Y.Z` (for example `v0.1.0`). The tagged commit must
  be an ancestor of `origin/master`.
- **Pre-releases:** `vX.Y.Z-<label>` (for example `v0.2.0-rc.1`,
  `v0.2.0-beta.1`). `release.yml` marks the resulting GitHub Release with
  `--prerelease` and skips the `origin/master` ancestry requirement so release
  candidates can be cut from a release branch.
- **Platform scope:** `v0.1.x` ships Linux `x86_64` and `aarch64` AppImages and
  single-file `.flatpak` bundles on GitHub Releases. macOS `.app`/`.dmg`
  packaging and Flathub submission are planned for `v0.2.0` (see
  [ROADMAP.md](../ROADMAP.md)).

## Release lifecycle

```mermaid
sequenceDiagram
    actor Maintainer
    participant Master as master Branch
    participant ReleaseWF as release.yml
    participant GH as GitHub Releases + Attestations

    Maintainer->>Master: Merge release-prep PR (3-file version bump)
    Master-->>Maintainer: CI Gate + CodeQL green
    Maintainer->>ReleaseWF: Optional workflow_dispatch (dry_run=true)
    ReleaseWF-->>Maintainer: Step Summary preview (SHA256SUMS + notes)
    Maintainer->>ReleaseWF: Push annotated tag vX.Y.Z
    ReleaseWF->>ReleaseWF: validate-release-metadata (read-only)
    par Multi-arch packaging and smoke tests
        ReleaseWF->>ReleaseWF: build-appimage (x86_64, aarch64)
        ReleaseWF->>ReleaseWF: build-flatpak (x86_64, aarch64)
    end
    ReleaseWF->>GH: Attest SLSA provenance (AppImages, Flatpaks, SHA256SUMS)
    ReleaseWF->>GH: Create or update Draft GitHub Release (--draft)
    Maintainer->>GH: Download, verify SHA256SUMS + attestation, smoke-test
    Maintainer->>GH: Promote Draft to Published Release
```

## Three-file version-sync contract

`validate-release-metadata` enforces read-only consistency across three tracked
files before any packaging job starts (and verifies `git status --porcelain`
stays empty):

| File | Required pattern | Compared against | Additional checks |
| --- | --- | --- | --- |
| `CMakeLists.txt` | `project(QLogg ... VERSION X.Y.Z ...)` | `core_version` (`X.Y.Z`, without prerelease suffix) | Must parse cleanly |
| `CHANGELOG.md` | `## [X.Y.Z] - YYYY-MM-DD` (or `## [X.Y.Z-rc.1] - YYYY-MM-DD`) | Full `version` | Section body extracted for GitHub Release notes |
| `packaging/linux/io.github.jatkeshave.QLogg.metainfo.xml` | `<release version="X.Y.Z" date="YYYY-MM-DD">` | Full `version` and `YYYY-MM-DD` date | `appstreamcli validate --no-net` + rendered `.desktop` `desktop-file-validate` |

For stable tags (non-dry-run, non-prerelease), `validate-release-metadata` also
checks that the tagged commit is an ancestor of `origin/master`.

## Dry-run validation before tagging

Run a full end-to-end packaging dry run from any branch before pushing a tag:

```sh
gh workflow run release.yml \
    -f draft=true \
    -f dry_run=true
```

You can also pass `-f tag=vX.Y.Z` to test an existing tag. When `tag` is left
empty with `dry_run=true`, `validate-release-metadata` derives the version from
`CMakeLists.txt`.

In dry-run mode, `release.yml` runs metadata validation, both AppImage builds,
both Flatpak builds, all smoke tests, and `SHA256SUMS` + release-notes
generation, then prints the preview to `$GITHUB_STEP_SUMMARY` and exits without
creating a GitHub Release or provenance attestations.

## Step-by-step release checklist

1. **Verify `master` health:** Confirm the latest `master` commit passes
   `CI Gate`, `Static checks and formatting`,
   `Static analysis (clang-tidy, cppcheck, qmllint, qmlformat)`, and
   `Analyze (c-cpp)`.
2. **Prepare the release PR (`release/X.Y.Z`):**
   - Update `VERSION X.Y.Z` in `CMakeLists.txt`.
   - Move items from `## [Unreleased]` to `## [X.Y.Z] - YYYY-MM-DD` in
     [CHANGELOG.md](../CHANGELOG.md).
   - Add `<release version="X.Y.Z" date="YYYY-MM-DD">` to
     `packaging/linux/io.github.jatkeshave.QLogg.metainfo.xml`.
   - Update [README.md](../README.md) or [ROADMAP.md](../ROADMAP.md) if platform
     support or installation commands changed.
3. **Run local checks:**
   ```sh
   pre-commit run --all-files
   appstreamcli validate --no-net packaging/linux/io.github.jatkeshave.QLogg.metainfo.xml
   ```
4. **Run an optional dry run** via `gh workflow run release.yml -f dry_run=true`
   on the release branch.
5. **Merge the release PR** into `master` and wait for `CI Gate` to go green.
6. **Create and push the annotated tag:**
   ```sh
   git checkout master
   git pull --ff-only origin master
   git tag -a vX.Y.Z -m "Release vX.Y.Z"
   git push origin vX.Y.Z
   ```
7. **Monitor the Release workflow:**
   ```sh
   gh run watch --exit-status
   ```
   On completion, `publish-release` attaches all 5 release assets, creates SLSA
   build provenance attestations, and leaves the GitHub Release in **Draft**
   state (`--draft`).
8. **Verify the draft release:**
   - Review the rendered release notes, inline `SHA256SUMS`, and compare link on
     GitHub.
   - Download the assets for your host architecture and verify checksums,
     attestations, and `--diagnostics` (commands below).
9. **Promote the draft to published:**
   ```sh
   gh release edit vX.Y.Z --draft=false
   ```
   (Or click **Publish release** in the GitHub Releases UI.)

## Published artifacts and automated gates

Each release attaches five files plus GitHub SLSA Build Provenance Attestations:

| Asset | Architecture | Runtime baseline | Pre-publish automated gates |
| --- | --- | --- | --- |
| `QLogg-<ver>-x86_64.AppImage` | `x86_64` | Ubuntu 22.04 (`glibc 2.35`, Qt 6.8.3 LTS) | `ldd` bundle isolation, TLS/bearer strip, legal notices check, `objdump -T` (`GLIBC <= 2.35`, `GLIBCXX <= 3.4.30`), offscreen `--diagnostics` |
| `QLogg-<ver>-aarch64.AppImage` | `aarch64` | Ubuntu 24.04 (`glibc 2.39`, Qt 6.8.3 LTS) | `ldd` bundle isolation, TLS/bearer strip, legal notices check, `objdump -T` (`GLIBC <= 2.39`, `GLIBCXX <= 3.4.32`), offscreen `--diagnostics` |
| `QLogg-<ver>-x86_64.flatpak` | `x86_64` | `org.kde.Platform//6.11` | `flatpak-builder-lint repo`, user install, offscreen `--diagnostics`, two-invocation `qlogg.sock` IPC check |
| `QLogg-<ver>-aarch64.flatpak` | `aarch64` | `org.kde.Platform//6.11` | `flatpak-builder-lint repo`, user install, offscreen `--diagnostics`, two-invocation `qlogg.sock` IPC check |
| `SHA256SUMS` | All | Plaintext SHA-256 manifest | Verified with `sha256sum -c SHA256SUMS` before upload |

> [!NOTE]
> `flatpak-builder-lint repo` currently excludes only the two pre-Flathub
> (`v0.2.0`) screenshot checks (`metainfo-missing-screenshots` and
> `appstream-screenshots-not-mirrored-in-ostree`) while gating on all other
> repository lint errors.

### Verifying downloaded artifacts

Verify checksums with `sha256sum`:

```sh
sha256sum -c --ignore-missing SHA256SUMS
```

Verify SLSA build provenance attestations with the GitHub CLI (`gh >= 2.49`):

```sh
gh attestation verify QLogg-<version>-x86_64.AppImage --repo jatkeshave/QLogg
gh attestation verify QLogg-<version>-x86_64.flatpak --repo jatkeshave/QLogg
gh attestation verify SHA256SUMS --repo jatkeshave/QLogg
```

## Failed release recovery and rollback runbook

> [!WARNING]
> Never delete or force-move a `v*` tag whose release was already published
> publicly. Doing so breaks downstream `SHA256SUMS`, package caches, and SLSA
> provenance subjects. The `v*` tag-protection ruleset blocks destructive tag
> edits by default.

### Scenario A: `validate-release-metadata` fails

- **Impact:** Zero artifacts built and no GitHub Release created.
- **Cause:** Version mismatch across `CMakeLists.txt`, `CHANGELOG.md`, or
  `metainfo.xml`, invalid AppStream/desktop metadata, or tagging a commit not
  on `origin/master`.
- **Recovery:** Merge a fix PR to `master` and tag the next patch version
  `vX.Y.(Z+1)`.

### Scenario B: One architecture build fails

- **Impact:** `publish-release` does not run (`needs:` requires all `build-appimage`
  and `build-flatpak` matrix legs to succeed), so no partial release exists.
- **Recovery:**
  - *Transient runner/network failure:* Rerun only the failed jobs:
    ```sh
    gh run rerun <run-id> --failed
    ```
  - *Code or packaging bug:* Fix on `master`, bump to `vX.Y.(Z+1)`, and tag a
    new release.

### Scenario C: `publish-release` fails after builds succeed

- **Impact:** Artifacts passed all smoke tests, but release creation or asset
  upload failed (for example due to a transient GitHub API error).
- **Recovery:** `publish-release` is idempotent for draft releases—it checks
  `gh release view "${TAG_NAME}"` and updates an existing draft with
  `gh release edit` and `gh release upload --clobber`. Rerun the failed job or
  re-trigger `workflow_dispatch`:
  ```sh
  gh run rerun <run-id> --failed
  # Or re-run cleanly for the tag as a draft:
  gh workflow run release.yml -f tag=vX.Y.Z -f draft=true -f dry_run=false
  ```

### Scenario D: Defect discovered after public promotion

- **Impact:** Users may already have downloaded the binaries and verified their
  checksums.
- **Recovery:**
  1. Do **not** overwrite assets or delete the tag.
  2. Edit the affected GitHub Release notes to prepend a `> [!WARNING]` notice
     describing the issue and pointing to the upcoming fix.
  3. Merge the fix to `master` and ship a hotfix patch release `vX.Y.(Z+1)`
     following the normal checklist.

## Related docs

- [CI/CD Architecture](CI_CD.md)
- [Changelog](../CHANGELOG.md)
- [Roadmap](../ROADMAP.md)
- [Security Policy](../SECURITY.md)
- [ADR 0004: Qt 6.8 Ceiling, Dual Packaging & Portal Watch](adr/0004-qt68-ceiling-dual-packaging-and-portal-watch.md)
- [ADR 0005: CI/CD Architecture & Supply-Chain Hardening](adr/0005-ci-cd-architecture-and-supply-chain-hardening.md)

---

Last reviewed: 2026-12-26
