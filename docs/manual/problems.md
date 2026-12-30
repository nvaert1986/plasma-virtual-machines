# When something fails

Start with **Help > Check This Computer…**, or `plasma-vm doctor`. It says what is missing and how to get it.

| What you see | What to do |
|---|---|
| KVM is not available | Switch on virtualization (VT-x, SVM) in the firmware settings of your computer, and load the module `kvm_intel` or `kvm_amd` |
| No access to /dev/kvm | Your user has to be in the group `kvm`. Log in again after that |
| The guest hangs while VirtualBox runs | VirtualBox and KVM can disturb each other. Run one of them at a time |
| The screen stays black after the start | Wait a minute, then look at the tab Serial Console. After another display adapter was chosen, the guest may not have its driver |
| Microsoft Windows shows a blue recovery screen at every start, such as with 0xc0000225 or 0xc0000001, with kernel 7.2 or later | When the disk is on the right connection, this comes from its own virtualization (memory integrity, Credential Guard, Hyper-V). The application prevents it with QEMU 11 or later. With an older QEMU, switch off *Nested virtualization* on the page **Advanced**. WSL 2, Hyper-V and memory integrity then do not work in the guest |
| "No bootable device" | Check the page Boot Order, and whether the firmware is the one with which the system was installed: BIOS or UEFI |
| The Microsoft Windows installer finds no disk | Load the driver, see [Microsoft Windows](windows.md) |
| Linux stops with "Gave up waiting for root file system device" | After a change of the disk connection or the IOMMU, its initramfs lacks the driver. Change it back, see [Disks](disks.md) and [Special options](advanced.md) |
| "No UEFI image with Secure Boot was found" | See below, *Secure Boot in Arch Linux* |
| No network in Microsoft Windows with a VirtIO card | Install the guest tools, see [Microsoft Windows](windows.md) |
| The mouse is caught | Press **Ctrl+Alt+G** |
| The virtual machine asks to agree to something | Its settings name things of this computer, such as a serial port, a file outside its folder or options for QEMU. Agree only when you know where the virtual machine comes from |
| A virtual machine does not start at login | Start it once yourself: it may have a question for you. With encrypted disks, let KWallet remember the password |
| "That is not the password" | Capitals and the keyboard layout count. Without the password an encrypted disk cannot be read, by anybody |
| A snapshot was restored only in part | Restore it again, or restore another one |

## Beside VirtualBox

VirtualBox and KVM cannot use the processor for virtual machines at the same time. Shut the machines of VirtualBox down before you
start one here, and the other way round. When QEMU is new or was updated, the application also opens `/dev/kvm` once for a moment, to
find out what QEMU can do, even if you start nothing.

## Notifications

The application tells it when a virtual machine fails, when its disk is full, and when a long task is ready. Choose what
you want to see in the System Settings of Plasma, under **Notifications > Plasma Virtual Machines**. It warns when a drive with disk
images has less than 10 percent or 10 GiB left, whichever is less.

## Secure Boot in Arch Linux

The UEFI firmware of Arch Linux can do Secure Boot, but comes without the keys that Microsoft Windows 11 and most Linux
installers are signed with. Add them once, as your own user, after installing the package `virt-firmware`:

    mkdir -p ~/.config/qemu/firmware ~/.local/share/uefi
    virt-fw-vars --enroll-redhat --secure-boot \
        --input /usr/share/edk2/x64/OVMF_VARS.4m.fd \
        --output ~/.local/share/uefi/OVMF_VARS.keys.fd
    sed -e "s|/usr/share/edk2/x64/OVMF_VARS.4m.fd|$HOME/.local/share/uefi/OVMF_VARS.keys.fd|" \
        -e 's|"secure-boot",|"secure-boot", "enrolled-keys",|' \
        /usr/share/qemu/firmware/50-edk2-ovmf-x86_64-secure-4m.json \
        > ~/.config/qemu/firmware/40-secure-boot-with-keys.json

`plasma-vm doctor` then finds a firmware with Secure Boot, for new virtual machines.

## Logs

The folder `logs` in the folder of a virtual machine has the output of its serial port and how the last run ended.
`plasma-vm status <vm>` shows the same. What QEMU said is in the journal:

    journalctl --user -u 'plasma-vm-*'

## Settings that cannot be read

`vm.json` is checked before every use. When you changed it by hand, `plasma-vm config validate` says what is
wrong in it. A copy from before the last change of the format stays beside it, with a name such as `vm.json.v10.bak`.
