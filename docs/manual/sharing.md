# Sharing

Text, folders and USB devices that the guest and your computer both use.

## Programs in the guest

| Program | Linux | Microsoft Windows | What it is for |
|---|---|---|---|
| Desktop agent | `spice-vdagent` | Guest tools of virtio-win | Clipboard, and the size of the screen without VirtIO graphics |
| QEMU guest agent | `qemu-guest-agent` | Guest tools of virtio-win | Orderly shutdown, name and addresses in the overview, quiet file systems for a snapshot |

A virtual machine needs a channel for each: see **Work Together With the Guest** in the settings.

## Clipboard

It is off until you choose a direction in the menu **Screen > Clipboard**. Text of at most
1 MiB and pictures of at most 32 MiB are copied. A guest reads your clipboard only while its screen has the keyboard, and never
gets what a password manager marks as secret.

In a Wayland session of KDE inside the guest, text goes in, but comes out only of programs that use X11.

## Send files

Drag files from your file manager to the screen of a running guest. The application asks before it sends them, and shows how far
it is. The guest saves them in the folder for downloads or on the desktop of the user who is logged in there. Folders cannot be
sent this way: pack them in an archive, or use a shared folder. Nothing comes out of the guest this way.

This needs the desktop agent in the guest, but not the clipboard.

## Commands in the guest

With the QEMU guest agent in the guest, **Virtual Machine > Run a Command in the Guest…** runs a command there and shows
what it says. The command has all rights in the guest, and no terminal: a command that asks something does not work.

    plasma-vm run server -- systemctl status sshd
    plasma-vm run --shell server -- "df -h | grep /dev"

The exit code is that of the command. Colours and other codes that change your terminal are taken out, unless you add
`--raw`. At most 4 MiB of output is taken over.

Fedora and systems like it do not allow this until you say so in the guest: add `guest-exec` and `guest-exec-status` to
the list in `/etc/sysconfig/qemu-ga`, and run `systemctl restart qemu-guest-agent`.

## Folders

Add a folder on the page **Shared Folders** of the settings. The page shows the command for the guest.

- Linux: `mount -t virtiofs work /mnt`, where `work` is the name of the share.
- Microsoft Windows 10 and later: install the guest tools and WinFsp, and start the service *VirtIO-FS Service*. The folder
  becomes a drive.
- Older Linux guests can use 9p, which is slower.

What the guest writes belongs to you. The guest cannot leave the folder, also not through links. Choose **Read
only** when it does not have to write.

## USB devices

**USB Devices** in the menu Virtual Machine gives a device to the guest for now. On the page USB Devices of the
settings you choose devices for every start.

Your computer cannot use the device meanwhile. That also holds for a program that has it open, such as GnuPG with a security key: it
loses the device. Unmount a stick here first. Your user needs
rights on the device, which most desktops only give for sticks, cards and phones; the message says what is missing.
