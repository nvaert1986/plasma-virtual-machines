# Cards of the computer in a virtual machine

A test takes the drivers away from cards, so it never runs on a desktop (TST-50). It runs in a guest that can be thrown away, with cards that QEMU
invents, and with virtual machines inside that guest:

1. Build for Debian 13 in a container (`cmake --install` with `DESTDIR`), and copy the result into a Debian 13 guest. The guest needs an IOMMU
   (`-machine q35,kernel-irqchip=split -device intel-iommu,intremap=on,caching-mode=on`, and `intel_iommu=on` in the guest), KVM, and these cards, each on a
   `pcie-root-port` of its own: `igb` at 01:00.0, `e1000e` with two functions at 02:00.0, and `nvme` at 03:00.0.
2. In the guest: `qemu-system-x86`, `pkexec`, `busybox-static`, `cpio`, `pciutils`, an ordinary user `u`, and these scripts in `/srv/c` together with
   `tests/browse/as-user.sh`.
3. `make-guest.sh` as root makes the tiny Linux for the virtual machines inside, and lets `u` agree without a password.

| Script | As | What it looks at |
|---|---|---|
| `whole.sh` | `u` | A card with two functions goes to a VM, works there, and comes back: after a stop, and after QEMU was killed |
| `parts.sh` | `u` | A network card is divided, two VMs get a part with its MAC address, a third is refused, and the parts are gone after the last one |
| `others.sh` | `u` | A drive on which the guest writes, an IOMMU in the guest, and the old chipset |
| `refused.sh` | root | What must not work, that nothing changed by it, no administrator, and the end of the session. After `whole.sh` |
