#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Runs one guest suite, or some functions of it, and ends its guests also after a timeout. Several
# may run at the same time: each has unit names and a work folder of its own.
#
#   run-one.sh <suite> [test function[:data row]...]
#
# The functions of some suites build on each other (lifecycle does), so select them with care.
# Environment: as run.sh, and
#   PVM_TEST_SECONDS  time limit, 100 by default
#   PVM_BUILD_DIR     build folder, build/dev by default

set -u

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
export PVM_TEST_DIR="${PVM_TEST_DIR:-/mnt/vm2/plasma-virtual-machines}"
export PVM_TEST_IMAGE="${PVM_TEST_IMAGE:-$(awk '!/^#/ && NF { print $2; exit }' "$here/images.txt")}"
export LSAN_OPTIONS="suppressions=$root/tests/lsan-window.supp:print_suppressions=0"
# Nothing may reach the loudspeakers, whatever a test does.
export CANBERRA_DRIVER=null PULSE_SERVER=unix:/nonexistent PIPEWIRE_REMOTE=nonexistent

suite=${1:?usage: run-one.sh <suite> [test function...]}
# As in CMakeLists.txt: the suppressions need whole stacks. Reading the database of operating systems
# takes twenty times as long with it, so only where it is needed.
if [ "$suite" = window ] || [ "$suite" = capture ]; then
    export ASAN_OPTIONS=fast_unwind_on_malloc=0
fi
if [ "$suite" = capture ]; then
    export LSAN_OPTIONS="suppressions=$root/tests/lsan-capture.supp:print_suppressions=0"
fi
shift
if [ -n "${PVM_TEST_LOCK:-}" ]; then
    exec 9< "$PVM_TEST_LOCK"
    flock -s 9
fi
"${PVM_BUILD_DIR:-$root/build/dev}/bin/itest-$suite" "$@" 9<&- &
pid=$!
(sleep "${PVM_TEST_SECONDS:-100}" && echo "run-one.sh: time limit reached" >&2 && kill -KILL "$pid") 9<&- &
watcher=$!
status=0
wait "$pid" || status=$?
pkill -P "$watcher" 2> /dev/null
kill "$watcher" 2> /dev/null
# Only what this very run started.
systemctl --user kill --signal=KILL "plasma-vm-itest$pid-*.service" 2> /dev/null
systemctl --user stop "plasma-vm-itest$pid-*.service" 2> /dev/null
rm -rf "$PVM_TEST_DIR/work/$pid"
exit "$status"
