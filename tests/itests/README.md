# Guest boot tests

These tests start real virtual machines and check every requirement of the spec that is
marked "I". They run with `make itests` and are left out of `make check`.

## What they need

- A folder on the test disk, passed as `PVM_TEST_DIR` (the Makefile default is
  `/mnt/vm2/plasma-virtual-machines`).
- The guest images listed in `images.txt` (Debian and FreeDOS), fetched once with
  `tests/itests/fetch-images.sh <test folder>`.
- QEMU, passt, swtpm, the UEFI images of edk2, the tools of PipeWire, `unzip`, a running systemd user session, and `script` from util-linux for the
  console test.

## Running one suite

    PVM_TEST_CPUS=0-11 tests/itests/run-one.sh network internalNetwork

Runs a single suite, or some of its functions, in the development build. Suites: lifecycle, quick, unattended, snapshot, hotplug, network,
bridge, devices, media, display, hardware, firmware, dos, sound, window, capture, computer, links. Several can run side by side.

`bridge` starts itself again in a user, network and mount namespace, so it can make bridges and
interfaces without root and without touching the computer.

`computer` has USB, physical disks and shared folders. It never uses a device or disk of this computer: it reads an
invented computer from a folder (`PLASMA_VM_HOST_ROOT`), and a replacement for UDisks on a bus of its own opens a
file (`PLASMA_VM_UDISKS_BUS`).

`capture` starts a KWin of its own for the keyboard, the mouse and full screen. It is only built when
plasma-wayland-protocols is installed. `PVM_TEST_KWIN_LOG=<file>` keeps the log of that KWin.

`links` runs `remote-viewer` and `spicy-screenshot` on a KWin of its own, and makes invented certificates with `certutil`. With
`PVM_TEST_ONLINE=1` the guest also installs OpenSC and reads them.

## Desktop

`itest-desktop` needs an image with a small desktop and the guest agents. Make it once with
`tests/itests/make-desktop-image.sh`, which takes some minutes and needs the network. The clipboard in
the tests is one inside the test program: the one of the user is never read or changed.

Its Windows part only runs when `images/windows-11-agent.qcow2` exists: Windows 11 with the guest tools
of virtio-win, that logs in by itself and then runs a script which writes `CTL ready` to COM1, reads
lines with base64 PowerShell commands from it, and answers `RESULT <base64>`.

## Microsoft Windows that installs itself

`unattended` installs Microsoft Windows from an ISO file of yours, without a question. It is no part of the gate, because one
run takes up to an hour. The top of `unattendeditest.cpp` names the variables, for example:

    PVM_TEST_SECONDS=3600 PVM_TEST_WINDOWS_ISO=<iso> PVM_TEST_WINDOWS_EDITION="Windows 11 Pro" \
        PVM_TEST_DRIVERS_ISO=<virtio-win.iso> tests/itests/run-one.sh unattended

## Isolation

- The tests use their own home folder, registry and VM location under
  `<test folder>/work/<process id>`, and a unit name prefix of their own
  (`plasma-vm-itest-`). They never read or change your own virtual machines.
- The guest image is never written to; each test VM runs on an overlay.
- Units, processes and work folders are removed at the start and at the end of a run,
  also when a test fails or the run is interrupted.

## No sound

The guests can only reach a PipeWire that a test starts itself, whose one device throws
everything away. Nothing is ever heard.

## Settings

| Variable | Meaning |
|---|---|
| `PVM_TEST_DIR` | Test folder (required) |
| `PVM_TEST_IMAGE` | Image file name in `<test folder>/images`; default is the first in `images.txt` |
| `PVM_TEST_ACCEL` | `kvm` (default) or `tcg` for full emulation, which is many times slower |
| `PVM_TEST_CPUS` | CPU list to pin the guests to, such as `8-11` |
| `PVM_TEST_LOCK` | File to hold a shared lock on for the whole run, for machines where another hypervisor must not run at the same time |

## The long gate

`tests/gate.sh` runs every suite several times, fuzzes all targets meanwhile, and ends with `tests/upgrade.sh`:
virtual machines made by the older versions, which this version has to open with the same hardware. The upgrade
test also runs on its own, in a few seconds and without KVM. Both scripts explain themselves at the top.

## A skipped run is not a pass

When the image is missing the tests skip themselves. `run.sh` treats any skip as a
failure, so a green result always means guests were really started.
