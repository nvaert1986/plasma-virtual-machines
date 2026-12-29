#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# Makes a tiny Linux guest from the kernel that runs here: /srv/i/cards.cpio. It writes what cards it finds on its serial port.
# As root. Needs busybox-static and cpio.
set -e
work=$(mktemp -d); version=$(uname -r)
mkdir -p "$work"/{bin,proc,sys,dev,mod}
cp /bin/busybox "$work/bin/busybox"
for module in virtio-iommu libphy mdio mdio_devres i2c-core i2c-algo-bit dca ptp pps_core igb igbvf e1000e hkdf nvme-keyring nvme-auth nvme-core nvme; do
    file=$(find "/lib/modules/$version" -name "$module.ko*" | head -1)
    [ -n "$file" ] || continue
    case $file in *.xz) xz -dc "$file" > "$work/mod/$module.ko" ;; *) cp "$file" "$work/mod/" ;; esac
done
cat > "$work/init" <<'INIT'
#!/bin/busybox sh
/bin/busybox --install -s /bin
export PATH=/bin
mount -t proc p /proc; mount -t sysfs s /sys; mount -t devtmpfs d /dev
for round in 1 2 3 4; do for module in /mod/*.ko; do insmod $module 2>/dev/null; done; done
sleep 1
echo "== guest"
for card in /sys/bus/pci/devices/*; do
    driver=$(readlink $card/driver); echo "card ${card##*/} $(cat $card/vendor) $(cat $card/device) $(cat $card/class) ${driver##*/}"
done
for interface in /sys/class/net/*; do echo "net ${interface##*/} $(cat $interface/address)"; done
for interface in /sys/class/net/e*; do ip link set ${interface##*/} up; done
sleep 3
for interface in /sys/class/net/e*; do echo "carrier ${interface##*/} $(cat $interface/carrier)"; done
[ -b /dev/nvme0n1 ] && { echo passed > /tmp0 2>/dev/null; echo "written by the guest" | dd of=/dev/nvme0n1 bs=512 count=1 conv=sync,fsync 2>/dev/null; echo "nvme written"; }
echo "== ready"
while true; do sleep 1; done
INIT
chmod 755 "$work/init"
(cd "$work" && find . | cpio -o -H newc --quiet) > /srv/i/cards.cpio
cp "/boot/vmlinuz-$version" /srv/i/cards.kernel; chmod 644 /srv/i/cards.*
rm -rf "$work"
# This computer is there to be thrown away: nobody has to type a password in it.
cat > /etc/polkit-1/rules.d/49-cards-test.rules <<'RULE'
polkit.addRule(function(action, subject) {
    if (action.id == "io.github.nvaert1986.plasmavirtualmachines.take-cards" && subject.user == "u") {
        return polkit.Result.YES;
    }
});
RULE
systemctl restart polkit
