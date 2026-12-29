#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# As the user u: gives a card with two functions to a VM, and looks whether this computer has it back afterwards.
# usage: whole.sh <address>
export LANG=C.UTF-8; card=${1:-02:00.0}; short=0000:${card%.*}
state() { for f in /sys/bus/pci/devices/"$short".*; do echo "here ${f##*/} $(basename "$(readlink "$f/driver")")"; done; }
# There is no command for these on purpose, so the file is changed directly.
kernel() {
    python3 -c '
import json, os, sys
path = sys.argv[2]
config = json.load(open(path))
config["extraArgs"] = ["-kernel", "/srv/i/cards.kernel", "-initrd", "/srv/i/cards.cpio", "-append", "console=ttyS1",
                       "-chardev", "file,id=out,path=" + os.environ["HOME"] + "/" + sys.argv[1] + ".out", "-device", "isa-serial,chardev=out"]
json.dump(config, open(path, "w"))' "$1" "$(find ~ -path "*/$1/vm.json" | head -1)"
}
v() { echo "\$ plasma-vm $*"; plasma-vm "$@" 2>&1 | tail -6; echo "rc ${PIPESTATUS[0]}"; }
plasma-vm stop whole --force >/dev/null 2>&1; plasma-vm delete whole --yes >/dev/null 2>&1; rm -f ~/whole.out
state
v create whole --disk 1G --nic none --memory 256M --firmware bios
v card add whole "$card" --yes
v card show whole
kernel whole
v start whole --yes
for _ in $(seq 40); do grep -q '== ready' ~/whole.out 2>/dev/null && break; sleep 1; done
sed -n '/== guest/,$p' ~/whole.out
state; systemctl list-units --no-legend 'plasma-vm-cards-*' | sed 's/^ *//;s/-[0-9]*-[0-9]*//'
echo "locked $(grep 'Max locked' /proc/"$(pgrep -u "$USER" -f 'qemu-system.*whole' | head -1)"/limits)"
echo "== a second one"; v card list | grep -A1 "${card%.*}"
v snapshot take whole --state one
echo "== the end by force"; kill -9 "$(pgrep -u "$USER" -f 'qemu-system.*whole' | head -1)"; sleep 2; state
echo "== again, and stopped"; v start whole --yes; state; v stop whole --force; sleep 1; state
systemctl list-units --all --no-legend 'plasma-vm-cards-*'; ls -la /dev/vfio
