#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

# Run clang-tidy and cppcheck against changed C++ source files (or all src/**/*.cpp).
# Set QLOGG_SKIP_STATIC_ANALYSIS=1 to bypass locally in emergencies.

set -euo pipefail

if [ "${QLOGG_SKIP_STATIC_ANALYSIS:-0}" = "1" ]; then
    printf '%s\n' "static-analysis check: skipped (QLOGG_SKIP_STATIC_ANALYSIS=1)."
    exit 0
fi

script_dir="$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)"
repo_root="$(CDPATH='' cd -- "${script_dir}/.." && pwd)"
cd "$repo_root"

resolve_preset() {
    if [ -n "${QLOGG_PRECOMMIT_PRESET:-}" ]; then
        printf '%s\n' "$QLOGG_PRECOMMIT_PRESET"
    elif [ -f CMakeUserPresets.json ]; then
        printf '%s\n' "local-dev-debug"
    else
        printf '%s\n' "dev-debug"
    fi
}

preset="$(resolve_preset)"
build_dir="build/${preset}"

if [ ! -f "${build_dir}/compile_commands.json" ]; then
    printf 'static-analysis check: configuring preset %s to generate compile_commands.json\n' "$preset"
    cmake --preset "$preset"
fi

if [ ! -f "${build_dir}/compile_commands.json" ]; then
    printf 'error: %s/compile_commands.json not found after configuring preset %s\n' "$build_dir" "$preset" >&2
    exit 1
fi

scan_all=0
files=()
for arg in "$@"; do
    if [ "$arg" = "--all" ]; then
        scan_all=1
    elif [ -f "$arg" ]; then
        files+=("$arg")
    fi
done

if [ "$scan_all" -eq 1 ] || [ "$#" -eq 0 ]; then
    files=()
    while IFS= read -r -d '' file; do
        files+=("$file")
    done < <(find src -type f -name '*.cpp' -print0 2>/dev/null | sort -z)
fi

if [ "${#files[@]}" -eq 0 ]; then
    printf '%s\n' "static-analysis check: no C++ source files to analyze; skipping."
    exit 0
fi

if command -v clang-tidy-18 >/dev/null 2>&1; then
    CLANG_TIDY="clang-tidy-18"
elif command -v clang-tidy >/dev/null 2>&1; then
    CLANG_TIDY="clang-tidy"
else
    printf '%s\n' "error: clang-tidy-18 or clang-tidy not found in PATH" >&2
    exit 1
fi

if ! command -v cppcheck >/dev/null 2>&1; then
    printf '%s\n' "error: cppcheck not found in PATH" >&2
    exit 1
fi

jobs="${QLOGG_JOBS:-}"
if [ -z "$jobs" ]; then
    if command -v nproc >/dev/null 2>&1; then
        jobs="$(nproc)"
    else
        jobs=1
    fi
fi

printf 'static-analysis check: running %s (build dir: %s, jobs: %s) on %d file(s)\n' \
    "$CLANG_TIDY" "$build_dir" "$jobs" "${#files[@]}"
printf '%s\0' "${files[@]}" | xargs -0 -P "$jobs" -n 1 "$CLANG_TIDY" -p "$build_dir"

printf 'static-analysis check: running cppcheck on %d file(s)\n' "${#files[@]}"
cppcheck \
    --enable=warning,style,performance,portability \
    --std=c++20 \
    --library=qt \
    --library=posix \
    --error-exitcode=1 \
    --inline-suppr \
    --suppressions-list=.cppcheck-suppressions \
    -I src/core/include \
    -I src/app \
    -q \
    "${files[@]}"
