#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# As root: what must not work, and that nothing was changed by it. Needs whole.sh first, for its VM, and a second drive at 03:00.0.
cd /srv/c || exit; setup=$(find /usr/lib* -name plasma-vm-setup | head -1)
before=$(for d in /sys/bus/pci/devices/*; do readlink "$d/driver"; done | sort)
asuser() { printf '%s\n' "$1" > /srv/refused.sh; bash /srv/c/as-user.sh /srv/refused.sh; }
ask() { echo "\$ $*"; asuser "pkexec $setup take-cards 512 $*; echo rc \$?"; }
echo "== the drive is mounted"; mkfs.ext4 -qF /dev/nvme0n1; mount /dev/nvme0n1 /mnt; ask card=0000:03:00.0=1b36:0010
umount /mnt; echo "== and part of a device mapper"; dmsetup create cardstest --table "0 1000 linear /dev/nvme0n1 0"; ask card=0000:03:00.0=1b36:0010; dmsetup remove cardstest
echo "== the board, the screen, the drive of the system, another card"
ask card=0000:00:1f.2=8086:2922; ask card=0000:00:01.0=1234:1111; ask card=0000:00:07.0=1af4:1042; ask card=0000:02:00.0=8086:ffff
echo "== one of two is wrong: nothing is taken"; ask card=0000:02:00.0=8086:10d3 card=0000:00:1f.2=8086:2922
echo "== no card at all"; ask card=../../etc=8086:10d3; ask card=0000:02:00.0=8086:10d3=x; ask part=0000:01:00.0=8086:10c9=2=01:00:00:00:00:01; ask "'card=0000:02:00.0=8086:10d3 '"
echo "== not divisible"; ask part=0000:02:00.0=8086:10d3=2=-
echo "== the port is off"; ip link set enp1s0 down; ask part=0000:01:00.0=8086:10c9=2=52:54:00:00:00:01; ip link set enp1s0 up
echo "== without pkexec"; asuser "$setup take-cards 512 card=0000:02:00.0=8086:10d3; echo rc \$?"
"$setup" take-cards 512 card=0000:02:00.0=8086:10d3; echo "rc $?"
[ "$before" = "$(for d in /sys/bus/pci/devices/*; do readlink "$d/driver"; done | sort)" ] && echo "NOTHING CHANGED"
echo "== no administrator"; mv /etc/polkit-1/rules.d/49-cards-test.rules /root/; systemctl restart polkit; sleep 1
asuser "timeout 30 plasma-vm start whole --yes"; mv /root/49-cards-test.rules /etc/polkit-1/rules.d/; systemctl restart polkit; sleep 1
echo "== the session ends"; asuser "plasma-vm start whole --yes"; readlink /sys/bus/pci/devices/0000:02:00.0/driver; loginctl terminate-user u; sleep 4
readlink /sys/bus/pci/devices/0000:02:00.0/driver; pgrep -c qemu-system; systemctl list-units --all --no-legend 'plasma-vm-cards-*'
