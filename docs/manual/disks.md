# Disks

The page **Drives** of the settings has the disks, CD drives and floppy drives.

## Make a disk larger

Choose the disk and **Grow…**. The disk is larger at once and this cannot be undone. The guest then
has to use the new space: in Microsoft Windows with Disk Management, in Linux with `growpart` and `resize2fs`, or with the
partition editor.

## Make an image take less space

The image of a disk grows as the guest writes. When the guest deletes files, the space comes back by itself if the option
**Discard** of the disk is on and the guest tells which blocks are free. Microsoft Windows does that every week, and most Linux systems
too (`fstrim`).

For an image that is still larger than its content, shut the virtual machine down and choose **Virtual Machine > Disk
Images… > Make Smaller**. The application makes a copy without the empty space, compares it with the old one, and puts it in
its place. There has to be room for that copy.

- Let the guest free its space first: `fstrim -av` in Linux, **Optimize** in the properties of the drive in Microsoft Windows.
- Delete the snapshots first, because they are inside the image.
- The disk of a linked clone gets the whole content this way. It takes more space then, and no longer needs the original.
- An original with linked clones cannot do this.

## Move a disk to another drive

**Virtual Machine > Disk Images… > Move…** puts the image in another folder. The old file goes when the new one has been
compared with it. Choose the folder of the virtual machine to bring the image back.

    plasma-vm disk compact web
    plasma-vm disk move web disk1 /mnt/large

## Encrypted disks

A disk can be encrypted when you make it: **Encrypt the disk with a password** in the wizard, in **Add > New Disk…**
and in **Add > Copy of a Disk Image…**. A disk that is there already is encrypted by adding a copy of it and removing the old
one. Its old file stays, readable, until you delete it.

- **Nobody can read the disk without the password, and there is no way to find it again.** Keep it in a safe place, such
  as a password manager.
- All encrypted disks of one virtual machine have the same password. It is asked at each start, and before a snapshot, a
  copy or another change of a virtual machine that is off.
- *Remember it in KWallet* keeps the password in the wallet of Plasma. Without that, such a virtual machine cannot start at
  login, because nobody is there to answer.
- The choice **Password…** on the page Drives sets another one while the virtual machine is off. The old one then opens
  nothing any more. When that was interrupted, set the same new password once more. Copies that you made before keep the password that they had.
- The content is encrypted, and so are its size on the inside, the snapshots, and the memory of the guest in
  a snapshot with the running state. **Readable stay**: the settings, the UEFI variables, the contents of the TPM, the logs, the
  picture of the screen beside a snapshot, and what a program prints on a serial or parallel port. While the virtual machine runs, its memory is in the memory of
  your computer, and can come into the swap space.
- Each start, and each other check of the password, takes about a second longer. One processor core encrypts and decrypts
  roughly 900 MiB in a second, so only a very fast disk becomes slower.
- A clone is encrypted with the same password, and so is an exported file. A linked clone is not possible.

In a terminal, the password is asked there. A script gives it on the standard input, with the new one on a second line
for `disk password`:

    plasma-vm disk add web --create 40G --encrypt
    plasma-vm disk password web
    plasma-vm start web --password-stdin < file-only-you-can-read
    plasma-vm start web --remember

## Looking at the files on a disk

**Virtual Machine > Browse Files…** opens the disk of a virtual machine that is off in Dolphin, to look at files and to copy them out. With more
than one disk or with snapshots it first asks which one, so you can also get a file back from a snapshot. In Dolphin the same is in
the menu of a disk image. It needs the package `plasma-virtual-machines-dolphin-integrations`, UDisks and FUSE 3.

- **Nothing on the disk changes.** A guest that was not shut down well is repaired in a temporary copy.
- **Only open what you trust.** The kernel of your computer reads the file systems, and an image that somebody made for it could attack
  your computer that way. The application asks once for each disk.
- The first time, an administrator has to agree that UDisks may use the disk. That adds the line `user_allow_other` to `/etc/fuse.conf`.
- ext4, Btrfs, XFS, F2FS, FAT, exFAT, NTFS and CD file systems open when your kernel knows them. LVM, RAID and ReFS do not.
- LUKS asks for its passphrase, and BitLocker for its password or recovery key. For a BitLocker partition without a password, as Microsoft Windows 11
  makes them, it takes cryptsetup 2.8.
- The rights of the guest count: what only its administrator may read, you cannot read either.
- Ten minutes after the last use, the disk closes by itself. When you start the virtual machine sooner, it closes at once; when a program still
  uses a file, the application asks first.

On a terminal, also with a key file:

    plasma-vm files list web
    plasma-vm files list web 2/etc --snapshot "before the update"
    plasma-vm files copy web 2/etc/fstab ~/Documents
    plasma-vm files list office 3 --key-file key.BEK
    plasma-vm files end

## Speed limits

**Speed limit** on the page Drives keeps a busy disk from slowing down the rest of your computer, or shows how a guest
does with a slow disk. The limit is a number of MiB in a second, a number of operations in a second, or both; for reading and
writing together or apart. A change counts at once, also while the virtual machine runs.

    plasma-vm disk set web disk0 limit 100M
    plasma-vm disk set web disk0 limit-write-ops 500
    plasma-vm disk set web disk0 limit none

## Connections

| Connection | When |
|---|---|
| VirtIO, VirtIO SCSI | Linux, and Microsoft Windows with drivers. The fastest |
| NVMe | Works without drivers in recent systems. With QEMU 10, the running state cannot be kept in a snapshot |
| SATA | Works everywhere since Microsoft Windows Vista |
| IDE, LSI Logic | Old systems, and images from other programs |
| USB | A stick |

**An installed system may not start when you change the connection of its disk**, because it has no
driver for the new one. For Microsoft Windows: add a small second disk with the new connection first, let Microsoft Windows install
the driver, and then change the first one.

## Disks from VirtualBox, VMware and Hyper-V

Choose **Copy an existing disk image** in the wizard, or **Add > Copy of a Disk Image…** in the settings. VDI, VMDK, VHD,
VHDX, qcow2 and raw files work. The original is not changed. Use the same firmware (BIOS or UEFI) as before.

The wizard asks under **Connection until now** how the disk was connected in the other program. Choose the same, because the system on
it often has no driver for another connection. In virt-manager, "VirtIO" is VirtIO Block. When you do not know it, leave it at **I do
not know**: Microsoft Windows then gets SATA or IDE. On the command line it is `--disk-bus`:

    plasma-vm create old-pc --os win10 --import old-pc.vmdk --disk-bus sata

## Whole physical disks

**Add > Physical Disk…** gives the virtual machine a disk of this computer. **The guest can change and erase
everything on it.** Disks that are in use here cannot be chosen.

- The password of an administrator is asked at every start.
- When another disk is in its place, the virtual machine does not start.
- Your computer cannot mount the disk while the virtual machine runs.
- Snapshots do not work with a physical disk.
