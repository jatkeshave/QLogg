<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# QLogg — Material 3 Design System Reference

Offline design token and layout reference for the `QLogg — Material 3` design
system. Optional online visual reference: Google Stitch project
`16577388378866819737` (`QLogg — Material 3 Design System`).

> **Platform Constraint (Qt 6.8 API Ceiling):** All QML implementations under
> `qlogg_ui` bind these tokens through the `DesignTokens` singleton and strictly
> avoid Qt 6.9–6.12-only modules (such as `QtCanvasPainter` and `QtCanvas2D`).

## Color Tokens

| Token Group | Light Theme | Dark Theme |
| :--- | :--- | :--- |
| Surface / Canvas | `#F8F9FF` | `#031427` |
| Surface Container Lowest | `#FFFFFF` | `#000F21` |
| Surface Container Low | `#EFF4FF` | `#0B1C30` |
| Surface Container Base | `#E5EEFF` | `#102034` |
| Surface Container High | `#DCE9FF` | `#1B2B3F` |
| Surface Container Highest | `#D3E4FE` | `#26364A` |
| Surface Variant | `#FFDAD6` | `#5B403D` |
| Primary / On-Primary | `#93000B` / `#FFFFFF` | `#FFB4AB` / `#690005` |
| Primary Container / On-Primary Container | `#B91C1C` / `#FFCDC7` | `#B91C1C` / `#FFCDC7` |
| Secondary / On-Secondary | `#006399` / `#FFFFFF` | `#94CCFF` / `#003352` |
| Secondary Container / On-Secondary Container | `#7BC2FF` / `#004F7B` | `#0168A0` / `#C9E3FF` |
| Error Container / On-Error Container | `#FFDAD6` / `#93000A` | `#93000A` / `#FFDAD6` |
| Success Container / On-Success Container | `#DCFCE7` / `#14532D` | `#052E16` / `#86EFAC` |
| Text Primary / Secondary | `#0B1C30` / `#5B403D` | `#D3E4FE` / `#9FB3CC` |
| Outline / Hairline Divider | `#D6C2BF` | `#2A3E58` |
| Severity `ERROR` | `#B91C1C` | `#FCA5A5` |
| Severity `WARN` | `#B45309` | `#FCD34D` |
| Severity `INFO` | `#0369A1` | `#7DD3FC` |
| Severity `DEBUG` | `#6B7280` | `#94A3B8` |
| Search Match Highlight (Bg / Fg) | `#FEF08A` / `#422006` | `#854D0E` / `#FEF9C3` |
| `StatusBanner` Info (Bg / Fg) | `#E0F2FE` / `#0C4A6E` | `#082F49` / `#BAE6FD` |
| `StatusBanner` Warn (Bg / Fg) | `#FEF3C7` / `#78350F` | `#451A03` / `#FDE68A` |
| `StatusBanner` Error (Bg / Fg) | `#FEE2E2` / `#7F1D1D` | `#450A0A` / `#FECACA` |
| `NavigationRail` `LIVE` Badge (Bg / Fg) | `#15803D` / `#FFFFFF` | `#4ADE80` / `#052E16` |

## Theme-Invariant Tokens

- **Fonts (OFL-1.1 bundled):**
  - Display / Headers: `Space Grotesk`
  - UI Chrome: `Inter`
  - Logs / Code: `JetBrains Mono` + system CJK fallback
- **Typography Scale (Size / Line-Height / Weight):**
  - `Display`: `24/32 px` SemiBold (`600`)
  - `Headline`: `18/24 px` SemiBold (`600`)
  - `Title`: `15/20 px` SemiBold (`600`)
  - `Body`: `13/18 px` Regular (`400`)
  - `Label`: `12/16 px` Medium (`500`)
  - `Mono`: `13/20 px` Regular (`400`)
- **Spacing Scale:** `4 / 8 / 12 / 16 / 20 / 24 / 32 px` (`space4`..`space32`)
- **Border Radii:** `6 / 12 / 20 / 24 / 9999 px`
- **Motion Durations:** `100 / 150 / 200 ms`
- **Shell Layout Metrics:**
  - `NavigationRail`: **`64 px`** wide (vertical icon rail + `LIVE` badge)
  - `StatusBar`: **`28 px`** tall (bottom bar with active search engine badge, encoding override, and cursor/line stats)
  - `MatchOverviewBarItem`: **`24 px`** wide (right-edge match density & bookmark strip)

## Five Screens (`docs/design/screens/`)

1. [MainLogViewer.html](screens/MainLogViewer.html) — File tabs with path readout, toolbar (`Open`, `Follow tail`, `Bookmarks`, `Highlighter`, `Encoding`), non-blocking `StatusBanner`, upper `LogViewportItem` + `24 px` `MatchOverviewBarItem`, regex search bar (`.*`, `Aa`, `!`, `OR`), lower `Search results` `LogViewportItem` (`Send to Scratchpad`, `Export matches`), `28 px` status bar.
2. [HighlightersConfig.html](screens/HighlightersConfig.html) — `280 px` rule-sets sidebar (`<= 16` sets, `<= 16` rules/set, `<= 512 B`/pattern), ordered `WholeLine`/`MatchSpan` regex rule table with `#RRGGBB` color swatches, 4-line live preview, JSON import/export (`<= 1 MiB` cap).
3. [ScratchpadDecoder.html](screens/ScratchpadDecoder.html) — 50/50 `Raw input` / `Formatted output` split layout with chained decoder pipeline bar (`<= 16` stages, all 9 decoders: JSON, XML, Base64, URL, Hex/UTF-8, JWT, HTML entities, Unix timestamps, gzip/zlib), uniform `16 MiB` stage cap, `1 MiB` rendered preview cap with `Copy full`, `Save to file`, `Open as tab`.
4. [PreferencesSettings.html](screens/PreferencesSettings.html) — `260 px` six-category navigation (`Engine & Performance`, `View & Typography`, `Encoding & Tail`, `Archives & Cache`, `Keyboard Shortcuts`, `About & Licenses`) incorporating all **four Stitch reconciliations**:
   1. Per-tab (`64 / 128 / 256 MiB`) and global (`512 MiB` default) `pread()` chunk-cache selectors replacing `mmap` toggles.
   2. `$XDG_CACHE_HOME/qlogg/extracted/` replacing `/tmp/qlogg-archive-cache`.
   3. `Apache-2.0` and `io.github.jatkeshave.QLogg` (Qt 6, Vectorscan, `libpcre2-8`, `CRoaring`, `libarchive`, `uchardet`, `zlib`, `zstd`, `liblzma`, `libbz2`, bundled fonts in `THIRD_PARTY_NOTICES.md`) replacing GPLv3 and placeholder URLs.
   4. `config.json` (`schemaVersion: 1`) plus a **Diagnostics** card (`Copy diagnostics report`) under `About & Licenses`.
5. [PredefinedFilters.html](screens/PredefinedFilters.html) — Searchable 3-column predefined regex filter cards (`Combine OR`, `Apply filter`), pinned favorites, and staged archives (`meta.json` names under `$XDG_CACHE_HOME/qlogg/extracted/`) with cache usage readout.
