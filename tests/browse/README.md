# Browse Files with the real UDisks

UDisks makes loop devices and mounts for everybody, so this never runs on a desktop (TST-46). It runs in a guest that can be thrown away:

1. Build for Debian 13 in a container (`cmake --install` with `DESTDIR`), and copy the result into a Debian 13 guest.
2. In the guest: `udisks2`, `fuse3`, `qemu-utils`, `qemu-system-x86`, `cryptsetup`, `ntfs-3g`, `btrfs-progs`, `kde-cli-tools`, an ordinary user `u`,
   `user_allow_other` in `/etc/fuse.conf`, and the image of `make-images.sh` in `/srv/i`.
3. `as-user.sh <script>` runs a script as that user in a session at the screen, because UDisks only trusts somebody who sits there.

| Script | What it looks at |
|---|---|
| `kinds.sh` | Each file system, LUKS with a wrong and a right passphrase, copying, and that nothing is left |
| `ends.sh` | Writers while it is open, the end after the last use, programs that are killed, and a copy of a Btrfs file system |
| `machines.sh` | A VM: snapshots, its start while files are open, and an image that runs |
| `encrypted.sh` | An encrypted disk, and that its password is nowhere |
| `worker.sh` | `vmfiles:/` through KIO |
