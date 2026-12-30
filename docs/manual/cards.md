# Cards and 3D

Everything on this page is **experimental**. One real card was tested, the card reader of a laptop with a Linux guest. Graphics
cards and parts of a card were only tested with imitations, and 3D only with simple drawing.
Please report what works and what does not.

## A PCI card for a virtual machine

A virtual machine can have a real PCI card: a graphics card, a network card, a sound card, a USB controller or a drive. The guest uses
it with its own driver, at full speed. This computer cannot use the card in the meantime.

1. Open the settings of the virtual machine, and choose the page **Cards**.
2. Choose **Add**. A card that cannot go has the reason in its tip: it holds the disk of this system, it shows the present screen, or
   it cannot be kept apart from another card, or it is built into the board together with parts that this computer needs. The network
   and the sound of a laptop are often built in like that. Parts of the chipset are not in the list.
3. Start the virtual machine. An administrator gives the password at each start, because the card is taken from this computer.

When the virtual machine stops, the card comes back by itself, also after a crash.

On the command line:

    plasma-vm card list
    plasma-vm card add my-vm 01:00.0
    plasma-vm card remove my-vm card0

### What it needs

- An IOMMU, which keeps the card away from the memory of this computer. Switch it on in the firmware: VT-d with Intel, AMD-Vi or
  IOMMU with AMD.
- A kernel with `CONFIG_VFIO` and `CONFIG_VFIO_PCI`, and `CONFIG_PCI_IOV` for parts of a card. Distributions have them. **Check This
  Computer** says what is missing.
- Memory: all memory of the guest stays in the memory of this computer while it runs.

### A second graphics card

A desktop often opens every graphics card, also one without a screen, and does not let go of it. The start then says which programs use
the card. Keep the card away from the desktop by giving it to `vfio-pci` when the computer starts. Look up the numbers of the card
with `lspci -nn`, and give those of all its functions, such as the picture and the sound:

    # /etc/modprobe.d/vfio.conf
    options vfio-pci ids=1111:0001,1111:0002
    softdep amdgpu pre: vfio-pci

Change `amdgpu` to the driver of the card, and make the initramfs again when it holds that driver. With a driver in the kernel itself,
write `vfio-pci.ids=1111:0001,1111:0002` on the command line of the kernel.

The screen of the guest is still in the window. To use a monitor on the card, connect it and choose it in the guest.

### Good to know

- Only give a card to a guest that you trust. Some cards let a guest change their firmware, which this computer uses again afterwards.
- Some cards cannot be started again without switching the computer off. The guest then only sees them once.
- The running state cannot be kept in a snapshot. Snapshots of the disks work.
- A copy or an export of the virtual machine has no cards.
- With an IOMMU for the guest, on the page **Advanced**, a card has to have one function.

## A part of a network card (SR-IOV)

Some network cards can divide themselves into parts, and each part is a network card for one virtual machine. The computer keeps the
card. Choose **A part of** the card in the list of **Add**, and say how many parts there are. They are made at the first start, and
go away when no virtual machine uses them any more. Parts that you made yourself stay as they are.

The part has the MAC address from the settings, which is shown by `plasma-vm card show`. The network port of the card has to be on.

For graphics cards this only works when the kernel can do it. The special kernels and drivers of makers are not supported.

## 3D acceleration

A Linux guest can draw with the graphics card of this computer, without having the card. Desktops with effects and programs with OpenGL
become much faster.

1. Choose the display adapter **VirtIO** on the page **Screen, Sound and Input**.
2. Switch on **3D acceleration (OpenGL, experimental)**.
3. With more than one graphics card, choose which one draws. The card of the screen is usually the right one.

It is off by default, because the commands of the guest reach the graphics driver of this computer. A mistake in that driver could let a
hostile guest out. Use it for guests that you trust.

- Microsoft Windows has no driver for it.
- A snapshot with the running state is not possible, and `plasma-vm screenshot` does not work.
- It does not go together with **Offer the screen over SPICE** on the page **Special Connections**.
- QEMU needs OpenGL and virglrenderer. Some distributions have that in packages of their own, such as `qemu-hw-display-virtio-vga-gl`.
