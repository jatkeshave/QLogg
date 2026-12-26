#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

# Verify C/C++ formatting against .clang-format using clang-format-18 (or clang-format).

set -euo pipefail

script_dir="$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)"
repo_root="$(CDPATH='' cd -- "${script_dir}/.." && pwd)"
cd "$repo_root"

if command -v clang-format-18 >/dev/null 2>&1; then
    CLANG_FORMAT="clang-format-18"
elif command -v clang-format >/dev/null 2>&1; then
    CLANG_FORMAT="clang-format"
else
    printf '%s\n' "error: clang-format-18 or clang-format not found in PATH" >&2
    exit 1
fi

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
    done < <(find src tests benchmarks -type f \( -name '*.h' -o -name '*.cpp' \) -print0 2>/dev/null | sort -z)
fi

if [ "${#files[@]}" -eq 0 ]; then
    printf '%s\n' "clang-format check: no C/C++ files found; skipping."
    exit 0
fi

exec "$CLANG_FORMAT" --dry-run --Werror "${files[@]}"
