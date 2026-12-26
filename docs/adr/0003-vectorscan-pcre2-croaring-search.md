<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# ADR 0003: Two-Stage Vectorscan / `libpcre2-8` Search and `CRoaring` Match Sets

- **Status:** Accepted
- **Date:** 2026-12-20
- **Author:** Keshav Jat (`jatkeshave`)
- **Related Spec:** [docs/designs/qlogg.md](../designs/qlogg.md) (Technical Plan §4; Alternatives E, F, I)

## Context

Full-file regex search on `4 GiB` warm-page-cache logs must finish in under
`1000 ms` on 8-core workstations without causing 2× UTF-16 memory traffic,
cross-line misattribution, ReDoS worker stalls, or bloated match storage across
multiple open tabs.

- Qt's `QRegularExpression` wraps 16-bit `libpcre2-16` over UTF-16 `QString`,
  causing ~2× buffer expansion (`~8 GiB` traffic per `4 GiB` ASCII-heavy UTF-8
  scan).
- A pure `libpcre2-8`-only engine sacrifices SIMD alternation throughput.
- A dense two-level `64K`-line bitset allocates `8 KiB` per touched window even
  for a single scattered hit (`~5.13–11.92 MiB`/tab; `~82–191 MiB` across 16 tabs).

## Decision

1. **Two-stage single-line search architecture:**
   - v1 search is strictly single-line: unescaped `\n`/`\r`, `\x0a`, `\x0d`,
     `\u000a`, `\u000d`, `[\n]`, `\Q\n\E`, and raw `\n`/`\r` literals return
     `ErrorCode::InvalidRegex`.
   - **Stage 1 (bulk parallel line discovery):** Partitions indexed data into
     checkpoint-aligned `4 MiB` slices across the shared worker pool
     (`clamp(hw_concurrency - 2, 1, 12)` auto; max `16` user-configured) using
     reusable `4 MiB` thread-local buffers.
     - Single lines sized `4 MiB < len <= 16 MiB` use a transient per-line buffer
       evaluated by `Pcre2SearchBackend`.
     - Lines `> 16 MiB` (`kMaxSearchableLineBytes`) are skipped without copying,
       recorded in `excludedBuckets`, and counted in `oversizedSkippedCount`.
   - **Primary SIMD path (Vectorscan `5.4.11`):**
     - Regex mode: `HS_MODE_BLOCK | HS_FLAG_MULTILINE | HS_FLAG_UTF8 | HS_FLAG_UCP`
       (never `HS_FLAG_SINGLEMATCH`; optional `HS_FLAG_CASELESS`).
     - Literal mode (`!isRegex`): `hs_compile_lit()` with only `{0}` or
       `{HS_FLAG_CASELESS}`.
     - Stop-and-resume callback: on each match, records the line via monotonic
       `\n` cursor, returns `HS_SCAN_TERMINATED`, and resumes after that line's
       `\n` so callbacks scale as `O(matching lines)`.
     - Invalid UTF-8 blocks are copied to a thread-local buffer with invalid bytes
       replaced by `U+FFFD` before scanning; valid UTF-8 scans zero-copy.
     - Cross-line patterns (`\s`, `\W`, `\D`, `[^...]`, `\p{Space}`/`\p{Zl}`/`\p{Zp}`,
       `(?s)`), empty-matching patterns (`a*`, `^$`, `foo|`), and unescaped
       `$`/`\z`/`\Z` on `CrLf`/`Mixed` files route to `Pcre2SearchBackend`.
     - Built with `-DFAT_RUNTIME=ON` on `x86_64` (falling back to `libpcre2-8` on
       pre-SSE4.2 CPUs) and baseline ARMv8-A NEON on `aarch64`.
   - **Fallback / syntax / W^X path (`libpcre2-8`):**
     - Uses `pcre2_set_newline(compileCtx, PCRE2_NEWLINE_LF)` (omitting
       `PCRE2_UCP` when `PCRE2_LITERAL` is set) plus single trailing-`\r` strip.
     - Falls back from JIT to `pcre2_match()` interpreter if SELinux/W^X denies
       executable mappings (`PCRE2_ERROR_NOMEMORY` / `PCRE2_ERROR_JIT_BADOPTION`).
     - Enforces Stage 1 limits (`match_limit = 100000`, `depth_limit = 2500`,
       `heap_limit = 16 MiB`) and Stage 2 interactive limits (`match_limit = 10000`,
       `depth_limit = 500`, `heap_limit = 4 MiB`).
     - Limit-exceeded lines go into `excludedBuckets` (excluded from **both**
       positive and inverted `NOT` results) with status-bar warnings.
     - Status bar always shows the active engine badge (`Vectorscan SIMD`,
       `PCRE2-JIT (SIMD disabled)`, `PCRE2-JIT (syntax fallback)`, or
       `PCRE2-Interp (JIT blocked)`).
   - **Stage 2 (visible-line spans):** Evaluates `libpcre2-8` spans and
     `HighlighterEngine` spans solely for the `~50–100` visible rows (full-line
     up to `256 KiB`; visible-window fallback above `256 KiB`).

2. **Segmented `CRoaring` `MatchSet` (`65,536`-line buckets):**
   - Stores disjoint `buckets` (positive hits) and `excludedBuckets` (limit-exceeded
     and `> 16 MiB` skipped lines) with `nullptr` for empty buckets.
   - Maintains `(B + 1)`-element exclusive cumulative prefix-count arrays
     (`matchPrefixCounts`, `excludedPrefixCounts`) and contiguous-watermark
     `scannedLineCount`.
   - Positive lookup: binary-search `matchPrefixCounts` + `roaring_bitmap_select`.
   - Inverted (`NOT`) lookup: binary-search
     `nonMatchPrefix(b) = (b * 65536) - matchPrefixCounts[b] - excludedPrefixCounts[b]`
     and resolve via 16-step binary search over
     `(offset + 1) - roaring_bitmap_rank(buckets[b], offset) - roaring_bitmap_rank(excludedBuckets[b], offset)`.

## Consequences

- **Positive:** Zero-copy 8-bit UTF-8 scanning with SIMD alternation throughput;
  consistent single-line semantics between Vectorscan and PCRE2; compact sparse
  match storage (`~25–60 KiB`/tab for `<= 1,000` scattered hits) with bounded
  dense worst case (`~5.13 MiB`/tab at `43M` lines); exact `NOT` semantics that
  never emit indeterminate or oversized lines as false matches.
- **Negative:** Requires Vectorscan, Ragel, and header-only Boost at build time
  and ongoing differential parity testing (`tst_vectorscan_parity`).
