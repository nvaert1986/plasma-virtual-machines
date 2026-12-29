#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Static analysis (TST-3): clang-tidy, clazy and cppcheck over the product sources.
# Fails on any finding.
#
#   quality.sh <build dir> <parallel jobs>

set -eu

build_dir=$1
jobs=$2
root=$(cd "$(dirname "$0")/.." && pwd)

for tool in run-clang-tidy clazy-standalone cppcheck; do
    if ! command -v "$tool" > /dev/null 2>&1; then
        echo "$tool is not installed" >&2
        exit 1
    fi
done
if [ ! -f "$build_dir/compile_commands.json" ]; then
    echo "$build_dir/compile_commands.json is missing; configure the build first" >&2
    exit 1
fi

sources=$(find "$root/src" -name '*.cpp' | sort)
count=$(printf '%s\n' "$sources" | wc -l)
echo "Analysing $count source files"
status=0

echo "== clang-tidy"
if ! run-clang-tidy -quiet -p "$build_dir" -j "$jobs" "$root/src/.*\.cpp$" > "$build_dir/clang-tidy.log" 2>&1; then
    status=1
fi
if grep -E 'warning:|error:' "$build_dir/clang-tidy.log" > /dev/null; then
    grep -E -A3 'warning:|error:' "$build_dir/clang-tidy.log" | head -n 200
    status=1
fi

echo "== clazy"
# shellcheck disable=SC2086
if ! printf '%s\n' $sources | xargs -P "$jobs" -n 4 clazy-standalone -p "$build_dir" \
    --checks=level1 --header-filter="$root/src/.*" > "$build_dir/clazy.log" 2>&1; then
    status=1
fi
if grep -E 'warning:|error:' "$build_dir/clazy.log" > /dev/null; then
    grep -E -A3 'warning:|error:' "$build_dir/clazy.log" | head -n 200
    status=1
fi

echo "== cppcheck"
if ! cppcheck --project="$build_dir/compile_commands.json" --file-filter="$root/src/*" \
    --enable=warning,performance,portability --inline-suppr --error-exitcode=1 \
    --suppress=missingIncludeSystem --suppress=unknownMacro "--suppress=preprocessorErrorDirective:$build_dir/*" --suppress=returnByReference --library=qt \
    -j "$jobs" --quiet > "$build_dir/cppcheck.log" 2>&1; then
    cat "$build_dir/cppcheck.log" | head -n 200
    status=1
fi

if [ "$status" -eq 0 ]; then
    echo "No findings in $count source files."
fi
exit $status
