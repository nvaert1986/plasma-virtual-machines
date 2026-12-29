#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# As the user in the container: the installed programs, a virtual machine in emulation, and the window.
set -eu
export XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus QT_QPA_PLATFORM=offscreen
cd
# Without KVM the outcome is "something is missing"; nothing else may be.
plasma-vm doctor > doctor.txt || true
cat doctor.txt
[ "$(grep -c '^\[error\]' doctor.txt)" -le 1 ]
! grep '^\[error\]' doctor.txt | grep -v KVM
plasma-vm create first --disk 1G --accel tcg --cpu max --video virtio --nic passt --memory 256M
timeout 60 plasma-vm start first
timeout 20 plasma-vm screenshot first screen.png
test -s screen.png
timeout 30 plasma-vm stop first --force
status=0
timeout 8 plasma-virtual-machines > window.txt 2>&1 || status=$?
[ "$status" = 124 ] || { cat window.txt; echo "The window did not stay open: $status"; exit 1; }
man -w plasma-vm
