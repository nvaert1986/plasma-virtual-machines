#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Builds the Arch Linux package and tries it as a normal user, in clean containers (PKG-1 to PKG-3):
#
#   packaging/test/arch.sh <version> <empty work folder> [<tag or commit, default v<version>>]
#
# Needs podman. A virtual machine runs in full emulation; KVM is not used. CPUS=<list> pins the build.
set -eu
[ $# -ge 2 ] || { sed -n '5,9p' "$0"; exit 2; }
version=$1
work=$(mkdir -p "$2" && cd "$2" && pwd)
root=$(cd "$(dirname "$0")/../.." && pwd)
cpus=${CPUS:-0-$(($(nproc --all) - 1))}
name=pvm-packagetest
image=docker.io/library/archlinux:latest

make -s -C "$root" dist VERSION="$version" REF="${3:-v$version}"
cp "$root/build/dist/plasma-virtual-machines-$version.tar.gz" "$root/packaging/arch/PKGBUILD" "$work/"
sum=$(sha256sum "$work/plasma-virtual-machines-$version.tar.gz" | cut -d' ' -f1)
sed -i "s/^sha256sums=.*/sha256sums=('$sum')/" "$work/PKGBUILD"
rm -f "$work"/*.pkg.tar.zst "$work"/*.src.tar.gz

podman run --rm -v "$work:/work" "$image" taskset -c "$cpus" nice -n 19 sh -ec '
    pacman -Syu --noconfirm --needed base-devel namcap > /dev/null 2>&1
    useradd -m builder
    echo "builder ALL=(ALL) NOPASSWD: ALL" > /etc/sudoers.d/builder
    cp -r /work /home/builder/work
    chown -R builder /home/builder/work
    su builder -c "cd ~/work && makepkg -s --noconfirm" > /work/makepkg.log 2>&1
    # What is given to others: the source and the PKGBUILD in one file. Built here from that file itself.
    su builder -c "cd ~/work && makepkg --allsource" >> /work/makepkg.log 2>&1
    su builder -c "mkdir ~/given && tar xf ~/work/*.src.tar.gz -C ~/given && cd ~/given/plasma-virtual-machines && makepkg --verifysource" >> /work/makepkg.log 2>&1
    cp /home/builder/work/*.pkg.tar.zst /home/builder/work/*.src.tar.gz /work/
    namcap /work/PKGBUILD /work/*.pkg.tar.zst'

# The user database and the bus of Arch do not work in a container without rights, so the session of the
# user is made by hand (session.sh), with the other bus daemon.
podman rm -f "$name" > /dev/null 2>&1 || true
podman run --name "$name" -v "$work:/work:ro" "$image" sh -ec '
    sed -i "/^NoExtract.*man/d" /etc/pacman.conf
    pacman -Syu --noconfirm > /dev/null 2>&1
    pacman -U --noconfirm /work/*.pkg.tar.zst > /dev/null 2>&1
    pacman -S --noconfirm --needed man-db swtpm edk2-ovmf virtiofsd > /dev/null 2>&1
    pacman -Rdd --noconfirm dbus-broker-units > /dev/null 2>&1
    pacman -S --noconfirm dbus-daemon-units > /dev/null 2>&1
    useradd -m user
    pacman -Q plasma-virtual-machines plasma-virtual-machines-dolphin-integrations'
podman commit -q "$name" "localhost/$name" > /dev/null
podman rm -f "$name" > /dev/null
podman run -d --name "$name" --systemd=always --device /dev/net/tun -v "$root/packaging/test:/test:ro" "localhost/$name" /usr/lib/systemd/systemd > /dev/null
trap 'podman rm -f -t 1 "$name" > /dev/null 2>&1; podman rmi "localhost/$name" > /dev/null 2>&1' EXIT
sleep 4
podman exec -d "$name" sh /test/session.sh
sleep 4
podman exec -u user "$name" sh /test/use.sh
podman exec "$name" sh -ec '
    # The application stays whole without the plugins, and nothing of them stays behind (DOL-29).
    pacman -R --noconfirm plasma-virtual-machines-dolphin-integrations > /dev/null 2>&1
    ! find /usr -name "*plasmavirtualmachinesmenu*" -o -name "*plasmavirtualmachinesoverlay*" -o -name "emblem-plasma-virtual*" | grep .
    plasma-vm version > /dev/null
    pacman -R --noconfirm plasma-virtual-machines > /dev/null 2>&1
    test -f /home/user/VM/first/vm.json
    ! ls /usr/bin/plasma-v* /usr/lib/plasma-vm* 2> /dev/null'
echo "The package passed."
