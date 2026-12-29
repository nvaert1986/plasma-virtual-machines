// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"

#include <QList>
#include <QString>

#include <optional>

namespace PlasmaVm
{

/// Which hardware exists, what it is called, and which chipset can have it (HW-5).
/// Every other part asks here, so that the wizard, the settings, the command line tool and
/// the checks of a configuration always agree.
/// The hardware of a new VM. The defaults are what 0.2.0 gave every VM.
struct HardwareProfile {
    Chipset chipset = Chipset::Q35;
    Firmware firmware = Firmware::Bios;
    bool secureBoot = false;
    bool tpm = false;
    ClockBase clock = ClockBase::Utc;
    /// Host becomes Max without KVM.
    CpuModel cpu = CpuModel::Host;
    bool hyperv = false;
    DiskBus disk = DiskBus::VirtioBlk;
    NicModel nic = NicModel::VirtioNet;
    VideoModel video = VideoModel::Vga;
    SoundModel sound = SoundModel::None;
    SoundOutput soundOutput = SoundOutput::Off;
    bool tablet = true;
    UsbController usbController = UsbController::Xhci;
    bool rng = true;
    /// Ports for the guest agents (AGT-1, AGT-6).
    bool agents = false;
    /// An identity that changes when the VM is put back or copied (ADV-10).
    bool generationId = false;
    int floppies = 0;
    /// Floppy and CD come before the disk in the boot order, as in a PC of the time. The
    /// installers of old systems restart after they made a partition; the disk then has a boot
    /// sector but no system yet, and starting from it ends there.
    bool removableFirst = false;

    friend bool operator==(const HardwareProfile &, const HardwareProfile &) = default;
};

namespace Hardware
{

/// The kind of place a device needs.
enum class Place {
    /// A PCI Express device: a root port on Q35.
    Express,
    /// An older PCI card: behind the PCI bridge on Q35.
    Conventional,
    /// No PCI address: a port of a controller, or a fixed ISA address.
    None,
};

/// The number of processors, and how they are divided when that is not just cores.
[[nodiscard]] QString processors(const CpuConfig &cpu);

[[nodiscard]] Place placeOf(DiskBus bus);
[[nodiscard]] Place placeOf(NicModel model);
[[nodiscard]] Place placeOf(SoundModel model);

/// What a chipset can have, the most usual one first.
[[nodiscard]] QList<DiskBus> diskBuses(Chipset chipset);
/// How many disks an emulated SCSI card takes, or 0 for another connection.
[[nodiscard]] int scsiCardUnits(DiskBus bus);
/// False when the firmware sees no disk on this connection, or reads it wrongly. The disk works
/// in a system that was started from another one.
[[nodiscard]] bool canStartFrom(DiskBus bus, Firmware firmware);
/// What to tell the user when canStartFrom() is false, and otherwise an empty text.
[[nodiscard]] QString startNote(DiskBus bus, Firmware firmware);
/// The same for the first hard disk in the boot order of a VM.
[[nodiscard]] QString startNote(const VmConfig &config);
/// A function of Hyper-V that QEMU can offer next to the usual ones (ADV-13).
struct HypervFunction {
    QString name;
    QString label;
    QString explanation;
    /// QEMU cannot save or load the running state of a guest with it.
    bool preventsState = false;
};
[[nodiscard]] QList<HypervFunction> hypervFunctions();
/// Why the running state cannot be in a snapshot because of one of them; empty when it can.
[[nodiscard]] QString hypervStateObstacle(const VmConfig &config);
/// The same for all settings: also a card of this computer and 3D acceleration, whose state nobody can read (CARD-16, GL-7).
[[nodiscard]] QString stateObstacle(const VmConfig &config);
[[nodiscard]] QList<NicModel> nicModels(Chipset chipset);
[[nodiscard]] QList<SoundModel> soundModels(Chipset chipset);
[[nodiscard]] QList<VideoModel> videoModels();
[[nodiscard]] QList<DiskCache> diskCaches();
[[nodiscard]] QList<UsbController> usbControllers();
[[nodiscard]] QList<CpuModel> cpuModels(Accel accel);
/// What to know when choosing one of them.
[[nodiscard]] QString cpuModelHint();

/// The given choice when the chipset has it, otherwise the one that resembles it most.
[[nodiscard]] DiskBus nearest(Chipset chipset, DiskBus bus);
[[nodiscard]] NicModel nearest(Chipset chipset, NicModel model);
[[nodiscard]] SoundModel nearest(Chipset chipset, SoundModel model);

/// Makes @p profile possible on @p chipset, changing as little as it can.
void fitTo(HardwareProfile &profile, Chipset chipset);

/// Whether the VM has a USB controller. It comes with the first thing that needs one.
[[nodiscard]] bool hasUsbController(const VmConfig &config);
/// How many devices the USB controller takes, and how many of these places the configuration uses.
[[nodiscard]] int usbPorts(const InputConfig &input);
[[nodiscard]] int usedUsbPorts(const VmConfig &config);
/// The first port for a USB stick. The one before it is for the tablet.
inline constexpr int FirstUsbDiskPort = 2;
/// Whether the memory of the VM has to be open for the program that serves a folder (SHR-4).
[[nodiscard]] bool needsSharedMemory(const VmConfig &config);

/// Hard disks on SATA and IDE have no write protection.
[[nodiscard]] bool canBeReadOnly(DiskBus bus);

/// The connection of the CD drives (HW-8).
[[nodiscard]] DiskBus cdromBus(Chipset chipset);
/// Ports of the chipset's own SATA or IDE controller, shared by disks and CD drives.
[[nodiscard]] int controllerPorts(Chipset chipset);

/// Names for the user.
[[nodiscard]] QString label(Chipset chipset);
[[nodiscard]] QString label(Firmware firmware);
[[nodiscard]] QString label(DiskBus bus);
[[nodiscard]] QString label(NicModel model);
[[nodiscard]] QString label(VideoModel model);
[[nodiscard]] QString label(DiskCache cache);
/// Whether a disk with this connection can have a thread of its own (STO-9).
[[nodiscard]] bool canHaveIoThread(DiskBus bus);
/// Whether a disk with this connection can tell the guest that it is an SSD (STO-9).
[[nodiscard]] bool canBeSsd(DiskBus bus);
/// Systems with IDE disks are from before SSDs.
[[nodiscard]] bool ssdByDefault(DiskBus bus);
/// Whether there is a way to tell the guest the MTU (NET-27).
[[nodiscard]] bool canHaveMtu(const NicConfig &nic);
[[nodiscard]] QString label(SoundModel model);
[[nodiscard]] QString label(CpuModel model);
[[nodiscard]] QString label(UsbController controller);
[[nodiscard]] QString label(ShareWay way);
[[nodiscard]] QString label(Iommu iommu);
[[nodiscard]] QString label(WatchdogAction action);
[[nodiscard]] QString label(CardSource source);
/// The names of the three certificates that QEMU's own documentation uses.
[[nodiscard]] QStringList usualCertificates();

/// A PCI address that is in use, with the place its device needs.
struct UsedAddress {
    PciAddress address;
    Place place = Place::Express;
    /// JSON path of the address, for messages.
    QString path;
};

/// The addresses of all devices, in the order of the configuration.
[[nodiscard]] QList<UsedAddress> usedAddresses(const VmConfig &config);

/// The identifiers of the network cards in the order in which firmware and systems find them:
/// bus by bus, and by slot within a bus (NIC-10, NIC-12). An ISA card comes last.
[[nodiscard]] QStringList guestNicOrder(const VmConfig &config);
/// Sorts places on the PCI buses of a VM in that same order.
[[nodiscard]] QList<int> guestPosition(const VmConfig &config, const PciAddress &address);

} // namespace Hardware

} // namespace PlasmaVm
