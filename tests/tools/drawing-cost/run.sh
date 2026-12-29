#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
# $1: runtime folder of the guest. Each program in turn, three rounds, on a KWin of its own.
B=$(dirname "$0"); H=$(mktemp -d); sock=pvm-bench-$$
export HOME=$H XDG_CONFIG_HOME=$H XDG_CACHE_HOME=$H
env -u WAYLAND_DISPLAY -u DISPLAY -u QT_QPA_PLATFORM setpriv --pdeathsig TERM kwin_wayland --virtual --no-lockscreen --width 2560 --height 1440 --socket $sock > /dev/null 2>&1 & k=$!
for i in $(seq 50); do [ -S $XDG_RUNTIME_DIR/$sock ] && break; sleep 0.1; done
export WAYLAND_DISPLAY=$sock QT_QPA_PLATFORM=wayland
for round in 1 2; do
  $B/bench-old "$1" 0 "0.4.0 shrink" 2>/dev/null
  $B/bench-new "$1" 0 "new   shrink" 2>/dev/null
  $B/bench-new "$1" 2 "new   steps " 2>/dev/null
  $B/bench-new "$1" 3 "new   real  " 2>/dev/null
  $B/bench-new "$1" 1 "new   fit   " 2>/dev/null
done
kill $k; rm -rf "$H"
