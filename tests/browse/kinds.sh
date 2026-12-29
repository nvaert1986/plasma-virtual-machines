#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

export LANG=C.UTF-8; cd /srv/i
echo "== no answer"; plasma-vm files list d.qcow2 </dev/null; echo "rc $?"
echo "== partitions"; time plasma-vm files list d.qcow2 --yes; echo "rc $?"
for p in 1 2 3 5; do echo "== part $p"; plasma-vm files list d.qcow2 $p; echo "rc $?"; done
echo "== luks"; echo wrong | plasma-vm files list d.qcow2 4 --password-stdin; echo "rc $?"; echo example123 | plasma-vm files list d.qcow2 4 --password-stdin; echo "rc $?"
echo "== copy"; mkdir -p /tmp/to; plasma-vm files copy d.qcow2 2/ /tmp/to; echo "rc $?"; find /tmp/to | head -20
echo "== units"; systemctl --user list-units --no-legend 'plasma*' | cat; losetup -a; findmnt -no TARGET,OPTIONS -t ext4,vfat,ntfs3,btrfs | grep media
echo "== end"; plasma-vm files end; echo "rc $?"; losetup -a; mount | grep -c -e media -e browse; ls -R /run/user/1000/plasma* ~/.cache/plasma-virtual-machines ~/.local/state/plasma-virtual-machines; sha256sum -c sum
