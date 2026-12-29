#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# As the user u: cards in other kinds of VMs. A drive on which the guest writes, a guest with an IOMMU of its own, and the old chipset.
export LANG=C.UTF-8
kernel() {
    python3 -c '
import json, os, sys
path = sys.argv[2]
config = json.load(open(path))
config["extraArgs"] = ["-kernel", "/srv/i/cards.kernel", "-initrd", "/srv/i/cards.cpio", "-append", "console=ttyS1 intel_iommu=on",
                       "-chardev", "file,id=out,path=" + os.environ["HOME"] + "/" + sys.argv[1] + ".out", "-device", "isa-serial,chardev=out"]
json.dump(config, open(path, "w"))' "$1" "$(find ~ -path "*/$1/vm.json" | head -1)"
}
# usage: try <name> <card> [<setting> <value>]
try() {
    name=$1; card=$2
    echo "== $name"
    plasma-vm stop "$name" --force >/dev/null 2>&1; plasma-vm delete "$name" --yes >/dev/null 2>&1; rm -f ~/"$name".out
    plasma-vm create "$name" --disk 1G --nic none --memory 256M --firmware bios >/dev/null
    [ -z "$3" ] || plasma-vm set "$name" "$3" "$4" --yes 2>&1 | tail -3
    plasma-vm card add "$name" "$card" --yes 2>&1 | tail -3
    kernel "$name"; plasma-vm start "$name" --yes
    for _ in $(seq 60); do grep -q '== ready' ~/"$name".out 2>/dev/null && break; sleep 1; done
    sed -n '/== guest/,$p' ~/"$name".out | grep -E '10d3|10c9|^net e|carrier|0x0108|nvme'
    plasma-vm stop "$name" --force >/dev/null; sleep 1
    echo "back at $(basename "$(readlink "/sys/bus/pci/devices/0000:$card/driver")")"
}
try drive 03:00.0
# Two functions in one group cannot be used with an IOMMU in the guest, and a card with one function can.
try viommu 02:00.0 iommu intel
try intel 01:00.0 iommu intel
try virtio 01:00.0 iommu virtio
try old 02:00.0 machine i440fx
