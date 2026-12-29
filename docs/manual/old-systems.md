# Old systems

Choose the right system in the wizard. It then gets hardware from its own time, for which it has drivers.

| System | Hardware it gets |
|---|---|
| Microsoft Windows 8, 8.1, Server 2012 | Q35, UEFI with Secure Boot, SATA, Intel E1000 |
| Microsoft Windows Vista, 7, Server 2008 | Q35, BIOS, SATA, Intel E1000 |
| Microsoft Windows XP, Server 2003 | i440FX, IDE, Realtek RTL8139, AC97 sound |
| Microsoft Windows 95, 98, ME, NT 4 | i440FX, IDE, AMD PCnet, Cirrus Logic graphics, Sound Blaster 16 (ME: AC97), a Pentium, a floppy drive |
| MS-DOS, Microsoft Windows 1 to 3.11 | The same |

A 32-bit Microsoft Windows always gets a BIOS, because the UEFI firmware is a 64-bit one.

## Floppy disks

The systems up to Microsoft Windows NT 4 have a floppy drive. For others, the page **Drives** of the settings adds one, with the
machine type i440FX only. In the overview,
or with `plasma-vm floppy insert`, you change the disk while the guest runs. That is how you
install a system from several floppies.

## Other cards

The settings offer more old hardware than the wizard chooses by itself:

| Hardware | For |
|---|---|
| QXL (display adapter) | Microsoft Windows XP and 7, with the driver from the SPICE guest tools. It has more resolutions than the standard adapter |
| Digital 21143 (Tulip), Intel 82559 | Systems of the late nineties that have a driver for them |
| NE2000 for PCI, NE2000 for ISA | MS-DOS and early Microsoft Windows. Nearly every old system knows it |
| Intel 82576 | Later systems, and tests of network functions |
| AdLib, Gravis Ultrasound | Games and music programs for MS-DOS. The Ultrasound is at address 240, interrupt 5, and does not go together with the NE2000 for ISA |

## Printing

**Parallel port** on the page **Ports** gives the guest a port LPT1. What it prints goes to the file `parallel.prn` in the
folder of the virtual machine, one print after another. Choose a simple text printer in the guest to get readable text, or
a PostScript printer to get a file that Okular opens.

## Drivers of VirtIO

- Microsoft Windows Vista to 8.1: install with SATA, which is the default. Older versions of the disc of virtio-win have drivers
  for these systems.
- Microsoft Windows XP and Server 2003 load a driver from a floppy: press **F6** when the installer asks for it. The disc of
  virtio-win has a floppy image for this, in the folder `viostor`.

## Keep them away from the internet

Nobody repairs faults in these systems any more. Connect them to an internal network, or
to nothing. See [Networks](networks.md).
