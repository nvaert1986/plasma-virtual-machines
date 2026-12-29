#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Installs the packages for Debian or Fedora in a clean container, tries them as a normal user, and removes them (PKG-1 to PKG-3):
#
#   packaging/test/installed.sh <debian|fedora> <folder with the packages>
#
# Needs podman. A virtual machine runs in full emulation; KVM is not used.
set -eu
[ $# -eq 2 ] || { sed -n '5,9p' "$0"; exit 2; }
kind=$1
work=$(cd "$2" && pwd)
root=$(cd "$(dirname "$0")/../.." && pwd)
name=pvm-installtest-$kind
case $kind in
debian)
    image=docker.io/library/debian:trixie
    install='export DEBIAN_FRONTEND=noninteractive; rm -f /etc/dpkg/dpkg.cfg.d/docker; apt-get update -qq > /dev/null
        apt-get install -y -qq /work/*.deb systemd dbus-daemon man-db > /dev/null 2>&1
        dpkg-query -W "plasma-virtual-machines*"'
    remove='export DEBIAN_FRONTEND=noninteractive; apt-get purge -y -qq'
    ;;
fedora)
    image=registry.fedoraproject.org/fedora:45
    install='sed -i "/^tsflags/d" /etc/dnf/dnf.conf; rm -f /etc/rpm/macros.image-language-conf
        dnf -q -y install $(ls /work/*.x86_64.rpm | grep -v debug) systemd dbus-daemon man-db util-linux > /dev/null 2>&1
        rpm -q plasma-virtual-machines plasma-virtual-machines-dolphin-integrations'
    remove='dnf -q -y remove'
    ;;
*) echo "debian or fedora" >&2; exit 2 ;;
esac

podman rm -f "$name" > /dev/null 2>&1 || true
podman run --name "$name" -v "$work:/work:ro" "$image" sh -ec "$install; useradd -m user"
podman commit -q "$name" "localhost/$name" > /dev/null
podman rm -f "$name" > /dev/null
trap 'podman rm -f -t 1 "$name" > /dev/null 2>&1; podman rmi "localhost/$name" > /dev/null 2>&1' EXIT
podman run -d --name "$name" --systemd=always --device /dev/net/tun -v "$root/packaging/test:/test:ro" "localhost/$name" /usr/lib/systemd/systemd > /dev/null
sleep 4
podman exec -d "$name" sh /test/session.sh
sleep 4
podman exec -u user "$name" sh /test/use.sh
podman exec "$name" sh -ec "
    # The application stays whole without the plugins, and nothing of them stays behind (DOL-29).
    $remove plasma-virtual-machines-dolphin-integrations > /dev/null 2>&1
    ! find /usr -name '*plasmavirtualmachinesmenu*' -o -name '*plasmavirtualmachinesoverlay*' -o -name 'emblem-plasma-virtual*' | grep .
    plasma-vm version > /dev/null
    $remove plasma-virtual-machines > /dev/null 2>&1
    test -f /home/user/VM/first/vm.json
    ! ls /usr/bin/plasma-v* /usr/libexec/plasma-vm* 2> /dev/null"
echo "The packages for $kind passed."
