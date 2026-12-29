#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# The long gate before a version is called ready (TST-38):
#
#   tests/gate.sh <empty report folder> <version>=<bin folder>...
#
# It runs every guest suite ROUNDS times and the upgrade of the given older versions, and meanwhile
# fuzzes every target for FUZZ_SECONDS. The builds have to exist already, made from a clean commit:
# build/dev, build/fuzz and build/release (make build, make release, and a short run of make fuzz-short).
#
#   ROUNDS=3 SUITES_AT_ONCE=2 PVM_TEST_CPUS=0-7
#   FUZZ_SECONDS=3600 FUZZ_JOBS=8 FUZZ_CPUS=12-19    FUZZ_SECONDS=0 leaves the fuzzing out
#   PVM_TEST_LOCK=<file>                             shared lock, held for each suite on its own
#   DRY_RUN=1                                        only shows what would run
set -eu
[ $# -ge 2 ] || { sed -n '5,17p' "$0"; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd)
report=$(mkdir -p "$1" && cd "$1" && pwd)
shift
[ -z "$(ls -A "$report")" ] || { echo "The folder $report is not empty." >&2; exit 2; }
[ -z "$(git -C "$root" status --porcelain)" ] || [ -n "${DRY_RUN:-}" ] || { echo "The source has changes that are not committed." >&2; exit 2; }

export PVM_TEST_DIR="${PVM_TEST_DIR:-/mnt/vm2/plasma-virtual-machines}"
export PVM_TEST_ACCEL="${PVM_TEST_ACCEL:-kvm}" PVM_TEST_CPUS="${PVM_TEST_CPUS:-0-7}" PVM_TEST_SECONDS="${PVM_TEST_SECONDS:-3000}"
export QTEST_FUNCTION_TIMEOUT=1200000 report root
image=$(awk '!/^#/ && NF >= 3 { print $2; exit }' "$root/tests/itests/images.txt")
suites=$(cd "$root/build/dev/bin" && ls | sed -n 's/^itest-//p' | grep -v -e '^desktop-\?image$' -e '^unattended$')
[ -f "$PVM_TEST_DIR/images/$image" ] || { echo "The guest image $image is missing. Is the test disk mounted?" >&2; exit 2; }

rounds=$(seq "${ROUNDS:-3}")
for round in $rounds; do
    for suite in $suites; do echo "$round $suite"; done
done > "$report/plan.txt"
echo "commit $(git -C "$root" rev-parse --short HEAD): $(wc -l < "$report/plan.txt") suite runs, upgrade of $# versions, fuzzing ${FUZZ_SECONDS:-3600} s for each target" | tee "$report/report.txt"
[ -z "${DRY_RUN:-}" ] || { cat "$report/plan.txt"; exit 0; }

fuzz=
if [ "${FUZZ_SECONDS:-3600}" -gt 0 ]; then
    (
        status=0
        taskset -c "${FUZZ_CPUS:-12-19}" nice -n 19 "$root/tests/fuzz/run-short.sh" "$root/build/fuzz" "${FUZZ_SECONDS:-3600}" \
            "${FUZZ_JOBS:-8}" "$PVM_TEST_DIR/fuzz" > "$report/fuzz.log" 2>&1 || status=$?
        echo "$status" > "$report/fuzz.status"
    ) &
    fuzz=$!
fi

: > "$report/suites.txt"
# The keyboard and mouse suite brings a compositor of its own. A suite that skips something has not shown it.
xargs -P "${SUITES_AT_ONCE:-2}" -L 1 sh -c '
    log=$report/round$0-$1.log
    status=0
    [ "$1" = capture ] || export QT_QPA_PLATFORM=offscreen
    taskset -c "$PVM_TEST_CPUS" nice -n 19 ionice -c3 "$root/tests/itests/run-one.sh" "$1" > "$log" 2>&1 < /dev/null || status=$?
    echo "round $0 $1: exit $status, $(grep -c "^PASS" "$log") passed, $(grep -c "^FAIL" "$log") failed, $(grep -c "^SKIP" "$log") skipped" >> "$report/suites.txt"' < "$report/plan.txt"

upgrade=0
IMAGE="$PVM_TEST_DIR/images/$image" ACCEL="$PVM_TEST_ACCEL" taskset -c "$PVM_TEST_CPUS" nice -n 19 \
    ${PVM_TEST_LOCK:+flock -s "$PVM_TEST_LOCK"} "$root/tests/upgrade.sh" "$root/build/release/bin" "$report/upgrade" "$@" > "$report/upgrade.log" 2>&1 || upgrade=$?

[ -z "$fuzz" ] || wait "$fuzz"
bad=$(grep -vcE ': exit 0, [1-9][0-9]* passed, 0 failed, 0 skipped$' "$report/suites.txt" || true)
{
    sort -k2n -k3 "$report/suites.txt"
    tail -n 1 "$report/upgrade.log"
    [ -z "$fuzz" ] || { grep '^fuzz_' "$report/fuzz.log" || true; echo "fuzzing: exit $(cat "$report/fuzz.status")"; }
    echo "suites that did not pass: $bad; upgrade: exit $upgrade"
} >> "$report/report.txt"
cat "$report/report.txt"
[ "$bad" = 0 ] && [ "$upgrade" = 0 ] && [ "$(cat "$report/fuzz.status" 2> /dev/null || echo 0)" = 0 ] &&
    [ "$(wc -l < "$report/suites.txt")" = "$(wc -l < "$report/plan.txt")" ]
