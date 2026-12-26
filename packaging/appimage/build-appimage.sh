#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0
#
# Builds, audits, and smoke-tests a portable QLogg AppImage inside the pinned
# Ubuntu 22.04 LTS (x86_64, glibc 2.35) or Ubuntu 24.04 LTS (aarch64,
# glibc 2.39) + Qt 6.8.3 LTS toolchain container.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

# Verified upstream linuxdeploy and linuxdeploy-plugin-qt release tags & SHA-256 digests.
readonly LINUXDEPLOY_TAG="1-alpha-20250213-2"
readonly LINUXDEPLOY_X86_64_SHA256="4648f278ab3ef31f819e67c30d50f462640e5365a77637d7e6f2ad9fd0b4522a"
readonly LINUXDEPLOY_AARCH64_SHA256="06706ac8189797dccd36bd384105892cb5e6e71f784f4df526cc958adc223cd6"

readonly LINUXDEPLOY_PLUGIN_QT_TAG="1-alpha-20250213-1"
readonly LINUXDEPLOY_PLUGIN_QT_X86_64_SHA256="15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724"
readonly LINUXDEPLOY_PLUGIN_QT_AARCH64_SHA256="bf1c24aff6d749b5cf423afad6f15abd4440f81dec1aab95706b25f6667cdcf1"

require_sha256() {
    local name="$1"
    local val="$2"
    if [[ -z "${val}" || "${val}" == "PENDING_LOCK" ]]; then
        echo "ERROR: ${name} is empty or PENDING_LOCK; refusing to skip SHA-256 verification." >&2
        exit 1
    fi
}

download_verified() {
    local url="$1"
    local sha256="$2"
    local dest="$3"
    local label="$4"

    require_sha256 "${label}" "${sha256}"

    if [[ -f "${dest}" ]]; then
        if printf '%s  %s\n' "${sha256}" "${dest}" | sha256sum -c - >/dev/null 2>&1; then
            chmod +x "${dest}"
            return 0
        fi
        echo "Cached ${dest} failed SHA-256 verification; re-downloading." >&2
        rm -f "${dest}"
    fi

    echo "Downloading ${label} from ${url}..."
    curl -fsSL -o "${dest}.tmp" "${url}"
    printf '%s  %s\n' "${sha256}" "${dest}.tmp" | sha256sum -c -
    mv -f "${dest}.tmp" "${dest}"
    chmod +x "${dest}"
}

ARCH="$(uname -m)"
case "${ARCH}" in
    x86_64)
        LINUXDEPLOY_SHA256="${LINUXDEPLOY_X86_64_SHA256}"
        LINUXDEPLOY_PLUGIN_QT_SHA256="${LINUXDEPLOY_PLUGIN_QT_X86_64_SHA256}"
        ;;
    aarch64)
        LINUXDEPLOY_SHA256="${LINUXDEPLOY_AARCH64_SHA256}"
        LINUXDEPLOY_PLUGIN_QT_SHA256="${LINUXDEPLOY_PLUGIN_QT_AARCH64_SHA256}"
        ;;
    *)
        echo "ERROR: Unsupported architecture '${ARCH}' (expected x86_64 or aarch64)." >&2
        exit 1
        ;;
esac

if [[ -z "${QLOGG_VERSION:-}" ]]; then
    QLOGG_VERSION="$(python3 - "${REPO_ROOT}/CMakeLists.txt" <<'PY'
import re
import sys
from pathlib import Path

text = Path(sys.argv[1]).read_text(encoding="utf-8")
m = re.search(r"project\s*\(\s*QLogg\b.*?VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", text, re.DOTALL)
if not m:
    sys.exit("ERROR: Unable to parse project(QLogg VERSION ...) from CMakeLists.txt")
print(m.group(1))
PY
)"
fi

QT_ROOT="${QT_ROOT:-/opt/qt/current}"
BUILD_DIR="${BUILD_DIR:-${REPO_ROOT}/build/appimage-${ARCH}}"
APPDIR="${APPDIR:-${REPO_ROOT}/AppDir}"
OUTPUT_DIR="${OUTPUT_DIR:-${REPO_ROOT}}"
TOOLS_DIR="${TOOLS_DIR:-${BUILD_DIR}/tools}"
LINUXDEPLOY_DIR="${LINUXDEPLOY_CACHE_DIR:-${TOOLS_DIR}}"

APPIMAGE_FILENAME="QLogg-${QLOGG_VERSION}-${ARCH}.AppImage"
APPIMAGE_PATH="${OUTPUT_DIR}/${APPIMAGE_FILENAME}"

if [[ ! -d "${QT_ROOT}" ]]; then
    echo "ERROR: QT_ROOT '${QT_ROOT}' does not exist." >&2
    exit 1
fi

QMAKE_BIN="${QT_ROOT}/bin/qmake6"
if [[ ! -x "${QMAKE_BIN}" ]]; then
    QMAKE_BIN="${QT_ROOT}/bin/qmake"
fi
if [[ ! -x "${QMAKE_BIN}" ]]; then
    echo "ERROR: Could not find qmake6 or qmake under ${QT_ROOT}/bin." >&2
    exit 1
fi

echo "==> Building QLogg ${QLOGG_VERSION} AppImage for ${ARCH}"
echo "    REPO_ROOT : ${REPO_ROOT}"
echo "    QT_ROOT   : ${QT_ROOT}"
echo "    BUILD_DIR : ${BUILD_DIR}"
echo "    APPDIR    : ${APPDIR}"
echo "    TOOLS_DIR : ${LINUXDEPLOY_DIR}"
echo "    OUTPUT    : ${APPIMAGE_PATH}"

mkdir -p "${BUILD_DIR}" "${TOOLS_DIR}" "${LINUXDEPLOY_DIR}" "${OUTPUT_DIR}"
rm -rf "${APPDIR}"
mkdir -p "${APPDIR}"

# 1. Download and SHA-256-verify pinned linuxdeploy + linuxdeploy-plugin-qt.
LINUXDEPLOY_URL="https://github.com/linuxdeploy/linuxdeploy/releases/download/${LINUXDEPLOY_TAG}/linuxdeploy-${ARCH}.AppImage"
LINUXDEPLOY_PLUGIN_QT_URL="https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/${LINUXDEPLOY_PLUGIN_QT_TAG}/linuxdeploy-plugin-qt-${ARCH}.AppImage"

LINUXDEPLOY_BIN="${LINUXDEPLOY_DIR}/linuxdeploy-${ARCH}.AppImage"
LINUXDEPLOY_PLUGIN_QT_BIN="${LINUXDEPLOY_DIR}/linuxdeploy-plugin-qt-${ARCH}.AppImage"

download_verified "${LINUXDEPLOY_URL}" "${LINUXDEPLOY_SHA256}" "${LINUXDEPLOY_BIN}" "linuxdeploy-${ARCH}"
download_verified "${LINUXDEPLOY_PLUGIN_QT_URL}" "${LINUXDEPLOY_PLUGIN_QT_SHA256}" "${LINUXDEPLOY_PLUGIN_QT_BIN}" "linuxdeploy-plugin-qt-${ARCH}"

# Ensure linuxdeploy discovers the Qt plugin on PATH and runs without FUSE.
ln -sfn "${LINUXDEPLOY_PLUGIN_QT_BIN}" "${TOOLS_DIR}/linuxdeploy-plugin-qt"
export PATH="${TOOLS_DIR}:${QT_ROOT}/bin:${PATH}"
export APPIMAGE_EXTRACT_AND_RUN=1

# 2. Configure, build, and install QLogg into AppDir/usr.
cmake -S "${REPO_ROOT}" -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_PREFIX_PATH="${QT_ROOT}:/usr/local" \
    -DQLOGG_FLATPAK_BUILD=OFF \
    -DQLOGG_ENABLE_VECTORSCAN=ON \
    -DQLOGG_BUILD_TESTS=OFF \
    -DQLOGG_BUILD_BENCHMARKS=OFF \
    -DQLOGG_WARNINGS_AS_ERRORS=ON

cmake --build "${BUILD_DIR}" -j"$(nproc)"
DESTDIR="${APPDIR}" cmake --install "${BUILD_DIR}"

# Include license and LGPLv3 §4(d)(1) replacement notices inside AppDir.
install -d "${APPDIR}/usr/share/doc/qlogg"
for legal_file in LICENSE NOTICE THIRD_PARTY_NOTICES.md; do
    if [[ ! -f "${REPO_ROOT}/${legal_file}" ]]; then
        echo "ERROR: Required legal notice file missing at ${REPO_ROOT}/${legal_file}" >&2
        exit 1
    fi
    install -m 0644 "${REPO_ROOT}/${legal_file}" "${APPDIR}/usr/share/doc/qlogg/${legal_file}"
done

DESKTOP_FILE="${APPDIR}/usr/share/applications/io.github.jatkeshave.QLogg.desktop"
ICON_FILE="${APPDIR}/usr/share/icons/hicolor/scalable/apps/io.github.jatkeshave.QLogg.svg"

if [[ ! -f "${DESKTOP_FILE}" ]]; then
    echo "ERROR: Installed desktop file missing at ${DESKTOP_FILE}" >&2
    exit 1
fi
if [[ ! -f "${ICON_FILE}" ]]; then
    echo "ERROR: Installed SVG icon missing at ${ICON_FILE}" >&2
    exit 1
fi

# 3. Deploy Qt 6.8.3 LTS libraries, QML imports, and plugins via linuxdeploy.
export QMAKE="${QMAKE_BIN}"
export QML_SOURCES_PATHS="${REPO_ROOT}/src/ui"
export EXTRA_QT_MODULES="svg"

extra_plugins=()
for plugin_dir in \
    imageformats \
    iconengines \
    wayland-shell-integration \
    wayland-decoration-client \
    wayland-graphics-integration-client \
    xcbglintegrations; do
    if [[ -d "${QT_ROOT}/plugins/${plugin_dir}" ]]; then
        extra_plugins+=("${plugin_dir}")
    fi
done
if (( ${#extra_plugins[@]} > 0 )); then
    EXTRA_QT_PLUGINS="$(IFS=';'; echo "${extra_plugins[*]}")"
    export EXTRA_QT_PLUGINS
fi

extra_platforms=()
for platform_so in \
    libqwayland-egl.so \
    libqwayland-generic.so \
    libqwayland.so \
    libqoffscreen.so; do
    if [[ -f "${QT_ROOT}/plugins/platforms/${platform_so}" ]]; then
        extra_platforms+=("${platform_so}")
    fi
done
if (( ${#extra_platforms[@]} > 0 )); then
    EXTRA_PLATFORM_PLUGINS="$(IFS=';'; echo "${extra_platforms[*]}")"
    export EXTRA_PLATFORM_PLUGINS
fi

DEPLOY_LD_LIBRARY_PATH="${QT_ROOT}/lib:/usr/local/lib:/usr/local/lib64${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
LD_LIBRARY_PATH="${DEPLOY_LD_LIBRARY_PATH}" \
    "${LINUXDEPLOY_BIN}" --appimage-extract-and-run \
        --appdir "${APPDIR}" \
        --desktop-file "${DESKTOP_FILE}" \
        --icon-file "${ICON_FILE}" \
        --plugin qt

# Ensure qsvg imageformat plugin and libQt6Svg.so.6 are deployed even if the
# linker used --as-needed and omitted a direct DT_NEEDED entry on qlogg.
if [[ ! -f "${APPDIR}/usr/plugins/imageformats/libqsvg.so" ]]; then
    if [[ -f "${QT_ROOT}/plugins/imageformats/libqsvg.so" ]]; then
        install -d "${APPDIR}/usr/plugins/imageformats"
        install -m 0755 "${QT_ROOT}/plugins/imageformats/libqsvg.so" \
            "${APPDIR}/usr/plugins/imageformats/libqsvg.so"
        LD_LIBRARY_PATH="${DEPLOY_LD_LIBRARY_PATH}" \
            "${LINUXDEPLOY_BIN}" --appimage-extract-and-run \
                --appdir "${APPDIR}" \
                --library "${QT_ROOT}/lib/libQt6Svg.so.6"
    else
        echo "ERROR: libqsvg.so not found in ${QT_ROOT}/plugins/imageformats" >&2
        exit 1
    fi
fi

# 4. Strip Qt6::Network TLS/bearer/networkinformation plugins (QLogg is strictly
#    offline; Qt6::Network is linked solely for local-socket IPC).
echo "==> Removing Qt6::Network TLS/bearer/networkinformation plugins..."
for stripped_dir in tls networkinformation bearer; do
    rm -rf "${APPDIR}/usr/plugins/${stripped_dir}"
    if [[ -e "${APPDIR}/usr/plugins/${stripped_dir}" ]]; then
        echo "ERROR: Failed to remove ${APPDIR}/usr/plugins/${stripped_dir}" >&2
        exit 1
    fi
done

# 5. Verify dynamic linkage via ldd (isolated to AppDir/usr/lib).
echo "==> Verifying dynamic linkage in AppDir via ldd..."
QSVG_PLUGIN="${APPDIR}/usr/plugins/imageformats/libqsvg.so"
if [[ ! -f "${QSVG_PLUGIN}" ]]; then
    echo "ERROR: qsvg plugin missing at ${QSVG_PLUGIN}" >&2
    exit 1
fi

QLOGG_LDD="$(LD_LIBRARY_PATH="${APPDIR}/usr/lib" ldd "${APPDIR}/usr/bin/qlogg")"
QSVG_LDD="$(LD_LIBRARY_PATH="${APPDIR}/usr/lib" ldd "${QSVG_PLUGIN}")"
COMBINED_LDD="${QLOGG_LDD}"$'\n'"${QSVG_LDD}"

if grep -Fq "not found" <<<"${COMBINED_LDD}"; then
    echo "ERROR: Unresolved shared library dependencies detected by ldd:" >&2
    grep -F "not found" <<<"${COMBINED_LDD}" >&2
    exit 1
fi

APPDIR_LIB_REAL="$(realpath -m "${APPDIR}/usr/lib")"

assert_ldd_bundled() {
    local regex="$1"
    local label="$2"
    local ldd_text="$3"
    local match_line
    local raw_path
    local resolved_path
    match_line="$(grep -E "${regex}" <<<"${ldd_text}" | head -n 1 || true)"
    if [[ -z "${match_line}" ]]; then
        echo "ERROR: Required dynamic dependency '${label}' not found in ldd output." >&2
        exit 1
    fi
    raw_path="$(awk '{print $3}' <<<"${match_line}")"
    if [[ -z "${raw_path}" || ! -e "${raw_path}" ]]; then
        echo "ERROR: Dependency '${label}' resolved path is missing: ${match_line}" >&2
        exit 1
    fi
    resolved_path="$(realpath -m "${raw_path}")"
    if [[ "${resolved_path}" != "${APPDIR_LIB_REAL}/"* ]]; then
        echo "ERROR: Dependency '${label}' resolved outside ${APPDIR_LIB_REAL}: ${resolved_path}" >&2
        exit 1
    fi
    echo "    OK: ${label} -> ${resolved_path}"
}

assert_ldd_bundled 'libQt6Core\.so\.6[[:space:]]=>' "libQt6Core.so.6" "${QLOGG_LDD}"
assert_ldd_bundled 'libQt6Svg\.so\.6[[:space:]]=>' "libQt6Svg.so.6" "${COMBINED_LDD}"
assert_ldd_bundled 'libicui18n\.so' "libicui18n.so*" "${QLOGG_LDD}"
assert_ldd_bundled 'libicuuc\.so' "libicuuc.so*" "${QLOGG_LDD}"
assert_ldd_bundled 'libicudata\.so' "libicudata.so*" "${QLOGG_LDD}"
assert_ldd_bundled 'libuchardet\.so' "libuchardet.so*" "${QLOGG_LDD}"
assert_ldd_bundled 'libzstd\.so' "libzstd.so*" "${QLOGG_LDD}"
assert_ldd_bundled 'liblzma\.so' "liblzma.so*" "${QLOGG_LDD}"
assert_ldd_bundled 'libbz2\.so' "libbz2.so*" "${QLOGG_LDD}"

# 6. Full-AppDir objdump -T symbol ceiling gate
#    (x86_64: GLIBC <= 2.35, GLIBCXX <= 3.4.30;
#     aarch64: GLIBC <= 2.39, GLIBCXX <= 3.4.32).
echo "==> Auditing ELF symbol versions across AppDir/usr/{bin,lib,plugins,qml}..."
python3 - "${APPDIR}" "${ARCH}" <<'PY'
import os
import re
import subprocess
import sys
from pathlib import Path

appdir = Path(sys.argv[1])
arch = sys.argv[2]
if arch == "aarch64":
    max_glibc = (2, 39)
    max_glibcxx = (3, 4, 32)
else:
    max_glibc = (2, 35)
    max_glibcxx = (3, 4, 30)
max_glibc_str = ".".join(map(str, max_glibc))
max_glibcxx_str = ".".join(map(str, max_glibcxx))

scan_roots = [
    appdir / "usr" / "bin",
    appdir / "usr" / "lib",
    appdir / "usr" / "plugins",
    appdir / "usr" / "qml",
]

forbidden_bundled_prefixes = (
    "libc.so.",
    "libstdc++.so.",
    "libpthread.so.",
    "libdl.so.",
    "libm.so.",
    "ld-linux-",
)

lib_dir = appdir / "usr" / "lib"
if lib_dir.is_dir():
    for entry in lib_dir.iterdir():
        if any(entry.name.startswith(prefix) for prefix in forbidden_bundled_prefixes):
            sys.exit(f"ERROR: Core host library must not be bundled in AppDir/usr/lib: {entry.name}")

elf_files: list[Path] = []
for root in scan_roots:
    if not root.exists():
        continue
    for dirpath, _, filenames in os.walk(root):
        for fname in sorted(filenames):
            fpath = Path(dirpath) / fname
            if fpath.is_symlink() or not fpath.is_file():
                continue
            try:
                with fpath.open("rb") as fh:
                    if fh.read(4) == b"\x7fELF":
                        elf_files.append(fpath)
            except OSError as exc:
                sys.exit(f"ERROR: Failed to inspect {fpath}: {exc}")

if not elf_files:
    sys.exit("ERROR: No ELF files discovered under AppDir/usr/{bin,lib,plugins,qml}.")

glibc_re = re.compile(r"\bGLIBC_([0-9]+(?:\.[0-9]+)+|PRIVATE)\b")
glibcxx_re = re.compile(r"\bGLIBCXX_([0-9]+(?:\.[0-9]+)+)\b")

highest_glibc = (0, 0)
highest_glibcxx = (0, 0, 0)
violations: list[str] = []

for elf in elf_files:
    proc = subprocess.run(
        ["objdump", "-T", str(elf)],
        check=True,
        capture_output=True,
        text=True,
    )
    rel = elf.relative_to(appdir)
    for line in proc.stdout.splitlines():
        if "*UND*" not in line:
            continue
        for ver_str in glibc_re.findall(line):
            if ver_str == "PRIVATE":
                violations.append(f"{rel}: requires forbidden GLIBC_PRIVATE ({line.strip()})")
                continue
            ver = tuple(int(p) for p in ver_str.split("."))
            if ver > highest_glibc:
                highest_glibc = ver
            if ver > max_glibc:
                violations.append(
                    f"{rel}: requires GLIBC_{ver_str} > GLIBC_{max_glibc_str} ({line.strip()})"
                )
        for ver_str in glibcxx_re.findall(line):
            ver = tuple(int(p) for p in ver_str.split("."))
            if ver > highest_glibcxx:
                highest_glibcxx = ver
            if ver > max_glibcxx:
                violations.append(
                    f"{rel}: requires GLIBCXX_{ver_str} > GLIBCXX_{max_glibcxx_str} ({line.strip()})"
                )

print(
    f"    Scanned {len(elf_files)} ELF files ({arch}): "
    f"max GLIBC={'.'.join(map(str, highest_glibc))} (limit <= {max_glibc_str}), "
    f"max GLIBCXX={'.'.join(map(str, highest_glibcxx))} (limit <= {max_glibcxx_str})"
)

if violations:
    print("ERROR: Symbol compatibility gate failed:", file=sys.stderr)
    for v in violations[:50]:
        print(f"  - {v}", file=sys.stderr)
    if len(violations) > 50:
        print(f"  ... and {len(violations) - 50} more violations.", file=sys.stderr)
    sys.exit(1)
PY

# 7. Package cleaned and audited AppDir into the final AppImage.
echo "==> Packaging ${APPIMAGE_PATH}..."
rm -f "${APPIMAGE_PATH}"
(
    cd "${OUTPUT_DIR}"
    export ARCH
    export VERSION="${QLOGG_VERSION}"
    export LDAI_OUTPUT="${APPIMAGE_FILENAME}"
    export OUTPUT="${APPIMAGE_FILENAME}"
    "${LINUXDEPLOY_BIN}" --appimage-extract-and-run \
        --appdir "${APPDIR}" \
        --output appimage
)

if [[ ! -f "${APPIMAGE_PATH}" ]]; then
    echo "ERROR: Expected AppImage was not created at ${APPIMAGE_PATH}" >&2
    exit 1
fi
chmod +x "${APPIMAGE_PATH}"

# 8. Smoke-test the produced AppImage in headless offscreen mode without FUSE.
echo "==> Running offscreen diagnostics smoke test..."
SMOKE_XDG_DIR="$(mktemp -d)"
trap 'rm -rf "${SMOKE_XDG_DIR}"' EXIT
DIAG_OUT="$(
    QT_QPA_PLATFORM=offscreen \
    XDG_CONFIG_HOME="${SMOKE_XDG_DIR}/config" \
    XDG_CACHE_HOME="${SMOKE_XDG_DIR}/cache" \
    XDG_STATE_HOME="${SMOKE_XDG_DIR}/state" \
    "${APPIMAGE_PATH}" --appimage-extract-and-run --diagnostics
)"
echo "${DIAG_OUT}"

QLOGG_CORE_VERSION="${QLOGG_CORE_VERSION:-${QLOGG_VERSION%%-*}}"

for expected in \
    "App Version: ${QLOGG_CORE_VERSION} (io.github.jatkeshave.QLogg)" \
    "Qt Runtime Version:" \
    "Vectorscan Compiled: yes" \
    "libpcre2-8 Version:" \
    "CPU SIMD Capabilities:"; do
    if ! grep -Fq "${expected}" <<<"${DIAG_OUT}"; then
        echo "ERROR: Diagnostics smoke output missing expected line '${expected}'." >&2
        exit 1
    fi
done

echo "==> SUCCESS: Built and verified ${APPIMAGE_PATH}"
