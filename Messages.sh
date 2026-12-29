#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Extracts the translatable messages, following the KDE convention: the translation
# tooling sets $XGETTEXT and $podir and runs this script from the source root.
# po/update.sh does it without that tooling.
menus=$(mktemp -d) || exit 1
trap 'rm -rf "$menus"' EXIT
mkdir -p "$menus/src/app"
# The titles of the menus, as calls that xgettext knows.
sed -n 's|.*<text context="\([^"]*\)">\(.*\)</text>.*|i18nc("\1", "\2");|p' src/app/plasma-virtual-machinesui.rc \
    | sed 's|&amp;|\&|g' > "$menus/src/app/menus.cpp"
$XGETTEXT $(find src -name '*.cpp' -o -name '*.h' | LC_ALL=C sort) -D . -D "$menus" src/app/menus.cpp -o "$podir/plasma-virtual-machines.pot"
