# Copies and clones

## Cloning a virtual machine

Shut the virtual machine down and choose **Virtual Machine > Clone…**. There are two kinds:

| Kind | Disks | Good for |
|---|---|---|
| Full copy | Its own, as large as those of the original | A virtual machine that goes its own way, or goes to another drive |
| Linked clone | Only what differs from the original | A few more of the same for a test: ready at once, and small |

From a terminal:

    plasma-vm clone server server-test --linked

A clone has its own name, number and network addresses. It does not get the snapshots, forwarded ports and physical
disks of the original, and it does not start at login. The dialog lists what it can use of this computer, such as shared
folders. The system inside does not know that it is a copy: give it another host name, and with Microsoft Windows Server in a domain
use Sysprep in the original first.

## What a linked clone needs

The disks that the original had when it was cloned become the common base. They are only read from then on, and both
virtual machines write to a new image. So the original can still be used, but:

- It cannot be deleted while a linked clone exists. The message names the clones.
- Its folder has to stay where it is. When you rename the original, the folder keeps its old name.
- A virtual machine with snapshots cannot have linked clones, because snapshots are inside the disks. Delete them first, or
  make a full copy.
- With clones on another drive, that of the original has to be connected as well.
- A clone on a drive that is not connected still counts. Delete a clone in the application, not in the file manager, or do
  that while its drive is connected; otherwise the original keeps its base for a clone that is not there.

## A clone with a TPM

The clone gets an empty TPM. Microsoft Windows with BitLocker or device encryption asks for the recovery key at the first start,
and you have to set up signing in with a PIN again. Look up the recovery key in the original before you clone.

## Templates

A template is a virtual machine that is only there to make others from. Install a system once, set it up as you want, and
make as many of it as you need.

1. Prepare the system in it, so that the copies differ where they have to:

   | System | What to do |
   |---|---|
   | Microsoft Windows | Run Sysprep. With the guest agent, the application does it for you: see below |
   | Linux | As root: `truncate -s 0 /etc/machine-id` and `rm /etc/ssh/ssh_host_*`. Make sure that the system makes new SSH keys at its start |

2. Shut it down, and choose **Virtual Machine > Make a Template…**. The dialog says again what every copy would have in common.
3. Select the template and choose **New From Template…**. Give a name. You can change the processors, the memory and the network.

A new virtual machine keeps only what differs from the template, so it is ready at once. **Copy the disks completely** makes it
independent of the template instead. What is said above about linked clones is also true for templates.

A template cannot be started or changed. **Turn Into a Virtual Machine** makes it a usual one again. What was made
from it goes on working, and does not change with it.

**Sysprep for Microsoft Windows.** Leave the virtual machine running and choose **Make a Template…**. When the QEMU guest agent is
in it, the application can run Sysprep, which removes what makes the installation unique and turns it off after some minutes. Keep
the application open until then. If Sysprep fails, nothing becomes a template, and the message names the file with the reason. A
common one is an app from the Microsoft Store that is installed for one user only.

Microsoft Windows 11 encrypts its disk by itself, and Sysprep refuses that. As long as no key protects the disk, the application has
it decrypted first, which takes some minutes. When you turned BitLocker on yourself, turn it off yourself first.

    plasma-vm template make base
    plasma-vm template new base test1 --memory 8G --network lab

A template with encrypted disks gives complete copies with the same password. Change it with
`plasma-vm disk password`.

## A virtual machine in one file

**Virtual Machine > Export…** writes a virtual machine that is off to one compressed file, which ends in `.pvm`. It has
the settings, the disks as they are now, the disc and floppy images in the folder of the virtual machine, and the
contents of the TPM. Keep the file as safe as the virtual machine itself: whoever has it can read the disks.

Snapshots, physical disks, and image files elsewhere on this computer are not in the file. The
application lists them before it begins.

**Virtual Machine > Import…** makes a virtual machine from the file, and checks that nothing in it was damaged. If this
computer has the virtual machine already, the new one gets another number and other network addresses. If the file comes
from somebody else, the application asks at the first start about everything of this computer that it wants to use.

    plasma-vm export server /mnt/backup/server.pvm
    plasma-vm import /mnt/backup/server.pvm server-old

### A whole group

Click a group in the list with the right mouse button and choose **Export…** to write all its virtual machines to one
file, together with their internal networks and the order of the group. All of them have to be off. **Import…** makes
the group again:

- A virtual machine or a network gets another name when that name is in use here. So a copy next to the original is not
  connected to it. An internal network that gets another name is no longer connected to this computer.
- The network cards get new MAC addresses, unless you choose to keep them.
- When one of the virtual machines cannot be made, none of them is.

As a command:

    plasma-vm group export Lab /mnt/backup/lab.pvm
    plasma-vm import /mnt/backup/lab.pvm "Lab copy"

## From VirtualBox

**Virtual Machine > Import…** also takes the settings file of a VirtualBox machine (`.vbox`, in the folder of the machine),
and files in the formats OVF and OVA, which other programs make as well. VirtualBox does not have to be installed. Its files
are only read, so the machine can still be used there.

1. Shut the machine down in VirtualBox. A saved state cannot be imported.
2. If it has snapshots, delete them there, which merges them. Or export the machine there as OVA, which has only the
   present state.
3. Choose the file, and read what is taken over, what becomes something else, and what is left out.

With `--show` the command line tool only shows that list:

    plasma-vm import "VirtualBox VMs/server/server.vbox" --show

| In VirtualBox | Here |
|---|---|
| Disks on SATA, IDE, SAS, NVMe and VirtIO | The same, so the system finds its disk |
| Disks on LsiLogic or BusLogic SCSI | A card that resembles it. Microsoft Windows needs its driver first: connect the disk to SATA in VirtualBox before the import |
| NAT with forwarded ports, internal networks | The same |
| Bridges, host-only networks and NAT networks | NAT. Choose the right network in the settings |
| UEFI | UEFI, with empty settings. If the system does not start, choose its boot file in the menu of the firmware |
| TPM | An empty one. Look up the recovery key of BitLocker first |
| Shared folders, serial ports, floppy drives | Not taken over |

Remove the Guest Additions of VirtualBox in the guest afterwards. They do nothing here.

## From VMware

Choose the `.vmx` file in the folder of the machine. VMware does not have to be installed, and its files are only read.

- Shut the machine down first, and close VMware. A suspended machine cannot be imported.
- Delete the snapshots in VMware, or export the machine there as OVF. A disk that builds on another one is refused.
- Encrypted machines have to be decrypted in VMware first.
- The disks have to be in the folder themselves. A link to a file elsewhere is refused.
- Remove VMware Tools in the guest before the import, because they cannot be removed later.

ESXi and vCenter export as OVF, which can be imported as well.

## From Hyper-V

1. Shut the machine down, and delete its checkpoints. Hyper-V then merges its disks, which can take a while.
2. Export it with **Export…** in Hyper-V Manager, or in PowerShell: `Export-VM -Name server -Path D:\Export`.
3. Copy the whole folder to this computer. Choose the file in its folder `Virtual Machines`: `.vmcx`, or `.xml` for Microsoft Windows Server
   2012 R2 and older. The command line tool also takes the folder itself.

        plasma-vm import /mnt/usb/server --show

Hyper-V does not write down which system is installed. The application assumes Microsoft Windows, unless Secure Boot says that
it is Linux. Choose the right one in the settings afterwards.

| In VMware or Hyper-V | Here |
|---|---|
| Disks on IDE, SATA, NVMe, LSI SAS and PVSCSI | The same |
| Disks on LSI Logic, BusLogic and SCSI of Hyper-V | For Microsoft Windows SATA, for which it has a driver. Other systems can need a driver first |
| Hyper-V generation 1, generation 2 | BIOS, UEFI. Secure Boot stays on when it was on |
| Network cards | The same model where QEMU has it, otherwise Intel E1000. Bridges and switches become NAT |
| TPM | An empty one or none. Look up the recovery key of BitLocker first |

The disks are not on VirtIO then, which is faster. To change that in Microsoft Windows: install the VirtIO drivers, add a small
second disk with VirtIO, start once, shut down, and change the connection of the first disk.
