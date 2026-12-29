#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

export LANG=C.UTF-8; cd /tmp; cp /srv/i/d.qcow2 w.qcow2; qemu-img snapshot -c one w.qcow2
plasma-vm files list w.qcow2 --yes >/dev/null; echo "rc $?"
echo "== writers while open"; qemu-img resize w.qcow2 +1M; echo "resize $?"; qemu-img snapshot -c two w.qcow2; echo "snap $?"; qemu-io -c 'write 0 512' w.qcow2; echo "write $?"
timeout 3 qemu-system-x86_64 -accel tcg -display none -drive file=w.qcow2,if=virtio; echo "vm $?"
echo "== other image on it"; qemu-img create -q -f qcow2 -F qcow2 -b /tmp/w.qcow2 o.qcow2; plasma-vm files list o.qcow2 --yes; echo "rc $?"
echo "== idle end"; plasma-vm files end; export PLASMA_VM_BROWSE_IDLE_SEC=3; plasma-vm files list w.qcow2 2 >/dev/null; sleep 1; losetup -a | wc -l
( cd /media/u/root; sleep 5; echo "busy: $(losetup -a | wc -l)" ); sleep 8; echo "after: $(losetup -a | wc -l) $(systemctl --user is-active plasma-vm-browse-w-*)"; ls /run/user/1000/plasma-virtual-machines/browse/w-*
echo "== crash of the image reader"; unset PLASMA_VM_BROWSE_IDLE_SEC; plasma-vm files list w.qcow2 2 | wc -l; systemctl --user kill -s KILL "plasma-vm-browse-w-*-image.service"; sleep 3; losetup -a | wc -l; mount | grep -c -e media -e browse; plasma-vm files list w.qcow2 2 | wc -l
echo "== crash of the disk"; pkill -KILL -u u qemu-storage-da; sleep 4; losetup -a | wc -l; mount | grep -c -e media -e browse; plasma-vm files list w.qcow2 2 | wc -l
echo "== crash of the unit"; systemctl --user kill -s KILL $(systemctl --user list-units --no-legend 'plasma-vm-browse-w-*' | awk '{print $1}' | grep -v image); sleep 4; losetup -a | wc -l; mount | grep -c -e media -e browse
echo "== twin btrfs"; cp /srv/i/d.qcow2 t.qcow2; plasma-vm files list t.qcow2 5 --yes; plasma-vm files list /srv/i/d.qcow2 5 --yes; echo "rc $?"; plasma-vm files list /srv/i/d.qcow2 2 | wc -l; plasma-vm files end
losetup -a; ls ~/.cache/plasma-virtual-machines/browse
