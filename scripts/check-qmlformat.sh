#!/bin/sh
# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

# Verify QML formatting against .qmlformat.ini using qmlformat stdout diff.
# Qt 6.8 qmlformat does not provide a --check flag.

set -eu

found_files=0
for pattern in "src/ui/QLogg/Ui/*.qml" "tests/qml/*.qml"; do
    for file in $pattern; do
        if [ -f "$file" ]; then
            found_files=1
            break 2
        fi
    done
done

if [ "$found_files" -eq 0 ]; then
    printf '%s\n' "qmlformat check: no QML files found yet; skipping."
    exit 0
fi

if command -v qmlformat >/dev/null 2>&1; then
    QMLFORMAT="qmlformat"
elif command -v qmlformat-qt6 >/dev/null 2>&1; then
    QMLFORMAT="qmlformat-qt6"
else
    printf '%s\n' "error: qmlformat or qmlformat-qt6 not found in PATH" >&2
    exit 1
fi

tmp_file="$(mktemp)"
trap 'rm -f "$tmp_file"' EXIT HUP INT TERM

failed=0

for pattern in "src/ui/QLogg/Ui/*.qml" "tests/qml/*.qml"; do
    for file in $pattern; do
        if [ ! -f "$file" ]; then
            continue
        fi
        "$QMLFORMAT" "$file" > "$tmp_file"
        if ! diff -u "$file" "$tmp_file"; then
            printf '%s\n' "qmlformat check failed: $file" >&2
            failed=1
        fi
    done
done

exit "$failed"
