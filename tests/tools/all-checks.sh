#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# The slow checks one after the other, each with a log that ends with "exit <n>".
#   all-checks.sh <folder for the logs>
# Settings: CPUS (default: all), JOBS (12), FUZZ_SECONDS (20 for each target), PVM_TEST_DIR.
logs=$(realpath "$1") || exit 1
cd "$(dirname "$0")/../.." || exit 1
: "${PVM_TEST_DIR:=/mnt/vm2/plasma-virtual-machines}" "${CPUS:=0-$(($(nproc) - 1))}"
for t in quality release tsan fuzz-short; do
    taskset -c "$CPUS" nice -n 19 ionice -c3 make $t JOBS="${JOBS:-12}" FUZZ_SECONDS="${FUZZ_SECONDS:-20}" PVM_TEST_DIR="$PVM_TEST_DIR" > "$logs/check-$t.txt" 2>&1
    echo "exit $?" >> "$logs/check-$t.txt"
done
