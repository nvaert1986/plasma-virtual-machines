# Snapshots

A snapshot keeps a virtual machine as it is now, so that you can go back: before an update, an installation or an
experiment. Take one in the tab **Snapshots** with **Take Snapshot…**.

- With **Keep the running state**, all programs are open again after you go back.
- Without it, only the disks and settings are kept. The guest then starts as after switching it on. The
  QEMU guest agent makes the files whole first; without it, the guest starts as after a power cut.

**Restore…** drops everything that changed since the snapshot. Take another one first when you want to return
to the present state.

## Automatic snapshots

In the settings under **Start and Protection** a virtual machine can make snapshots by itself: before each start, or each hour, day or
week. You choose how many of them stay; older ones are deleted.

- Only snapshots that were made automatically are deleted automatically. Give one another name or description, and it is yours: it stays.
  One that a snapshot of yours follows on stays too.
- Nothing is made while the virtual machine is off and did not change, so a week without use does not push out the useful ones.
- With **each hour**, **day** or **week** a timer of your session does it, also when the application is closed. When the computer was off
  at that moment, it is done once as soon as you are logged in again.
- With less than 10% free on the drive none is made, and a notification says so.
- They have the disks and settings, not the running state. An encrypted virtual machine that is off is left out, because the timer has no
  password.

    plasma-vm set web auto-snapshots day
    plasma-vm set web keep-snapshots 14

## Trying something without keeping it

**Virtual Machine > Start Without Keeping Changes** needs no snapshot. The guest can change what it wants; when it is off
again, its disks, UEFI variables and TPM are as before, also after a crash. A restart inside the guest does not end it.

- While it runs, there are no snapshots, and the size of its disks stays as it is.
- Shared folders, floppy disks and physical disks are **not** protected. The application asks first when the guest can write to one.
- The changes need space on your disk until the virtual machine is off.

## Limits

- **A snapshot is not a backup.** It is inside the disk image. When the image is lost, so are its snapshots.
- Images grow with every snapshot. Deleting one makes room inside the image, not on your disk.
- Raw images and physical disks cannot have snapshots. With a USB device of this computer, or an
  NVMe disk in QEMU 10, the running state cannot be kept.
- The running state belongs to this computer and its version of QEMU. The disks can always be used.
