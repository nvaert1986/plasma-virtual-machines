#!/bin/sh
# Runs in the guest, once, while the image is made.
set -eu
export DEBIAN_FRONTEND=noninteractive
growpart /dev/vda 1 || true
resize2fs /dev/vda1
apt-get -q update
apt-get -q install -y --no-install-recommends \
    xserver-xorg-core xserver-xorg-input-libinput xinit x11-xserver-utils x11-utils openbox xclip xterm \
    labwc wl-clipboard xwayland wlr-randr \
    kbd spice-vdagent qemu-guest-agent dbus-user-session libpam-systemd alsa-utils
id tester > /dev/null 2>&1 || useradd -m -s /bin/bash tester
usermod -aG audio,video,input,render tester
apt-get clean
rm -rf /var/lib/apt/lists/*
systemctl daemon-reload
fstrim -av || true
sync
