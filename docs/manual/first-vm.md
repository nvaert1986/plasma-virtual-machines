# The first virtual machine

You need the ISO file of a system, for example of Debian, Fedora or Microsoft Windows.

1. Choose **New…** in the toolbar.
2. Choose **Install from an ISO file** and the file.
3. The next page usually names the system by itself. Choose it from the list when it does not: the
   system decides which hardware is proposed. Give the virtual machine a name.
4. Processors, memory and the size of the disk are filled in. The disk file starts small and grows as the
   guest writes, up to this size.
5. The page **Devices** can stay as it is. The recommended choices are marked.
6. Check the summary, and choose **Finish**. With **Start it right away** the installer appears in the tab
   **Screen**.

Install the system as on a real computer. The disk is empty and belongs to the virtual machine only, so
an installer that offers to erase it cannot harm your own files.

## Debian and Fedora without questions

With the installation file of Debian or Fedora, the page after the system offers to **install without questions**. You give the name of
the computer, an account with a password, the language, the keyboard and the time zone, and choose a desktop: KDE Plasma, GNOME or none.
The installation then runs by itself, and the guest tools are part of it.

- It needs the Internet, because the files on the disc are not enough. A desktop is more than a gigabyte to download.
- It works with the installation discs: the **netinst** or DVD image of Debian for 64-bit PCs, and **Fedora Everything** or **Fedora
  Server**. A live disc has another installer, which cannot read the answers.
- Debian needs UEFI, which is the recommended choice for it.
- The account may use `sudo`. Nobody can log in as `root`.
- The answers are on a small CD that only you can read, with the hash of the password and not the password itself. It goes away when the
  system is ready. Until then there are no copies and no snapshots.

    plasma-vm create web --iso debian-13.8.0-amd64-netinst.iso --os debian13 --unattended none --user me --time-zone Europe/Amsterdam

## Routers and firewalls

The list of systems has a group **Routers and Firewalls**: FortiGate-VM, MikroTik RouterOS (CHR), OPNsense and VyOS. The hardware fits
them, they start with two or three network cards, and the page **Devices** says how to log in the first time. Each has a console in the
tab **Serial Console**.

The first card is connected as you choose, and the others to the internal network `internal`. Change that in the settings or in the
drawing under **Networks**.

A FortiGate-VM can read a configuration and its licence at its first start: **Virtual Machine > First Start…** before you start it, or:

    plasma-vm create edge --os fortigate --import fortios.qcow2
    plasma-vm first-start edge --config edge.conf --licence edge.lic

The others cannot read a configuration from a disc of this application. VyOS can with images that have cloud-init, which are set up as
a cloud image, see below.

## A cloud image

Many distributions offer a disk image with the system installed already, often called a cloud image. Nobody can log in to it until it
is told who may. The application does that at the first start, through cloud-init, which these images have.

1. Choose **New…**, then **Copy an existing disk image** and the downloaded file.
2. On the page **First Start**, switch on **Set up the guest at its first start**.
3. Give the name of the computer and an account, with a password, a public SSH key (the file that ends in `.pub`), or both.
4. Leave the address empty when the network gives one, as with NAT.

For a virtual machine that is there already the same is in **Virtual Machine > First Start…**. The guest does it again then, also when it
did so before.

Only the hash of the password is written down, on a CD in the folder of the virtual machine that only you can read. The CD is
taken out ten minutes after the start, or when the virtual machine is off again. Until then it cannot be cloned or exported, and gets
no snapshots.

**Own configuration** takes a file for cloud-init that begins with `#cloud-config`, or a script. It is added to what you fill in. The
application only looks for mistakes that make cloud-init skip the whole file; what is in it is up to you. A script runs with all rights
in the guest.

An account with only a key may use `sudo` without a password, because it has none.

    plasma-vm create web --os debian13 --import debian-13-generic-amd64.qcow2
    plasma-vm first-start web --name web --user me --ssh-key ~/.ssh/id_ed25519.pub
    plasma-vm first-start web --cancel

## After the installation

- Linux: install `qemu-guest-agent`, and `spice-vdagent` for the clipboard. Many distributions do so by
  themselves.
- Microsoft Windows: install the guest tools, see [Microsoft Windows](windows.md).
- Take a [snapshot](snapshots.md) of the fresh system, so you can always return to it.

## Stopping

| Choice | What it does |
|---|---|
| **Shut Down** | Asks the guest to shut down. When it does not do so in time, it is powered off |
| **Power Off…** | Ends it at once, like pulling the plug. The guest can lose data |
| **Pause** | Keeps it still in memory, until **Resume** |
| **Reset…** | Like the reset button of a computer |

When this computer sleeps, running virtual machines are paused first, and go on when it wakes up. With the QEMU guest agent their
clock is then set right as well. Switch it off for all in the menu **Settings**, or for one in its settings, on the page **Start and
Protection**.

## From KRunner

Press **Alt+Space** and type a part of the name. **Enter** opens the virtual machine in the application. The button next to it starts
it, when it is off. This needs the installed application; from a build folder KRunner does not find it.

## Groups

When the list becomes long, put virtual machines together: **Virtual Machine > Group > New Group…**. Click the arrow of a group
to close or open it. When you select a group, **Start** and **Shut Down** are for all virtual machines in it, and **Rename…**
gives it another name. A group disappears when nothing is in it any more.

**Virtual Machine > Group > Order of Starting…** sets which one starts first, and what to wait for before the next: a time, or until the
QEMU guest agent answers. The group shuts down the other way around, one after another. When one fails, the rest is left alone and a
message says which one it was. Without an order all of them start and shut down together.

Groups belong to this application and not to the virtual machine, so they do not come along when you copy or export one.

    plasma-vm group set web "Test lab"
    plasma-vm group order "Test lab" database web
    plasma-vm group wait database agent
    plasma-vm group start "Test lab"

## What a virtual machine uses

While a virtual machine runs, the **Overview** has four graphs of the last five minutes: the processor, the memory it takes from
this computer, its disks and its network cards. Point at a graph to read the values of a moment. The application measures only
while you look at the graphs.

The traffic of a card on **NAT** is not measured. For a card on a bridge or an internal network it is.
