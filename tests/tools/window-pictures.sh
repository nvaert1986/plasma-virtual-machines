#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Pictures of the windows in the Breeze style, made by functions of windowtest.
#   window-pictures.sh <folder for the pictures> <function>...
cd "$(dirname "$0")/../.." || exit 1
export PVM_PICTURE_DIR=$1 QT_QPA_PLATFORM=offscreen QT_STYLE_OVERRIDE=breeze
export LSAN_OPTIONS=suppressions=$PWD/tests/lsan-window.supp:print_suppressions=0 ASAN_OPTIONS=fast_unwind_on_malloc=0
mkdir -p "$1"; shift
for f in "$@"; do
    (timeout 80 build/dev/bin/windowtest "$f" 2>&1 | grep -E -A3 '^FAIL|^Totals|runtime error|Sanitizer:' | cut -c1-300 | sed "s/^/$f: /") &
done
wait
