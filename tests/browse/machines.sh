#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

export LANG=C.UTF-8; cd /tmp; for i in one two; do plasma-vm stop $i --force >/dev/null 2>&1; plasma-vm delete $i --yes >/dev/null 2>&1; done
v() { echo "\$ plasma-vm $*"; plasma-vm "$@" 2>&1 | tail -4; echo "rc ${PIPESTATUS[0]}"; }
cp -f /srv/i/d.qcow2 a.qcow2
v create one --import a.qcow2 --nic none --memory 256M --firmware bios
v snapshot take one before
v files list one --yes
v files list one 2 --snapshot before --yes
v files end
echo "== start closes what nobody uses"; plasma-vm files list one 2 >/dev/null; v start one; losetup -a | wc -l
v files list one; v stop one --force
echo "== start with somebody in the folder"; plasma-vm files list one 2 > /dev/null; (cd /media/u/root; sleep 7) & sleep 0.5; v start one </dev/null; v snapshot take one second; v start one --yes; losetup -a | wc -l; v stop one --force; wait
losetup -a; ls ~/.cache/plasma-virtual-machines/browse; mount | grep -c media
