# Microsoft Windows

## Microsoft Windows 10, 11 and Server 2016 and later

There are two ways to install them.

**Without extra drivers.** The virtual machine gets a SATA disk and an Intel E1000 network card. Microsoft Windows knows
both by itself, and you do nothing special. They are slower than VirtIO.

**With VirtIO**, which is the fastest. Microsoft Windows does not have the drivers, so a second CD with them is needed.

1. Get the ISO file with the drivers, `virtio-win.iso`, from the virtio-win project of Fedora. Some distributions
   have it as a package.
2. On the page **Devices** of the wizard, switch on **Add a CD drive with the VirtIO drivers for Microsoft Windows** and
   choose the file. The disk and the network card then use VirtIO.
3. Start the virtual machine. Press a key when the screen asks for it, otherwise it does not start from the CD.
4. The installer shows no disk at first. Choose *Load driver* there, and the folder on the second CD that the
   wizard named, such as `vioscsi\w11\amd64`.
5. After the installation, start `virtio-win-guest-tools.exe` from the same CD in Microsoft Windows. It installs all
   other drivers, among them the network, and the programs for the clipboard and an orderly shutdown.

**Microsoft Windows 11** needs UEFI, Secure Boot and a TPM 2.0. The virtual machine has them by default.

## Installing without questions

Microsoft Windows 10, 11 and Server 2016 and later can install themselves. You answer the questions once, in the wizard:

1. Choose the ISO file. On the page **Installation**, switch on **Microsoft Windows installs itself, without questions**.
2. Choose the edition, and give the name and the password of the account. The product key can wait until later.
3. Check the keyboard and the region, and finish the wizard. Start the virtual machine, and leave it alone until it says that it is
   ready. That takes a while, and it restarts a few times.

With the CD with the VirtIO drivers on the page **Devices**, the installation uses those drivers, and installs the guest tools
as well. Without that CD it uses SATA, as described above.

In another time zone than that of this computer, the clock of the virtual machine runs on UTC, and Microsoft Windows is told so.
Otherwise its clock would be wrong after every start.

**Your own script** is a PowerShell script that runs once at the end, as administrator. Use it for programs and settings that every
new virtual machine should have.

**The password** is in a file in the folder of the virtual machine that only you can read. The application removes that
file when the installation is ready. While it is there, the virtual machine cannot be cloned or exported and cannot have
snapshots. **Save the Answers Without the Password…** gives you the answers as a file to keep.

The application knows that the installation is ready from the guest agent, which is on the CD with the drivers. Without that CD,
choose **Virtual Machine > Installation Is Ready** yourself when you see the desktop.

From a terminal, `plasma-vm os editions` lists what is on an ISO file:

    plasma-vm os editions Win11.iso
    plasma-vm create office --iso Win11.iso --drivers-iso virtio-win.iso \
        --unattended "Windows 11 Pro" --user anna
    plasma-vm unattended status office

## The size of the screen

With VirtIO graphics, Microsoft Windows needs one thing more to follow the size of the window: the resolution
service of the driver. The guest tools do not install it.

1. Copy `vgpusrv.exe` and `viogpuap.exe` from the folder `viogpudo\w11\amd64` of the disc to a folder such as
   `C:\Program Files\VioGpu`.
2. Run `vgpusrv.exe -i` there as administrator.

## Good to know

- A large change of the hardware, such as another machine type, can make Microsoft Windows ask for its activation again.
- **Keep the TPM.** When the disk is encrypted with BitLocker, Microsoft Windows needs its recovery key after the TPM was
  removed.
- Domain controllers: keep **VM generation ID, for Microsoft Windows** on, on the page Advanced. It protects the directory
  after a snapshot was restored. New virtual machines with Microsoft Windows 8, Server 2012 and later have it.
