#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# usage: po/update.sh [--check]
#
# Takes new and changed texts of the source into the translations. A changed text is marked "fuzzy" and
# shows in English until somebody looks at it. With --check nothing is written, and the script fails when a
# translation misses a text (LNG-2).
set -eu
cd "$(dirname "$0")/.."
podir=$(mktemp -d)
trap 'rm -rf "$podir"' EXIT
XGETTEXT="xgettext --copyright-holder=The_plasma-virtual-machines_authors --package-name=plasma-virtual-machines --from-code=UTF-8 -C --kde \
 -ci18n -ki18n:1 -ki18nc:1c,2 -ki18np:1,2 -ki18ncp:1c,2,3 -kki18n:1 -kki18nc:1c,2 -kki18np:1,2 -kki18ncp:1c,2,3 --no-wrap --add-location=file"
export XGETTEXT podir
sh Messages.sh
failed=0
for translation in po/*/plasma-virtual-machines.po; do
    if [ "${1:-}" = --check ]; then
        msgmerge --quiet --no-wrap --add-location=file -o "$podir/merged.po" "$translation" "$podir/plasma-virtual-machines.pot"
        missing=$(msgattrib --no-obsolete --untranslated "$podir/merged.po" | grep -c '^msgid "..*' || true)
        fuzzy=$(msgattrib --no-obsolete --only-fuzzy "$podir/merged.po" | grep -c '^msgid ' || true)
        msgfmt --check-format --check-header -o /dev/null "$translation" || failed=1
        if [ "$missing" -gt 0 ] || [ "$fuzzy" -gt 0 ]; then
            echo "$translation: $missing texts without a translation, $fuzzy to look at" >&2
            failed=1
        fi
    else
        msgmerge --quiet --update --backup=none --no-wrap --add-location=file "$translation" "$podir/plasma-virtual-machines.pot"
        msgattrib --no-obsolete --no-wrap --add-location=file -o "$translation" "$translation"
        printf '%s: ' "$translation"
        msgfmt --statistics -o /dev/null "$translation"
    fi
done
exit $failed
