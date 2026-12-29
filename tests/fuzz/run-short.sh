#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Runs every fuzz target for a short or long time (TST-4, TST-38).
#
#   run-short.sh <build dir> <seconds per target> <parallel jobs> <work dir>
#
# Seeds come from tests/fuzz/seeds in the repository. The growing corpus and any crash
# files are kept in the work directory, which belongs on the test disk.
#
# A target starts again every FUZZ_PART seconds (300) and goes on with its corpus: AddressSanitizer
# keeps memory that was freed, and after some millions of inputs that alone reaches the memory limit.

set -eu

build_dir=$1
seconds=$2
jobs=$3
work_dir=$4
seeds_dir=$(dirname "$0")/seeds
targets="vmconfig registry launchplan qmp qemuimg qemuoption display firmware switch agent relay snapshots hostlists archive media foreign cloudinit browse"
# Only there when the part for Dolphin is built.
[ ! -x "$build_dir/bin/fuzz_dolphin" ] || targets="$targets dolphin"

if [ ! -d "$(dirname "$work_dir")" ]; then
    echo "The folder $(dirname "$work_dir") does not exist. Is the test disk mounted?" >&2
    exit 1
fi
for target in $targets; do
    if [ ! -x "$build_dir/bin/fuzz_$target" ]; then
        echo "missing fuzz target: $build_dir/bin/fuzz_$target" >&2
        exit 1
    fi
    mkdir -p "$work_dir/$target/corpus" "$work_dir/$target/findings"
    rm -f "$work_dir/$target"/last-run*.log
done

export build_dir seconds work_dir seeds_dir
status=0
printf '%s\n' $targets | xargs -P "$jobs" -n 1 sh -c '
    left=$seconds
    part=0
    while [ "$left" -gt 0 ]; do
        now=${FUZZ_PART:-300}
        [ "$left" -ge "$now" ] || now=$left
        left=$((left - now))
        part=$((part + 1))
        log=$work_dir/$0/last-run-$part.log
        if ! "$build_dir/bin/fuzz_$0" "$work_dir/$0/corpus" "$seeds_dir/$0" \
            -max_total_time="$now" -max_len=65536 -timeout=10 -rss_limit_mb=2048 \
            -artifact_prefix="$work_dir/$0/findings/" -print_final_stats=1 > "$log" 2>&1; then
            echo "FINDING or failure in fuzz_$0; see $log" >&2
            exit 1
        fi
    done' || status=1

# A pass only counts when every target actually executed inputs.
for target in $targets; do
    runs=$(cat "$work_dir/$target"/last-run-*.log 2> /dev/null | sed -n 's/^stat::number_of_executed_units: //p' | awk '{ sum += $1 } END { printf "%d", sum }')
    echo "fuzz_$target: $runs runs"
    if [ "$runs" -lt 1000 ]; then
        echo "fuzz_$target executed too few inputs to count as a run" >&2
        status=1
    fi
done
exit $status
