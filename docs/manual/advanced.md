# Changes and special options

## What changes at once

You can open the settings of a running virtual machine. What the guest can take is changed at once, and the
application says what waits for the next start.

| Hardware | At once |
|---|---|
| Disks | VirtIO, VirtIO SCSI, NVMe and USB, except the disk the guest was started from |
| Network cards | VirtIO, e1000e and vmxnet3; with i440FX all of them |
| Processors | With **Change processors while the virtual machine runs**, switched on before the start |
| Memory | More of it, with **Add memory while the virtual machine runs**, switched on before the start |
| Shared folders | virtiofs, when the guest was started with at least one |
| Limit of the processor time | Always |
| Speed limit of a disk | Always |

Remove a disk in the guest first, as you do with a USB stick.

## The page Advanced

Most virtual machines need none of this.

**Processor Functions** differ from the processor model you chose. *Nested virtualization* lets the
guest run virtual machines itself, as WSL 2 and Hyper-V do. Everything else is for special cases. A function that
your computer does not have is named below the list.

**Functions of Hyper-V** are for Microsoft Windows as the guest. The switch on the page **Processors and Memory** gives it those that every
version since Vista can use, and that make it faster. The list here has the others, each with what it does. Leave them alone
unless you know that you need one. What your processor or your version of QEMU does not have is refused when you start. With two of them, a snapshot cannot keep
the running state; their explanation says so.

**Processors of This Computer**

- *Limit the processor time* keeps a busy guest from slowing down your computer.
- *Only on processors* keeps it on some of them. On a computer with fast and efficient cores, the page says which
  is which. Other programs can still use them too.

**Devices for Special Uses**

- *IOMMU*: for a guest that gives devices to its own virtual machines. Only with Q35. The one of Intel is the safe
  choice. For the one of VirtIO, a Linux guest needs the driver `virtio_iommu` in its initramfs **before** you switch it
  on; otherwise it does not find its disk. In Debian: add `virtio_iommu` to `/etc/initramfs-tools/modules` and run
  `update-initramfs -u`.
- *When the guest hangs*: a watchdog. A program in the guest has to report regularly. In Linux with systemd, set
  `RuntimeWatchdogSec=30` in `/etc/systemd/system.conf`. When the reports stop, the virtual machine is reset, turned off
  or paused, or you are only told. The chipset Q35 always has a watchdog: without a choice here, it resets a guest that
  uses it.
- *VM generation ID, for Microsoft Windows*: tells Microsoft Windows that it was put back to a snapshot or copied.

**Computer as the Guest Sees It**: what the guest reads about its hardware (SMBIOS), for software that is bound to a certain
computer. There are fields for the computer itself (type 1), its firmware (type 0), main board (type 2) and case (type 3),
and free texts of the maker (type 11). Fields that you leave empty keep the values of QEMU. A change can undo the activation of
Microsoft Windows.

**Extra QEMU arguments** are added to the command line without any check. A copied virtual machine
that has them asks for your agreement at its first start.

## The page Special Connections

Everything on this page is off until you switch it on, and takes effect at the next start.

### Another viewer

With **Offer the screen over SPICE** the screen of the virtual machine also opens in a program such as `remote-viewer` (part of
virt-viewer): **Screen > Open in Another Viewer**, or `plasma-vm viewer <name>`. The built-in screen keeps working next to it.

The connection is a file that only you can open. No port is opened, and there is no setting for that: the screen cannot be reached from
another computer. One viewer fits at a time. Clipboard, sound and following the size of the window stay with the built-in screen.

### A channel without a network (vsock)

Programs in the guest and on this computer can talk to each other over vsock, also when the guest has no network. Each virtual machine
has a number, from 3 on, under which this computer finds it. For the guest this computer is number 2. For example, with `socat`:

    socat - VSOCK-CONNECT:5:1234

A Linux guest with systemd 256 or later and an SSH server also takes SSH this way, without a network: `ssh user@vsock/5`. This computer
needs systemd 256 or later for it too. When Debian 13 refuses the connection, it looked for vsock before its driver was there. As root in
the guest, once:

    echo vmw_vsock_virtio_transport >> /etc/initramfs-tools/modules
    update-initramfs -u

Then restart the guest.

The kernel of this computer needs `CONFIG_VHOST_VSOCK`. **Check This Computer** says so when it is missing.

### Shared memory

Virtual machines with the same name of a block share that piece of memory. They need the same size. The guest sees it as a PCI card
with the number `1af4:1110`; the memory is its third region. A program in the guest has to know what to do with it, so this is for
who writes or tests such programs.

- Those guests can influence each other through it.
- The content is gone when the last of them stops.
- A snapshot with the running state is not possible with it.

### A smartcard reader

The guest gets a smartcard reader, with one of these:

- **The card in the reader of this computer**. Both can use the card. This goes through the system database of NSS and only works
  with cards that it knows. To give the guest a real reader, choose it on the page **USB Devices**: that works with every card.
- **Certificates from a folder**. The card then exists only in the files of an NSS database, which is handy to test with. Make one with
  `certutil`, here with certificates that you sign yourself:

        mkdir cards
        certutil -N -d sql:cards --empty-password
        certutil -S -d sql:cards -x -s "CN=Test CA" -n ca -t TC,TC,TC -m 1
        certutil -S -d sql:cards -c ca -s "CN=Log in" -n id-cert -t ,, -m 2
        certutil -S -d sql:cards -c ca -s "CN=Sign" -n signing-cert -t ,, -m 3
        certutil -S -d sql:cards -c ca -s "CN=Encrypt" -n encryption-cert -t ,, -m 4

The guest sees a card of the kind CAC. OpenSC in Linux knows it.
