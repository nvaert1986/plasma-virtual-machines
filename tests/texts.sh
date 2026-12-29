#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# The system of Microsoft has its full name in every text for the user (WIN-20). What has to be typed after
# --unattended is the name of the edition as the ISO file has it.
#
#   texts.sh <source folder>

set -u
cd "${1:?usage: texts.sh <source folder>}" || exit 2

found=$(grep -rnE 'i18n' src --include='*.cpp' --include='*.h' | sed 's/Microsoft Windows//g' | grep -E '"[^"]*\bWindows\b'
    grep -rnE 'Windows' docs/manual README.md | sed -e 's/Microsoft Windows//g' -e 's/--unattended "Windows[^"]*"//g' | grep -E '\bWindows\b')
if [ -n "$found" ]; then
    echo "Write Microsoft Windows here:"
    echo "$found"
    exit 1
fi
