#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

# Verify QML formatting against .qmlformat.ini using qmlformat stdout diff.
# Qt 6.8 qmlformat does not provide a --check flag.

set -euo pipefail

script_dir="$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)"
repo_root="$(CDPATH='' cd -- "${script_dir}/.." && pwd)"
cd "$repo_root"

discover_qmlformat() {
    if command -v qmlformat >/dev/null 2>&1; then
        command -v qmlformat
        return 0
    fi
    if command -v qmlformat-qt6 >/dev/null 2>&1; then
        command -v qmlformat-qt6
        return 0
    fi
    if [ -n "${QT_ROOT:-}" ] && [ -x "${QT_ROOT}/bin/qmlformat" ]; then
        printf '%s\n' "${QT_ROOT}/bin/qmlformat"
        return 0
    fi

    local cache_file qt6_dir qt_prefix candidate
    for cache_file in build/*/CMakeCache.txt; do
        [ -f "$cache_file" ] || continue
        qt6_dir="$(sed -n 's/^Qt6_DIR:[^=]*=//p' "$cache_file" | head -n 1)"
        [ -n "$qt6_dir" ] || continue
        qt_prefix="${qt6_dir%/lib/cmake/Qt6}"
        qt_prefix="${qt_prefix%/lib64/cmake/Qt6}"
        candidate="${qt_prefix}/bin/qmlformat"
        if [ -x "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
        candidate="${qt6_dir}/../../../bin/qmlformat"
        if [ -x "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done

    for candidate in /opt/Qt/6.8.3/gcc_64/bin/qmlformat /opt/Qt/*/gcc_64/bin/qmlformat; do
        if [ -x "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done

    return 1
}

files=()
if [ "$#" -gt 0 ]; then
    for arg in "$@"; do
        if [ -f "$arg" ]; then
            files+=("$arg")
        fi
    done
else
    while IFS= read -r -d '' file; do
        files+=("$file")
    done < <(find src/ui/QLogg/Ui tests/qml -maxdepth 1 -type f -name '*.qml' -print0 2>/dev/null | sort -z)
fi

if [ "${#files[@]}" -eq 0 ]; then
    printf '%s\n' "qmlformat check: no QML files found; skipping."
    exit 0
fi

if ! QMLFORMAT="$(discover_qmlformat)"; then
    printf '%s\n' "error: qmlformat not found in PATH, QT_ROOT, build/*/CMakeCache.txt, or /opt/Qt" >&2
    exit 1
fi

tmp_file="$(mktemp)"
trap 'rm -f "$tmp_file"' EXIT HUP INT TERM

failed=0
for file in "${files[@]}"; do
    "$QMLFORMAT" "$file" > "$tmp_file"
    if ! diff -u "$file" "$tmp_file"; then
        printf '%s\n' "qmlformat check failed: $file" >&2
        failed=1
    fi
done

exit "$failed"
