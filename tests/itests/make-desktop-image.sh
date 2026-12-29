#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Makes debian-13-desktop.qcow2 in $PVM_TEST_DIR/images: the guest image with a small X11 desktop, a
# small Wayland desktop and the guest agents. Needs the first image of images.txt and the network.
#
#   make-desktop-image.sh
#
# Environment: as run-one.sh.

set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
export PVM_TEST_DIR="${PVM_TEST_DIR:-/mnt/vm2/plasma-virtual-machines}"
export PVM_TEST_IMAGE="${PVM_TEST_IMAGE:-$(awk '!/^#/ && NF { print $2; exit }' "$here/images.txt")}"
if [ -n "${PVM_TEST_LOCK:-}" ]; then
    exec 9< "$PVM_TEST_LOCK"
    flock -s 9
fi
exec "${PVM_BUILD_DIR:-$root/build/dev}/bin/itest-desktop-image" "$here/desktop" "$PVM_TEST_DIR/images/debian-13-desktop.qcow2"
