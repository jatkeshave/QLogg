<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Security Policy

## Supported Versions

| Version | Supported |
| :--- | :--- |
| `0.1.x` | Yes |

## Reporting a Vulnerability

Do **not** open public GitHub issues for security vulnerabilities.

Report suspected vulnerabilities privately through **GitHub Security Advisories**
on `jatkeshave/QLogg` (*Security* tab → *Report a vulnerability*). Include:

- QLogg version and package format (Flatpak or AppImage)
- `qlogg --diagnostics` output (redact personal paths if needed)
- Minimal reproduction steps or sanitized sample input
- Expected behavior, actual behavior, and impact

We acknowledge reports within 5 business days and coordinate a fix before public
disclosure.

## Security Model and Untrusted-Input Limits

### Read-Only File Contract and Sandbox Isolation

- QLogg opens external log files read-only (`O_RDONLY`) and never writes to
  source logs.
- QLogg makes zero outbound network requests. Flatpak enforces this at the OS
  sandbox level (no `--share=network`, no `--filesystem=host`). `Qt6::Network`
  handles only per-user local-socket IPC; TLS and bearer plugins are stripped.
- Single-instance IPC sockets bind with owner-only permissions inside the
  per-user runtime directory and reject messages larger than `1 MiB`.
- Rotated files reopen with `O_NONBLOCK` and verify `S_ISREG` via `fstat()`,
  preventing a FIFO or device node from blocking the watcher.

### Archive and `stdin` Decompression Limits (`$XDG_CACHE_HOME/qlogg/extracted/`)

- Free disk reserve: `>= 512 MiB` required.
- Uncompressed cap: `4 GiB` per entry **and** `4 GiB` total (including `qlogg -`
  `stdin` spooling).
- Header inspection cap: `1,024` entries per archive.
- Path traversal entries (`..` or leading `/`) and encrypted entries fail
  immediately.
- Compression ratios above `200:1` (after `16 MiB` output) display an
  informational `StatusBanner`.
- Default cache quota: `8 GiB` (configurable `8 / 16 / 32 GiB`). Per-extraction
  `.lock` files (`flock`) protect open tabs from eviction, and `.tmp` orphans
  receive a `60 s` grace period before cleanup.

### Regex Search Limits (ReDoS and W^X Mitigation)

- Single-line semantics; unescaped newline patterns are rejected.
- Vectorscan compiles with `-DFAT_RUNTIME=ON` on `x86_64` and sanitizes invalid
  UTF-8 blocks to `U+FFFD` before `HS_FLAG_UTF8` scanning.
- PCRE2 Stage 1 limits: `match_limit = 100000`, `depth_limit = 2500`,
  `heap_limit = 16 MiB`.
- PCRE2 Stage 2 interactive limits (visible spans and highlighters):
  `match_limit = 10000`, `depth_limit = 500`, `heap_limit = 4 MiB`.
- Lines exceeding these limits or `16 MiB` enter `excludedBuckets` and stay out
  of both positive and inverted (`NOT`) match sets.

### Scratchpad Payload Decoder Limits

- Decoders run off the UI thread with binary-safe buffers between stages.
- Chain limit: `16` stages (retaining only raw input and stage `k - 1`,
  `<= 32 MiB` working memory).
- Output cap: `16 MiB` per stage across all nine decoders (`1 MiB` rendered
  preview cap).
- JSON formatter (`StreamingJsonFormatter`): strict RFC 8259, `<= 512` nesting
  depth.
- XML formatter: `<= 512` nesting depth, `<= 256` attributes per element,
  `QXmlStreamReader::setEntityExpansionLimit(2)` (`2` `QChar`s per entity), and
  rejection of custom `DOCTYPE` and non-predefined entity references.

### Build and Release Supply-Chain Security

- **Hardened GitHub Actions:** All workflows set top-level `permissions: {}`
  with job-level least privilege, disable Git credential persistence
  (`persist-credentials: false`), bind dynamic inputs through `env:`, and pin
  every Action to a full 40-character commit SHA (and container actions to
  `@sha256:` digests).
- **Verified build inputs:** Downloaded build tools (`actionlint`, `CRoaring`,
  `linuxdeploy`, `linuxdeploy-plugin-qt`), Dockerfile source dependencies, and
  the LLVM 18 APT signing key (`signed-by=`) are verified against pinned
  SHA-256 digests. Continuous C/C++ analysis runs via CodeQL Action v4
  (`security-extended,security-and-quality`).
- **Release integrity and SLSA provenance:** Release workflows create draft
  releases (`--draft`) on protected `v*` tags, verify `origin/master` ancestry
  for stable releases, publish `SHA256SUMS`, and attach SLSA Build Provenance
  Attestations (`actions/attest-build-provenance`) to all `.AppImage`,
  `.flatpak`, and `SHA256SUMS` assets.

For workflow details and verification commands, see
[docs/CI_CD.md](docs/CI_CD.md#supply-chain-security-model) and
[docs/RELEASING.md](docs/RELEASING.md#verifying-downloaded-artifacts).
