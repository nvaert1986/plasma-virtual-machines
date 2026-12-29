# In the file manager

The package `plasma-virtual-machines-dolphin-integrations` adds virtual machines to Dolphin. Install it next to the
application, in the same version, and open Dolphin again.

## The menu

Right-click a file or a folder and open **Virtual Machines**.

| On | Item | What happens |
|---|---|---|
| An ISO file | **New Virtual Machine…** | The wizard opens with the file filled in |
| | **Insert Into** | The file goes into the CD drive of that virtual machine at once. When another file is in it, the application asks first |
| A disk image | **Browse Files…** | Dolphin shows the files on the disk, only to read. See [Disks](disks.md) |
| | **New Virtual Machine…** | The wizard opens, and makes a copy of the image for the new virtual machine |
| | **Attach To** | The settings of that virtual machine open, with the image as a new disk |
| | **Used by** | The image belongs to that virtual machine already, so no other can have it. The item shows it |
| A folder | **Share With** | The settings open on the page Shared Folders. Nothing is shared before you save them |
| Other files, one or more | **Send To** | The files go to that running virtual machine, after a question. See [Sharing](sharing.md) for what the guest needs |
| `.pvm`, `.ova`, `.ovf`, `.vmx`, `.vbox` or `.vmcx`, and the `.xml` file of an older Hyper-V | **Import…** | The application shows what is in it, and imports it when you agree |

A virtual machine that cannot do something now is grey; hold the mouse on it to see why. Virtual machines that run
come first. With more than twelve, each group has a menu of its own.

`.pvm` files also open with a double click. The others keep the program that they have.

## The properties of a disk image

**Properties** has a page **Virtual Disk** with the size that the guest sees, the space in use, the image it builds on, the snapshots, and
the virtual machines that need it. It changes nothing, also not while the virtual machine runs.

An image whose content is in other files, such as a VMDK in parts, is not opened, because a file from somebody else could name any
file of yours there.

## The mark

A small orange mark shows which disk images and folders belong to a virtual machine. It is only a mark: it does not stop you from
deleting them. Switch it off with **Settings > Mark Images of Virtual Machines in Dolphin** in the application.

A new virtual machine has its mark within ten seconds. When you reach a folder through a link that the application does not know,
its images have no mark.
