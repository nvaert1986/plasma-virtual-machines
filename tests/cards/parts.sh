#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# As the user u: divides a network card and gives parts to two VMs, until there are no more.
# usage: parts.sh <address>
export LANG=C.UTF-8; card=${1:-01:00.0}; place=/sys/bus/pci/devices/0000:$card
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
state() { echo "parts $(cat "$place/sriov_numvfs") driver $(basename "$(readlink "$place/driver")")"; }
for i in p1 p2 p3; do
    plasma-vm stop $i --force >/dev/null 2>&1; plasma-vm delete $i --yes >/dev/null 2>&1; rm -f ~/$i.out
    v create $i --disk 1G --nic none --memory 256M --firmware bios | tail -1
    v card add $i "$card" --parts 2 --yes
    kernel $i
    plasma-vm card show $i --json | grep mac
done
state
v start p1 --yes; state; v start p2 --yes; state
echo "== no more parts"; v start p3 --yes
for i in p1 p2; do
    for _ in $(seq 40); do grep -q '== ready' ~/$i.out 2>/dev/null && break; sleep 1; done
    sed -n '/== guest/,$p' ~/$i.out | grep -E 'net|carrier|10ca'
done
v card list | head -8
v stop p1 --force; sleep 1; state; echo "== now there is one"; v start p3 --yes
v stop p2 --force; v stop p3 --force; sleep 1; state; systemctl list-units --all --no-legend 'plasma-vm-cards-*'
