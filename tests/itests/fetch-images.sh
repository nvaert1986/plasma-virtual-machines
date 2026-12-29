#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Downloads the guest images listed in images.txt and checks them against the recorded
# SHA-256 sums.
#
#   fetch-images.sh <test folder>

set -eu

test_dir=$1
here=$(cd "$(dirname "$0")" && pwd)

if [ ! -d "$test_dir" ]; then
    echo "$test_dir does not exist. Is the test disk mounted?" >&2
    exit 1
fi
mkdir -p "$test_dir/images"

status=0
grep -v '^#' "$here/images.txt" | while read -r sum file url member; do
    [ -n "${url:-}" ] || continue
    target="$test_dir/images/$file"
    if [ -f "$target" ] && echo "$sum  $target" | sha256sum --check --status; then
        echo "$file: present and verified"
        continue
    fi
    echo "$file: downloading"
    curl --fail --location --silent --show-error --output "$target.part" "$url"
    if [ -n "$member" ]; then
        unzip -p "$target.part" "$member" > "$target.unpacked"
        mv "$target.unpacked" "$target.part"
    fi
    if echo "$sum  $target.part" | sha256sum --check --status; then
        mv "$target.part" "$target"
        chmod a-w "$target"
        echo "$file: verified"
    else
        echo "$file: the checksum does not match; the download was removed" >&2
        rm -f "$target.part"
        exit 1
    fi
done || status=1
exit $status
