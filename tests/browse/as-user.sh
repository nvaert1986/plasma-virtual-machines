#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# usage: as-user.sh <script>; runs it as u in a session at the screen
mkdir -p /srv/t; cp "$1" /srv/t/run.sh; chmod 755 /srv/t /srv/t/run.sh; rm -f /srv/t/out; touch /srv/t/out; chown u /srv/t/out
systemctl stop getty@tty1
systemd-run -q --wait -p User=u -p PAMName=login -p TTYPath=/dev/tty1 -p StandardInput=tty -p StandardOutput=tty -p UtmpIdentifier=tty1 bash -c 'bash /srv/t/run.sh > /srv/t/out 2>&1'
cat /srv/t/out
