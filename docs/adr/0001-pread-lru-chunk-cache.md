<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# ADR 0001: `pread()` I/O and Random-Access LRU Chunk Cache

- **Status:** Accepted
- **Date:** 2026-12-20
- **Author:** Keshav Jat (`jatkeshave`)
- **Related Spec:** [docs/designs/qlogg.md](../designs/qlogg.md) (Technical Plan §2, Alternative A)

## Context

QLogg must inspect and live-tail log files up to `4 GiB` while external services
continuously append, truncate in place (`copytruncate`), or rotate files by rename.
Files may also be opened through Flatpak Document Portal FUSE mounts
(`/run/user/$UID/doc/...`), where page-cache semantics differ from local NVMe and
reads can stall.

Using monolithic `mmap()` as the primary I/O engine creates three severe risks:

1. **Crash safety:** In-place truncation while a mapping is active delivers
   `SIGBUS` and terminates the process.
2. **Dynamic resizing:** Appends require `mremap()` synchronization across worker
   threads.
3. **Unbounded RSS / FUSE stalls:** Faulting pages across a `4 GiB` log pins
   arbitrary resident memory and degrades badly on FUSE mounts.

## Decision

QLogg uses stateless positional `pread()` I/O with two decoupled paths per tab:

1. **Random-access viewport & checkpoint cache (`PreadByteSource` + `ChunkCacheCoordinator`):**
   - Reads `256 KiB` aligned blocks via `pread()` outside the cache mutex using
     per-key in-flight load coalescing so cold-disk or FUSE misses never block hits
     on other tabs.
   - Default per-tab budget: `64 MiB` (user-selectable `64`, `128`, or `256 MiB`
     in Screen 4); global default ceiling: `512 MiB`.
   - Callers hold immutable `std::shared_ptr<const ChunkBuffer>` handles acquired
     under the cache mutex. Eviction checks `use_count() == 1` under the same
     mutex (no unlocked `weak_ptr` promotion) and evicts coldest unpinned chunks
     from background tabs first.
   - On `Appended`, only the trailing partial `256 KiB` chunk is invalidated.
   - On `Truncated` or `Rotated`, the tab cache clears and stale unlinked `fd`s
     close via refcounted `std::shared_ptr<const UniqueFd>` after active workers
     drain; tab close uses non-blocking detached teardown so stalled FUSE reads
     cannot freeze the UI thread.
   - On `Deleted`, a `StatusBanner` reports `"Source file was deleted or moved on disk"`.

2. **Dedicated sequential scan descriptor:**
   - Full-file indexing and regex search passes open at most **one** shared
     read-only `POSIX_FADV_SEQUENTIAL` scan `fd` per tab using concurrent
     stateless `pread()` into reusable `4 MiB` thread-local worker buffers.
   - Sequential scans bypass `ChunkCacheCoordinator` so scanning `4 GiB` never
     evicts hot viewport chunks or double-buffers the file in memory.

## Consequences

- **Positive:** In-place truncation returns clean EOF (`0` bytes) instead of
  `SIGBUS`; live appends require no remapping; process cache memory stays strictly
  bounded across multiple open tabs; background scans never thrash the viewport.
- **Negative:** Adds one kernel-to-user copy per uncached read compared to
  page-cache `mmap()` hits, mitigated by `256 KiB` random-access chunks and `4 MiB`
  sequential scan buffers.
