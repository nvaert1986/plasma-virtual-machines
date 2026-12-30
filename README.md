# Plasma Virtual Machines

Virtual machines for a single laptop or desktop with KDE Plasma. It works directly on QEMU and KVM: no libvirt, no
background service, and no administrator rights for normal use.

> [!WARNING]
> **Beta: use at your own risk.** This is young software that writes to disk images and, when you choose it, to whole
> physical disks. Keep backups of what you cannot lose. It comes without any warranty; see the [licence](#licence).
>
> **Vibe coded.** The code, tests and documentation were written by an AI model (Claude, by Anthropic), directed by the
> maintainer. See [Authors](#authors).

![A running virtual machine in the overview, with the list of virtual machines beside it](screenshots/overview.png)

| | |
|---|---|
| ![The menu Virtual Machine](screenshots/menu.png) | ![The settings of a network card](screenshots/settings-network.png) |
| ![The snapshots of a virtual machine](screenshots/snapshots.png) | ![The serial console of a guest](screenshots/serial-console.png) |

## What it does

| | |
|---|---|
| **Guests** | x86 systems from MS-DOS to current Linux and Microsoft Windows. The wizard proposes hardware that fits the system |
| **Firmware** | BIOS, UEFI, Secure Boot, TPM 2.0 |
| **Screen** | In the window, in full screen or in a window for each screen; follows the size of the window; clipboard, sound, files to the guest |
| **Disks** | qcow2 and raw; larger or more compact later; encryption; speed limits; VirtIO, NVMe, SATA, SCSI, IDE and USB; whole physical disks |
| **Snapshots** | With or without the running state, also automatic; a throwaway start that forgets all changes |
| **Networks** | NAT, an existing bridge, internal networks with VLANs and trunks; packet capture, a simulated bad connection, a mirror port |
| **Copies** | Clones, templates, export to one file; import from VirtualBox, VMware and Hyper-V |
| **Sharing** | Folders, USB devices, serial ports, a smartcard reader |
| **While it runs** | Add or remove disks, network cards, processors, memory and USB devices |
| **Without questions** | Microsoft Windows, Debian and Fedora can install themselves; cloud images with cloud-init |
| **Desktop** | Tray icon, notifications, KRunner, and menus, properties and files of disk images in Dolphin |
| **Command line** | Everything is also in `plasma-vm`, with JSON for scripts |

The application is in English and Dutch.

### Experimental parts

These were tested less than the rest, and can change:

- **PCI cards of the computer for a guest**, and parts of a network card (SR-IOV). One real card was tested, the card
  reader of a laptop; the rest only with cards that QEMU imitates. Graphics and network cards were not tried.
- **3D acceleration** for Linux guests. Only basic drawing was tested, on one Intel and one NVIDIA card. It is off by default,
  because it gives a guest a way to the graphics driver of your computer. Use it for guests that you trust.

## What it does not do

- Manage other computers, clusters or containers. It has no web interface.
- Make backups. A snapshot is inside the disk image, so it is **not a backup**.
- Run beside VirtualBox: both want the processor for themselves. Run the machines of one of them at a time.
- Run guests for ARM or other processors.
- Give Microsoft Windows guests 3D acceleration: there is no driver for it.

More limits are with each subject in the [manual](docs/manual/index.md).

## Requirements

| | |
|---|---|
| Computer | x86-64 with VT-x or AMD-V, switched on in the firmware |
| System | Linux with systemd |
| Qt and KDE Frameworks | Qt 6.8 or newer, KDE Frameworks 6.13 or newer |
| QEMU | 10.0 or newer, with the D-Bus display |
| Always needed | passt, polkit |

Install these for what you want to use:

| For | Program |
|---|---|
| UEFI and Secure Boot | the OVMF firmware (edk2) |
| A TPM 2.0, for Microsoft Windows 11 | swtpm |
| Shared folders | virtiofsd |
| Physical disks, and the files of a guest in Dolphin | UDisks; for the files also FUSE 3 |
| 3D acceleration | QEMU with OpenGL and virglrenderer |
| The screen in another viewer | QEMU with SPICE, and virt-viewer |

Most kernels of distributions have all that is needed. With a kernel of your own, some functions need these options:

| For | Kernel options |
|---|---|
| Everything | `CONFIG_KVM` with `CONFIG_KVM_INTEL` or `CONFIG_KVM_AMD`, `CONFIG_TUN` |
| PCI cards for a guest | `CONFIG_VFIO`, `CONFIG_VFIO_GROUP`, `CONFIG_VFIO_CONTAINER`, `CONFIG_VFIO_PCI`, and an IOMMU |
| Parts of a network card | the same, and `CONFIG_PCI_IOV` |
| vsock | `CONFIG_VSOCKETS`, `CONFIG_VHOST_VSOCK` |

## Installing

There are two packages: `plasma-virtual-machines`, and `plasma-virtual-machines-dolphin-integrations` for the menus and files
in Dolphin. The second one is optional.

The packages are made for the versions of Qt and KDE Frameworks of one distribution release, so take the one that fits yours. After
a large update of Qt, build a package that you made yourself again. When you forget it and Qt changed inside, the application goes on, but
can no longer give all keys to a guest under Wayland.

The packages for Debian and Fedora, the source package for Arch Linux and the source file are with each release.

**Gentoo.** Use the overlay
[plasma-virtual-machines-overlay](https://github.com/nvaert1986/plasma-virtual-machines-overlay); its page says how to add it. Then, as root:

    emerge --ask app-emulation/plasma-virtual-machines

**Arch Linux.** Unpack the source package, and build and install it as your own user:

    tar xf plasma-virtual-machines-*.src.tar.gz
    cd plasma-virtual-machines
    makepkg -si

**Debian 13.** Install the two packages, as root:

    apt install ./plasma-virtual-machines_*.deb ./plasma-virtual-machines-dolphin-integrations_*.deb

**Fedora 45.** The same, as root:

    dnf install ./plasma-virtual-machines-*.rpm

**From source**, without installing anything:

    make run

The packages are built from the file that `make dist VERSION=<version>` makes.

### After installing

1. Add your user to the group `kvm`, as root: `gpasswd -a <user> kvm`. Then log out and in again.
2. Open the application and choose **Help > Check This Computer…**, or run `plasma-vm doctor`. It says what is missing, and how
   to get it.

## The first virtual machine

1. Choose **New**, and choose an ISO file. The application recognises most systems, and fills in fitting hardware.
2. Change what you like: processors, memory, the size of the disk.
3. Start it, and install the system in the window.

Or on the command line:

    plasma-vm create web --iso debian-13-amd64-netinst.iso
    plasma-vm start web

Microsoft Windows is easiest with the ISO file of the VirtIO drivers as a second CD. The
[manual](docs/manual/first-vm.md) has the details, also for [Microsoft Windows](docs/manual/windows.md) and
[old systems](docs/manual/old-systems.md).

Each virtual machine is a folder in `~/VM`, with its settings, disks and snapshots. It keeps running when you close the window.

## What it changes on your computer

Virtual machines run as your own user, each in a systemd unit of its own, with the sandbox of QEMU switched on. The application
opens no network ports by itself, and does not contact the internet. An administrator password is only asked when you choose one of these:

| When you | It |
|---|---|
| Allow a bridge | adds that bridge to `/etc/qemu/bridge.conf` |
| Make a host-only network | makes a network interface through NetworkManager |
| Give a guest a physical disk | opens that disk through UDisks, at each start |
| Give a guest a PCI card | takes the card from its driver at each start, and gives it back afterwards |
| Look at the files of a guest in Dolphin | adds `user_allow_other` to `/etc/fuse.conf`, once |

Settings of a virtual machine from somebody else can name files and devices of your computer. The application asks before the first
start of such a machine. Only agree when you know where it comes from.

## What was tested

| Guests, installed and used | |
|---|---|
| Linux | Debian 13 |
| Microsoft Windows | 11 Pro 24H2, 10 Pro 1709, Server 2025 Standard |
| Older | MS-DOS 6.22, FreeDOS 1.4 |

The settings for other systems follow general experience with QEMU and were not tried with the system itself. Import was tested with
invented machines and with settings that Hyper-V on Server 2025 wrote, and not yet with installed systems of VMware and Hyper-V.
USB was tested with a security key, a network adapter and a memory stick in Debian 13.

| Computer | State |
|---|---|
| Gentoo with Plasma | Developed and tested here, on one laptop with an Intel processor |
| Debian 13, Fedora 45, Arch Linux | Built, installed and started in a container |
| AMD processors and graphics, other desktops than Plasma | Not tested. Reports are welcome |

## Documentation

- The [manual](docs/manual/index.md), also in the menu Help and in [Dutch](docs/manual/nl/index.md)
- [When something fails](docs/manual/problems.md)
- [The command line](docs/manual/command-line.md), and `man plasma-vm`

## Reporting a problem

[Report a problem](https://github.com/nvaert1986/plasma-virtual-machines/issues/new?template=problem.yml) with the form on GitHub. It
says which commands give the versions and the state of your computer. **Read their output first and take out what is private**, such as
names, folders and serial numbers.

## Building and testing

    make build      # a development build in build/dev
    make check      # the unit tests, with AddressSanitizer
    make quality    # clang-tidy, clazy, cppcheck and more

The tests with real guests are described in [tests/itests/README.md](tests/itests/README.md). After a change to a text of the
application, `po/update.sh` brings the translations up to date.

## Authors

- **The maintainer**: direction, design decisions and testing.
- **Claude (Anthropic)**, an AI model: wrote the code, the tests, the documentation and the Dutch translation.

## Credits

This application is a window and a set of tools around the work of others. Thank you to the people behind QEMU, KVM, KDE Frameworks
and Plasma, Qt, passt, swtpm, libosinfo, virtiofsd, virglrenderer, EDK II, SeaBIOS and UDisks. None of their code is copied into this
project; it uses their libraries and starts their programs.

The reader for the settings of Hyper-V machines (`.vmcx`) was written from a description of the file format, for which the source of
[Dissect](https://github.com/fox-it/dissect.hypervisor) was consulted. No code of Dissect is used.

## Trademarks

This is an independent project. It is not affiliated with, endorsed, sponsored or supported by KDE e.V., the QEMU project, Microsoft,
Oracle, Broadcom or any other company or project named here.

KDE is a registered trademark of KDE e.V.; "Plasma" in the name only says for which desktop the application is made. Microsoft Windows,
Hyper-V and MS-DOS are trademarks of the Microsoft group of companies, VirtualBox is a trademark of Oracle, VMware of Broadcom, and
Linux of Linus Torvalds. All names are only used to say what the application works with.

No operating systems, drivers, firmware or product keys come with it. You need your own licence for the systems that you install.

## Licence

GPL-2.0-or-later, see [LICENSES/GPL-2.0-or-later.txt](LICENSES/GPL-2.0-or-later.txt). The description for software centres
(`data/*.metainfo.xml`) is CC0-1.0, see [LICENSES/CC0-1.0.txt](LICENSES/CC0-1.0.txt).
