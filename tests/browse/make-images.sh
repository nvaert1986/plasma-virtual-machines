#!/bin/bash
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

set -e
growpart /dev/vda 1 2>/dev/null || true; resize2fs /dev/vda1 2>/dev/null || true
id u 2>/dev/null || useradd -m -s /bin/bash u
mkdir -p /srv/i; cd /srv/i; rm -f *
truncate -s 900M raw
sgdisk -n1:0:+64M -t1:ef00 -c1:EFI -n2:0:+200M -t2:8300 -c2:root -n3:0:+100M -t3:0700 -c3:data -n4:0:+200M -t4:8309 -c4:secret -n5:0:+200M -t5:8300 -c5:btr raw
l=$(losetup -fP --show raw); udevadm settle; sleep 1; ls ${l}*
mkfs.vfat -n EFI ${l}p1 >/dev/null; mkfs.ext4 -q -L root ${l}p2; mkfs.ntfs -q -Q -L data ${l}p3
echo -n example123 | cryptsetup luksFormat -q --pbkdf pbkdf2 --pbkdf-force-iterations 1000 ${l}p4 -
mkfs.btrfs -q -L btr ${l}p5
for n in 1 3 5; do mkdir -p /mnt/$n; [ $n = 3 ] && ntfs-3g ${l}p3 /mnt/3 || mount ${l}p$n /mnt/$n; echo "hello $n" > /mnt/$n/hello.txt; umount /mnt/$n; done
echo -n example123 | cryptsetup open ${l}p4 sec -; mkfs.ext4 -q /dev/mapper/sec; mount /dev/mapper/sec /mnt/1; echo secret > /mnt/1/s.txt; umount /mnt/1; cryptsetup close sec
mount ${l}p2 /mnt/1; mkdir /mnt/1/etc; echo "root here" > /mnt/1/etc/shadow; chmod 600 /mnt/1/etc/shadow; ln -s /etc/passwd /mnt/1/link; mknod /mnt/1/dev c 1 3; cp /bin/bash /mnt/1/sudo-bash; chmod 4755 /mnt/1/sudo-bash; sync; 
# as after a power cut: the file is copied while it is mounted
echo late > /mnt/1/late.txt; sync; cp raw dirty; umount /mnt/1; losetup -d $l
qemu-img convert -O qcow2 dirty d.qcow2; chmod 644 d.qcow2; rm raw dirty; sha256sum d.qcow2 > sum; chown -R u /srv/i; ls -la
