<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Security Policy

## Supported Versions

| Version | Supported |
| :--- | :--- |
| `0.1.x` (pre-release / development) | Yes |

## Reporting a Vulnerability

Please **do not** open public GitHub issues for security vulnerabilities.

Instead, report suspected vulnerabilities privately via **GitHub Security
Advisories** for `jatkeshave/QLogg` (under the repository *Security* tab →
*Report a vulnerability*). Include:

- QLogg version and package format (Flatpak or AppImage)
- Output of `qlogg --diagnostics` (redact personal paths if needed)
- Minimal reproduction steps or sanitized sample input
- Expected vs. actual behavior and potential impact

We aim to acknowledge reports within 5 business days and coordinate a fix before
public disclosure.

## Security Model & Untrusted-Input Limits

### Read-Only File Contract & Sandbox Isolation

- QLogg opens external log files strictly read-only (`O_RDONLY`) and never modifies
  source logs in place.
- QLogg makes **no** outbound network requests. In Flatpak builds this is enforced
  by the OS sandbox (no `--share=network`, no `--filesystem=host`). `Qt6::Network`
  is used solely for per-user local-socket IPC with TLS/bearer plugins excluded.
- Single-instance IPC sockets bind with owner-only permissions inside the per-user
  runtime directory and reject messages larger than `1 MiB`.
- Rotated files are reopened with `O_NONBLOCK` followed by `fstat()` verifying
  `S_ISREG` so replacement with a FIFO or device node cannot block the watcher.

### Archive & `stdin` Decompression Limits (`$XDG_CACHE_HOME/qlogg/extracted/`)

- Free disk reserve: `>= 512 MiB` required at all times.
- Hard uncompressed cap: `4 GiB` per entry **and** `4 GiB` total (including
  `qlogg -` `stdin` spooling).
- Header inspection cap: `1,024` entries per archive.
- Path traversal entries (`..` or leading `/`) and encrypted entries are rejected.
- Compression ratios exceeding `200:1` (after `16 MiB` output) trigger an
  informational `StatusBanner`.
- Default cache quota: `8 GiB` (configurable `8 / 16 / 32 GiB`), with per-extraction
  `.lock` files (`flock`) protecting open tabs from eviction and a `60 s` grace
  period for `.tmp` orphan cleanup.

### Regex Search Limits (ReDoS & W^X Mitigation)

- Single-line v1 semantics; unescaped newline patterns are rejected.
- Vectorscan compiles with `-DFAT_RUNTIME=ON` (runtime dispatch) and sanitizes
  invalid UTF-8 blocks to `U+FFFD` prior to `HS_FLAG_UTF8` scanning.
- PCRE2 Stage 1 limits: `match_limit = 100000`, `depth_limit = 2500`,
  `heap_limit = 16 MiB`.
- PCRE2 Stage 2 interactive limits (visible spans & highlighters):
  `match_limit = 10000`, `depth_limit = 500`, `heap_limit = 4 MiB`.
- Lines exceeding limits or `16 MiB` are recorded in `excludedBuckets` (excluded
  from both positive and inverted `NOT` match sets).

### Scratchpad Payload Decoder Limits

- Executed off the UI thread with binary-safe buffers between stages.
- Maximum `16` chained stages (retaining only raw input plus stage `k - 1`,
  `<= 32 MiB` working memory).
- Uniform `16 MiB` per-stage output cap across all nine decoders (`1 MiB` rendered
  preview cap).
- JSON formatter (`StreamingJsonFormatter`): RFC 8259 strict, `<= 512` nesting depth.
- XML formatter: `<= 512` nesting depth, `<= 256` attributes/element,
  `QXmlStreamReader::setEntityExpansionLimit(2)` (`2` `QChar`s per entity), and
  rejection of custom `DOCTYPE`/non-predefined entity references.
