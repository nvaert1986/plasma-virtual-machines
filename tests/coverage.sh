#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Coverage report for the core library from the unit tests (TST-6).
#
#   coverage.sh <coverage build dir> <parallel jobs>

set -eu

build_dir=$(cd "$1" && pwd)
jobs=$2
root=$(cd "$(dirname "$0")/.." && pwd)

rm -rf "$build_dir/profiles"
mkdir -p "$build_dir/profiles"
(cd "$build_dir" && LLVM_PROFILE_FILE="$build_dir/profiles/%p-%m.profraw" ctest --output-on-failure -j "$jobs" -LE itest)
llvm-profdata merge -sparse "$build_dir"/profiles/*.profraw -o "$build_dir/coverage.profdata"

objects=""
for binary in "$build_dir"/bin/*test "$build_dir"/bin/plasma-vm "$build_dir"/bin/plasma-vm-launch "$build_dir"/bin/plasma-virtual-machines; do
    [ -x "$binary" ] || continue
    # llvm-cov takes the first program as a plain argument and the others with -object.
    if [ -z "$objects" ]; then
        objects=$binary
    else
        objects="$objects -object $binary"
    fi
done
# shellcheck disable=SC2086
llvm-cov report $objects -instr-profile="$build_dir/coverage.profdata" "$root/src" > "$build_dir/coverage.txt"
tail -n 1 "$build_dir/coverage.txt"
echo "Full report: $build_dir/coverage.txt"
