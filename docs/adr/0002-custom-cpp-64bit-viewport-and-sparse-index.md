<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# ADR 0002: Custom C++ 64-Bit Viewport and Two-Tier Sparse Line Index

- **Status:** Accepted
- **Date:** 2026-12-20
- **Author:** Keshav Jat (`jatkeshave`)
- **Related Spec:** [docs/designs/qlogg.md](../designs/qlogg.md) (Technical Plan §3, §5.1; Alternatives C & D)

## Context

On `4 GiB` logs, line counts reach `~43M` lines (`~100 B`/line average), `~100M`
lines (`~43 B`/line), and up to `~215M` lines (`~20 B`/line short-line stress).
Standard Qt Quick views and dense line-offset tables fail at these scales:

- Qt SceneGraph uses 32-bit `float` coordinates (`24-bit` mantissa ≈ `16.78M px`),
  breaking item placement past `~838K` lines at `20 px` row height.
- `QAbstractItemModel::rowCount()` uses signed 32-bit `int`.
- Cross-delegate drag selection fails across recycled QML `ListView` delegates.
- A dense per-line `uint64_t` byte-offset table consumes `~328 MiB` at `43M`
  lines, `~763 MiB` at `100M` lines, and `~1.60 GiB` at `215M` lines per tab —
  exceeding the G3 `350 MiB` single-tab `VmRSS` budget before caches load.
- Multi-megabyte single-line JSON dumps stall text layout and GPU texture uploads.

## Decision

1. **Custom C++ 64-bit viewport (`LogViewportItem` & `MatchOverviewBarItem`):**
   - Tracks scroll position as 64-bit `int64_t topLine`, `int32_t topSubRow` (for
     soft-wrapped lines), sub-line pixel offset, and `leftColumn`.
   - Starts on `QQuickPaintedItem` using direct visible-row `QPainter` rendering
     with decoupled QML child overlays for selection, cursor, and gutter markers
     so dynamic pointer/cursor updates do not re-upload text textures.
   - **Renderer gate (Phase 1 `bench_4gb_log --scroll-bench`):** Measures 300
     scripted scroll frames at `1920x1080` (`1×` DPR) and `3840x2160` (`2×` DPR).
     Adds a scroll-blit cache only if `12.0 ms < p95 <= 16.6 ms`; upgrades to
     `QQuickItem::updatePaintNode()` if `p95 > 16.6 ms` or `p99 > 22.0 ms`.
   - Implements horizontal column windowing, CJK double-width accounting,
     `<= 16 KiB` soft-wrap cutoff, `8 MiB` copy confirmation / `32 MiB` copy
     ceiling, and `QAccessibleInterface` read-only text exposure.

2. **Two-tier sparse checkpoint index & segmented snapshots:**
   - **Tier 1:** One `8-byte` byte-offset checkpoint every `64` lines stored in
     segmented immutable pages (`~5.13 MiB` at `43M` lines, `~11.92 MiB` at `100M`
     lines, `~25.6 MiB` at `215M` lines), avoiding full-array copies during
     `15–30 Hz` live tail publishes.
   - **Giant-line auxiliary offsets:** Lines `> 256 KiB` record sparse intra-line
     offsets every `64 KiB` (immutable `std::shared_ptr<const ...>` snapshot map),
     aligned to the active framing class (UTF-8 lead byte, UTF-16 non-low-surrogate
     `2`-byte, UTF-32 `4`-byte, raw `1`-byte; omitted for stateful CJK encodings
     `ShiftJis`, `Gb18030`, `EucKr`).
   - **Tier 2 (`ViewportRowCache`):** Per-pane cache holding up to `256` decoded
     rows **and** `<= 8 MiB` decoded bytes; evicted when a tab moves to background;
     computes `utf8ToRawOffsetMap` lazily only for rows with active spans or
     pointer selection.
   - Four distinct line-length thresholds: `16 KiB` (soft-wrap cutoff), `64 KiB`
     (giant-line seek stride), `256 KiB` (Stage 2 full-line span window), and
     `16 MiB` (Stage 1 searchable-line cap).

3. **Dual monotonic snapshot counters:**
   - `ContentGeneration` increments only on truncation, rotation, and encoding
     override (cancelling workers and discarding prior `MatchSet` state).
   - `SnapshotEpoch` increments on initial index progress and live `Appended`
     batches (preserving valid `MatchSet` buckets so tailing scans only newly
     completed trailing lines).

## Consequences

- **Positive:** Eliminates 32-bit coordinate and row limits; keeps index memory
  64× smaller than dense tables; supports smooth scrolling and multi-line selection
  over multi-gigabyte logs and giant lines.
- **Negative:** Requires custom C++ painting, hit-testing, accessibility, and
  within-64-line delimiter scanning on random seeks (bounded to a few KiB per
  visible viewport seek).
