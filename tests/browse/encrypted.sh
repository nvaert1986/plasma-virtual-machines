#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

export LANG=C.UTF-8; cd /tmp; cp /srv/i/d.qcow2 a.qcow2
v() { echo "\$ plasma-vm $*"; plasma-vm "$@"; echo "rc $?"; }
plasma-vm stop enc --force >/dev/null 2>&1; plasma-vm delete enc --yes >/dev/null 2>&1; cp -f /srv/i/d.qcow2 a.qcow2
echo "== encrypted"; echo example-long-1 | plasma-vm create enc --import a.qcow2 --encrypt --nic none --memory 256M --password-stdin | tail -2
v files list enc --yes </dev/null; echo wrong-password | plasma-vm files list enc --yes --password-stdin; echo example-long-1 | plasma-vm files list enc 2 --password-stdin | tail -3
for u in $(systemctl --user list-units --no-legend 'plasma-vm-browse*' | awk '{print $1}'); do systemctl --user show $u -p ExecStart | cut -c1-600; tr '\0' ' ' < /proc/$(systemctl --user show $u -p MainPID --value)/environ | grep -c example-long; done; ps axww | grep -c 'example-lon[g]'
v files end; losetup -a; ls ~/.cache/plasma-virtual-machines/browse
