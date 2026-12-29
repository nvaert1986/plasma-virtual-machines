#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

export LANG=C.UTF-8 QT_QPA_PLATFORM=offscreen; cd /tmp; K=$(which kioclient || which kioclient6)
J=$(plasma-vm internal files-choose /srv/i/d.qcow2); echo "$J" | head -c 300; echo; ID=$(echo "$J" | sed -n 's/.*"id": *"\([^"]*\)".*/\1/p'); plasma-vm internal files-agree $ID
echo "== worker"; time $K --noninteractive ls vmfiles:/$ID/; $K --noninteractive ls vmfiles:/$ID/2/; $K --noninteractive cat vmfiles:/$ID/1/hello.txt; rm -rf /tmp/k; mkdir /tmp/k; $K --noninteractive copy vmfiles:/$ID/2/sudo-bash /tmp/k/; ls -la /tmp/k; cmp /tmp/k/sudo-bash /media/u/root/sudo-bash && echo same
plasma-vm files end
