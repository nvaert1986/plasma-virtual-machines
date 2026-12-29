#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Builds the command line tool of older versions, for tests/upgrade.sh and tests/gate.sh:
#
#   tests/old-versions.sh <folder> <version>=<tag or commit>...
#
# Three versions at a time, each with JOBS compilers (2). What is there already is kept. At the end it
# prints the arguments for those two scripts.
set -eu
[ $# -ge 2 ] || { sed -n '5,10p' "$0"; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd)
folder=$(mkdir -p "$1" && cd "$1" && pwd)
shift
export root folder
printf '%s\n' "$@" | nice -n 19 xargs -P 3 -n 1 sh -ec '
    version=${0%%=*}
    target=$folder/$version
    [ ! -e "$target/built" ] || exit 0
    rm -rf "$target"
    mkdir -p "$target"
    git -C "$root" archive "${0#*=}" | tar -x -C "$target"
    programs="plasma-vm plasma-vm-launch"
    [ ! -d "$target/src/switch" ] || programs="$programs plasma-vm-switch"
    { cmake -S "$target" -B "$target/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE=-O0 -DBUILD_TESTING=OFF &&
        cmake --build "$target/build" -j "${JOBS:-2}" --target $programs; } > "$folder/$version.log" 2>&1 ||
        { echo "$version does not build, see $folder/$version.log" >&2; exit 1; }
    touch "$target/built"'
for pair in "$@"; do printf '%s ' "${pair%%=*}=$folder/${pair%%=*}/build/bin"; done
echo
