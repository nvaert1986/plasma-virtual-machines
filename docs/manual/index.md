# Manual

Plasma Virtual Machines runs other operating systems in a window of your computer. This manual says how to
do the most common things.

- [The first virtual machine](first-vm.md): from an ISO file to a running system
- [Microsoft Windows](windows.md): Microsoft Windows 10, 11 and Server, with their drivers, also without questions
- [Old systems](old-systems.md): MS-DOS to Microsoft Windows 8.1
- [Screen, keyboard and sound](screen.md): also typing a text into the guest
- [Networks](networks.md): NAT, bridges, internal networks and VLANs
- [Disks](disks.md): larger disks, encryption, speed limits, other connections, disks from VirtualBox and whole physical disks
- [Sharing](sharing.md): clipboard, folders and USB devices
- [Cards and 3D](cards.md): a PCI card or a part of one for the guest, and drawing with the graphics card
- [In the file manager](dolphin.md): menus, properties and marks in Dolphin
- [Snapshots](snapshots.md)
- [Copies and clones](copies.md): templates, and machines of VirtualBox, VMware and Hyper-V
- [Changes while it runs and special options](advanced.md)
- [The command line](command-line.md)
- [When something fails](problems.md)

## Words in this manual

| Word | What it means |
|---|---|
| Virtual machine, VM | A computer that exists only as a program and some files |
| Guest | The operating system inside a virtual machine |
| Image | A file that is the disk of a virtual machine |
| VirtIO | Disks, network cards and more that are made for virtual machines, and faster than imitations of real ones |

## Where everything is

Each virtual machine has a folder in `~/VM`, with its settings (`vm.json`), disks, snapshots and logs. Copy
the folder to make a backup, while the virtual machine is off. The application then asks what to do with
the copy, because two virtual machines cannot have the same identity.

A virtual machine goes on when you close the window. It stops when you log out, unless your
user may keep programs running (`loginctl enable-linger`).
