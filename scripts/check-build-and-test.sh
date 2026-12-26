#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

# Run incremental CMake build, all_qmllint (when available), and offscreen ctest.
# Set QLOGG_SKIP_BUILD_TEST=1 to bypass locally in emergencies.

set -euo pipefail

if [ "${QLOGG_SKIP_BUILD_TEST:-0}" = "1" ]; then
    printf '%s\n' "build-and-test check: skipped (QLOGG_SKIP_BUILD_TEST=1)."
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

if [ ! -f "${build_dir}/build.ninja" ]; then
    printf 'build-and-test check: configuring preset %s\n' "$preset"
    cmake --preset "$preset"
fi

printf 'build-and-test check: building preset %s\n' "$preset"
cmake --build --preset "$preset"

if cmake --build "$build_dir" --target help 2>/dev/null | grep -qE '^all_qmllint([[:space:]]*:|$)'; then
    printf 'build-and-test check: running all_qmllint\n'
    cmake --build "$build_dir" --target all_qmllint
fi

printf 'build-and-test check: running ctest for preset %s\n' "$preset"
QT_QPA_PLATFORM=offscreen ctest --preset "$preset" --output-on-failure
