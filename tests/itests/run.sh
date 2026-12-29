#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Runs the guest boot tests (TST-5). See README.md in this folder.
#
#   run.sh <build dir>
#
# Environment:
#   PVM_TEST_DIR    folder on the test disk (required)
#   PVM_TEST_IMAGE  guest image file name inside $PVM_TEST_DIR/images
#                   (default: the first entry of images.txt)
#   PVM_TEST_ACCEL  kvm (default) or tcg
#   PVM_TEST_CPUS   CPU list to pin guests to, such as 8-11
#   PVM_TEST_LOCK   file to hold a shared lock on for the whole run, for machines where
#                   another hypervisor must not run at the same time

set -eu

build_dir=$(cd "$1" && pwd)
here=$(cd "$(dirname "$0")" && pwd)

: "${PVM_TEST_DIR:?PVM_TEST_DIR must name the test folder}"
if [ ! -d "$PVM_TEST_DIR" ]; then
    echo "$PVM_TEST_DIR does not exist. Is the test disk mounted?" >&2
    exit 1
fi

# Re-run under the lock when one is asked for.
if [ -n "${PVM_TEST_LOCK:-}" ] && [ "${PVM_TEST_LOCKED:-}" != 1 ]; then
    PVM_TEST_LOCKED=1 exec flock -s "$PVM_TEST_LOCK" "$0" "$@"
fi

if [ -z "${PVM_TEST_IMAGE:-}" ]; then
    PVM_TEST_IMAGE=$(awk '!/^#/ && NF >= 3 {print $2; exit}' "$here/images.txt")
fi
export PVM_TEST_DIR PVM_TEST_IMAGE
export PVM_TEST_ACCEL="${PVM_TEST_ACCEL:-kvm}"

if [ ! -f "$PVM_TEST_DIR/images/$PVM_TEST_IMAGE" ]; then
    echo "The guest image $PVM_TEST_DIR/images/$PVM_TEST_IMAGE is missing." >&2
    echo "Fetch it with: tests/itests/fetch-images.sh \"$PVM_TEST_DIR\"" >&2
    exit 1
fi

cleanup() {
    # Only units with the test prefix; the user's own virtual machines are never touched.
    systemctl --user kill --signal=KILL 'plasma-vm-itest-*.service' > /dev/null 2>&1 || true
    systemctl --user stop 'plasma-vm-itest-*.service' > /dev/null 2>&1 || true
    rm -rf "$PVM_TEST_DIR/work"
}
trap cleanup EXIT INT TERM
cleanup

cd "$build_dir"
status=0
ctest -L itest -E "^itest-unattended$" --output-on-failure || status=$?

# A pass only counts when guests were really started: a skipped suite is not a pass.
if [ "$status" -eq 0 ] && grep -q 'SKIP' Testing/Temporary/LastTest.log; then
    echo "Some guest boot tests were skipped; this run does not count as a pass:" >&2
    grep 'SKIP' Testing/Temporary/LastTest.log | head -n 20 >&2
    status=1
fi
exit $status
