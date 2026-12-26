<!-- SPDX-FileCopyrightText: 2026 Keshav Jat -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# ADR 0004: Qt 6.8 API Ceiling, Dual Packaging, and Portal-Aware File Watching

- **Status:** Accepted
- **Date:** 2026-12-20
- **Author:** Keshav Jat (`jatkeshave`)
- **Area:** Packaging, Qt API Ceiling & File Watching

## Context

QLogg must run across Ubuntu 22.04 LTS (`glibc 2.35`) and newer Linux desktops on
both `x86_64` and `aarch64`, shipping as both Flatpak and AppImage:

- Flathub's active KDE runtime is `org.kde.Platform//6.11` (`org.kde.Platform//6.8`
  is absent).
- Bundling Qt 6.12.1 LTS inside the AppImage would raise the host `glibc` floor
  to `>= 2.39`, breaking Ubuntu 22.04 LTS.
- Flatpak sandboxes provide single-file Document Portal mounts
  (`/run/user/$UID/doc/...`), hiding parent directories and degrading `inotify`,
  which silently breaks rename-based log rotation (`tail -F`).
- Running `aarch64` builds under local QEMU emulation is `10–30×` slower and
  `flatpak-builder` (`bwrap`) fails inside unprivileged Docker/`act` containers.

## Decision

1. **Qt 6.8 API ceiling & dual-packaging matrix:**
   - Source code strictly targets the **Qt 6.8 API ceiling** (excluding Qt
     6.9–6.12-only modules such as `QtCanvasPainter` and `QtCanvas2D`) and enforces
     a GPLv3-only Qt module denylist in CMake.
   - **AppImage:** Built on Ubuntu 22.04 LTS (`glibc 2.35`, `x86_64` via
     `packaging/appimage/Dockerfile.ubuntu2204`) and Ubuntu 24.04 LTS
     (`glibc 2.39`, `aarch64` via `packaging/appimage/Dockerfile.ubuntu2404`),
     because official Qt 6.8.3 `linux_gcc_arm64` binaries require `GLIBC_2.38`
     and `GLIBCXX_3.4.32`. Both bundle **Qt 6.8.3 LTS** and `uchardet v0.0.8`
     dynamically for LGPLv3 §4(d)(1) replacement via `--appimage-extract` /
     `AppRun`, gated by `objdump -T` (`x86_64`: `GLIBC <= 2.35`,
     `GLIBCXX <= 3.4.30`; `aarch64`: `GLIBC <= 2.39`, `GLIBCXX <= 3.4.32`).
   - **Flatpak:** Built against `org.kde.Platform//6.11` / `org.kde.Sdk//6.11`
     with portal-only permissions (no `--filesystem=host`, no `--share=network`).
   - **Multi-arch CI:** Uses native GitHub Actions `ubuntu-24.04` (`x86_64`) and
     `ubuntu-24.04-arm` (`aarch64`) runners on every PR, reusing
     `Dockerfile.ubuntu2204` (`x86_64`) and `Dockerfile.ubuntu2404` (`aarch64`)
     alongside `org.kde.Sdk//6.11`.

2. **Sandbox-scoped single-instance IPC:**
   - Binds a user-only `QLocalServer` (`UserAccessOption`, max `1 MiB` framed
     JSON) at `$XDG_RUNTIME_DIR/app/io.github.jatkeshave.QLogg/qlogg.sock` inside
     Flatpak (`/.flatpak-info` present) and `RuntimeLocation + "/qlogg.sock"` on
     host/AppImage.
   - `.desktop.in` renders `Exec=qlogg %F` for both host/AppImage and Flatpak;
     Flatpak's exporter rewrites `%F` to `--file-forwarding ... @@ %F @@`
     automatically at export time.

3. **Dual file-watch strategy & folder-portal escalation:**
   - Detects portal mounts via `/run/user/*/doc/*` and `/run/flatpak/doc/*`
     prefixes verified with `statfs()` `FUSE_SUPER_MAGIC`.
   - Direct host paths use `inotify` on both file and parent directory (tracking
     `(st_dev, st_ino)` across appends, `copytruncate`, and rotation), falling
     back to `250 ms` polling on `EMFILE`/`ENOSPC`.
   - Portal FUSE mounts switch to bounded metadata polling (`250 ms` default;
     configurable `100 / 250 / 1000 ms`), show a non-blocking `StatusBanner`, and
     offer one-click folder-portal escalation (`FolderDialog`). After explicit
     confirmation of `<folder>/<basename>`, `LogTabController` holds an
     `O_RDONLY | O_DIRECTORY | O_CLOEXEC` `dirfd`, checks `fstatat()`, re-anchors
     the `(st_dev, st_ino)` baseline, and reopens rotated inodes via
     `openat(..., O_RDONLY | O_CLOEXEC | O_NONBLOCK)` + `fstat()` verifying
     `S_ISREG`.

## Consequences

- **Positive:** One codebase ships to both Ubuntu 22.04+ AppImage and Flathub
  Flatpak without sacrificing sandbox isolation or silent log-rotation safety;
  native `aarch64` CI catches architecture issues quickly on every PR.
- **Negative:** Requires keeping QML/C++ code free of Qt 6.9+ APIs and testing
  every PR against two Qt minor versions (6.8.3 and 6.11).
