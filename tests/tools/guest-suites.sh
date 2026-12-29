#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Guest suites, three at a time, each with a log that ends with "exit <n>". Without names: all.
#   guest-suites.sh <folder for the logs> [suite]...
# Set PVM_TEST_LOCK to the lock shared with other projects, and PVM_TEST_CPUS to pin the guests.
logs=$(realpath "$1") || exit 1; shift
cd "$(dirname "$0")/../.." || exit 1
export logs PVM_TEST_SECONDS=${PVM_TEST_SECONDS:-600}
[ $# -gt 0 ] || set -- hardware window media lifecycle network bridge devices display firmware dos sound capture
printf '%s\n' "$@" | xargs -P 3 -I{} sh -c 'nice -n 19 ionice -c3 tests/itests/run-one.sh {} > "$logs/guest-{}.txt" 2>&1; echo "exit $?" >> "$logs/guest-{}.txt"'
