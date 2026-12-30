#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Virtual machines of every older version, opened with this one (TST-38):
#
#   tests/upgrade.sh <bin folder of this version> <empty work folder> <version>=<bin folder>...
#
# Each older version makes virtual machines with its own command line tool, in a home folder of its own.
# This version then has to give the guest exactly the same hardware, before and after it has written the
# settings in its own format, and a snapshot of the older version has to come back whole.
#
# IMAGE=<qcow2 file> also starts that system with this version, until it asks something on the serial
# console (its login, or the questions of a new system);
# the file itself is not changed. ACCEL=kvm (default) or tcg.
set -eu
[ $# -ge 3 ] || { sed -n '5,15p' "$0"; exit 2; }
new=$(cd "$1" && pwd)/plasma-vm
work=$(mkdir -p "$2" && cd "$2" && pwd)
shift 2
[ -z "$(ls -A "$work")" ] || { echo "The folder $work is not empty." >&2; exit 2; }
export PLASMA_VM_UNIT_PREFIX=plasma-vm-upgradetest-
failures=0
compared=0

fail() {
    echo "FAILED: $*"
    failures=$((failures + 1))
}

# in_home <tool> <arguments>: with the folders of the version under test instead of those of the user.
in_home() {
    env HOME="$home" XDG_CONFIG_HOME="$home/config" XDG_DATA_HOME="$home/data" XDG_STATE_HOME="$home/state" \
        XDG_CACHE_HOME="$home/cache" "$@" < /dev/null
}

# made_by_old <arguments>: what the older version does not know or offer is left out, and reported.
made_by_old() {
    if ! in_home "$old" "$@" >> "$home/old.log" 2>&1; then
        echo "  left out: $*" >> "$home/left-out.txt"
        return 1
    fi
}

# hardware <tool> <vm> <file>: the options of QEMU that the guest can see, one on each line.
hardware() {
    in_home "$1" show-command "$2" > "$3.full" 2> "$3.err" || { cat "$3.err"; return 1; }
    awk '/^# QEMU/ { on = 1; next } /^# / { on = 0 } on && NR > 1' "$3.full" | sed 's/^  *//' |
        awk '/^-(machine|cpu|smp|m|rtc|boot|global|device|numa|smbios|uuid|vga|usbdevice)$/ { option = $0; getline; print option, $0 }' |
        sed 's/,vmx-mbec=off//' | sort > "$3" # Since 1.0.0-beta2, on purpose (HW-22).
    [ -s "$3" ] || { echo "no hardware found in $3.full"; return 1; }
}

same_hardware() {
    if hardware "$new" "$1" "$home/$1.$2" && diff "$home/$1.old" "$home/$1.$2" > "$home/$1.$2.diff"; then
        compared=$((compared + 1))
    else
        fail "$version, $1: other hardware $2"
        cat "$home/$1.$2.diff" 2> /dev/null || true
    fi
}

start_guest() {
    asks='login:\|Press any key to proceed'
    folder=$(dirname "$(find "$home" -path '*/boot/vm.json')")
    # The image is outside the folder of the virtual machine, which the user confirms once.
    if ! in_home "$new" start boot --yes > "$home/start.log" 2>&1; then
        fail "$version, boot: does not start"
        cat "$home/start.log"
        return
    fi
    seconds=0
    until grep -q "$asks" "$folder/logs/serial0.log" 2> /dev/null || [ "$seconds" -ge "${BOOT_SECONDS:-180}" ]; do
        sleep 1
        seconds=$((seconds + 1))
    done
    grep -q "$asks" "$folder/logs/serial0.log" || fail "$version, boot: nothing on the console after $seconds seconds"
    in_home "$new" stop boot --force >> "$home/start.log" 2>&1 || fail "$version, boot: does not stop"
}

for pair in "$@"; do
    version=${pair%%=*}
    old=$(cd "${pair#*=}" && pwd)/plasma-vm
    home=$work/$version
    mkdir -p "$home/shared"
    : > "$home/left-out.txt"

    # A plain one, and one with everything the older version can add to it.
    made_by_old create plain --disk 1G --nic passt || fail "$version: cannot make a virtual machine"
    made_by_old create full --disk 1G --nic passt --cpus 2 --memory 1024M || fail "$version: cannot make a virtual machine"
    made_by_old disk add full --create 1G || true
    made_by_old disk add full --create 1G --bus virtio-scsi || true
    made_by_old disk add full --create 1G --bus sata || true
    made_by_old disk add full --create 1G --bus nvme || true
    made_by_old nic add full || true
    made_by_old nic add full --type none --model e1000e || true
    made_by_old nic add full --type internal --network lab --vlan 10 || true
    made_by_old cd add full || true
    made_by_old serial add full || true
    made_by_old share add full "$home/shared" --name work --yes || true
    made_by_old set full tablet on || true
    made_by_old set full video virtio || true
    made_by_old set full screens 2 || true
    made_by_old set full numa on || true
    made_by_old set full max-memory 4096M || true
    made_by_old set full watchdog reset || true
    made_by_old set full generation-id on || true
    # The systems whose defaults differ most.
    for system in win11 win7 winxp debian13 msdos6.22; do
        made_by_old create "$system" --os "$system" --disk 1G || true
    done
    made_by_old create i440fx --machine i440fx --disk 1G || true
    if made_by_old snapshot take full before; then snapshot=1; else snapshot=0; fi
    if [ -n "${IMAGE:-}" ]; then
        qemu-img create -q -f qcow2 -b "$(realpath "$IMAGE")" -F qcow2 "$home/boot.qcow2"
        made_by_old create boot --image "$home/boot.qcow2" --memory 512M --accel "${ACCEL:-kvm}" || fail "$version: cannot make boot"
    fi

    machines=$(find "$home" -name vm.json -not -path '*/snapshots/*' -exec dirname {} \; | sed 's|.*/||' | sort)
    listed=$(in_home "$new" list 2> /dev/null)
    for machine in $machines; do
        echo "$listed" | grep -q "$machine" || fail "$version, $machine: not in the list"
        hardware "$old" "$machine" "$home/$machine.old" || { fail "$version, $machine: no command of the older version"; continue; }
        same_hardware "$machine" read
        in_home "$new" config validate "$(dirname "$(find "$home" -path "*/$machine/vm.json" -not -path '*/snapshots/*')")" \
            > "$home/$machine.validate" 2>&1 || { fail "$version, $machine: not valid"; cat "$home/$machine.validate"; }
        in_home "$new" set "$machine" description upgraded > /dev/null 2>&1 || fail "$version, $machine: cannot be changed"
        same_hardware "$machine" written
    done
    if [ "$snapshot" = 1 ]; then
        made_by_new=$(in_home "$new" snapshot restore full before --yes 2>&1) || { fail "$version, full: snapshot does not come back"; echo "$made_by_new"; }
        # A guest that goes back in time gets another generation, and only that (vmgenid).
        if grep -q vmgenid "$home/full.old" && hardware "$new" full "$home/full.again"; then
            generation=$(sed -n 's/.*vmgenid.*guid=//p' "$home/full.old")
            ! grep -q "$generation" "$home/full.again" || fail "$version, full: the same generation after going back"
            sed -i 's/\(vmgenid.*guid=\).*/\1'"$(sed -n 's/.*vmgenid.*guid=//p' "$home/full.again")/" "$home/full.old"
        fi
        same_hardware full restored
    fi
    [ -z "${IMAGE:-}" ] || start_guest
    echo "$version: $(echo "$machines" | wc -l) virtual machines, snapshot $snapshot, $(wc -l < "$home/left-out.txt") things left out"
done
echo "$compared comparisons, $failures failures"
[ "$failures" = 0 ] && [ "$compared" -gt 0 ]
