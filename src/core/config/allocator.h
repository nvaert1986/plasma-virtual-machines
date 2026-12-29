// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/hardware.h"
#include "config/vmconfig.h"
#include "util/result.h"

#include <QSet>
#include <QString>

namespace PlasmaVm
{

/// Chooses hardware addresses and identifiers when devices are added (CFG-13, CFG-14).
///
/// Nothing here runs when a VM starts: the generator emits what is stored. A change to
/// these policies therefore only affects devices added afterwards.
namespace Allocator
{

/// Root ports are added in groups filling one slot, so function 0 always exists.
inline constexpr int PortsPerGroup = 8;

/// Adds one group of root ports on the lowest free slot.
[[nodiscard]] Status addPortGroup(VmConfig &config);

/// Returns the address on the lowest free root port, adding a group when all are taken.
/// The port counts as taken only once the caller stores the address in the configuration.
[[nodiscard]] Result<PciAddress> freePortAddress(VmConfig &config);

/// Returns a free address for a device of this kind on the chipset of the VM (CFG-27). On Q35
/// that adds a port group or the bridge for older cards when needed.
[[nodiscard]] Result<PciAddress> freeAddress(VmConfig &config, Hardware::Place place);

/// Gives @p disk, which is not in the configuration, a place for its connection. The first
/// disk on VirtIO SCSI also adds the controller.
[[nodiscard]] Status placeDisk(VmConfig &config, DiskConfig &disk);

/// The same for a network card.
[[nodiscard]] Status placeNic(VmConfig &config, NicConfig &nic);

/// Replaces the sound card. The output setting stays.
[[nodiscard]] Status setSoundModel(VmConfig &config, SoundModel model);

/// Adds or takes away the memory balloon (HW-15) and the random number device (HW-16).
[[nodiscard]] Status setBalloon(VmConfig &config, bool enabled);
[[nodiscard]] Status setRng(VmConfig &config, bool enabled);
/// Q35 has a watchdog of its own; i440FX gets a card for it (ADV-8).
[[nodiscard]] Status setWatchdog(VmConfig &config, bool enabled, WatchdogAction action);
/// Gives the VM a vsock channel with this number, or takes it away with 0 (VSK-1).
[[nodiscard]] Status setVsock(VmConfig &config, qint64 number);
/// The lowest number for a vsock channel that is not in @p taken.
[[nodiscard]] qint64 freeVsockNumber(const QSet<qint64> &taken);
/// Memory that is shared with the other VMs that name it (SHM-1). An empty name takes it away.
[[nodiscard]] Status setMemoryBlock(VmConfig &config, const QString &name, int sizeMiB);
/// Gives the VM a smartcard reader (CRD-1). The place of its controller is chosen here.
[[nodiscard]] Status setSmartcard(VmConfig &config, SmartcardConfig card);
/// Gives the VM ports for the agent of SPICE and for the QEMU guest agent, or takes them away.
[[nodiscard]] Status setGuestAgents(VmConfig &config, bool spice, bool qemu);

/// Changes the kind of USB controller, with as many ports as the VM needs.
[[nodiscard]] Status setUsbController(VmConfig &config, UsbController controller);
/// Gives the USB controller more ports when the VM needs them and the controller can have them (USB-9).
[[nodiscard]] Status fitUsbPorts(VmConfig &config);
/// Adds a USB device of this computer for every start. The identifier of @p device is chosen here.
[[nodiscard]] Status addUsbDevice(VmConfig &config, UsbDeviceConfig device);
/// The same for a list that is still being edited.
void addUsbDevice(QList<UsbDeviceConfig> &devices, UsbDeviceConfig device);
/// Adds a card of this computer. Its identifier and place in the guest are chosen here.
[[nodiscard]] Status addCard(VmConfig &config, CardConfig card);
/// Adds a folder of this computer. Its identifier and place are chosen here.
[[nodiscard]] Status addSharedFolder(VmConfig &config, SharedFolderConfig folder);

/// Adds a serial port, connected to @p device of this computer or, when that is empty, to the
/// application (SER-12).
[[nodiscard]] Status addSerial(QList<SerialConfig> &serials, const QString &device = {});

/// Removes a serial port. The later ones move up, because the guest counts them that way.
[[nodiscard]] Status removeSerial(QList<SerialConfig> &serials, const QString &serialId);

/// Takes the VirtIO SCSI controller away when no disk is left on it. Nothing else changes.
void dropUnusedController(VmConfig &config);

/// Moves a disk or network card that is in the configuration to another connection or model.
[[nodiscard]] Status changeDiskBus(VmConfig &config, const QString &diskId, DiskBus bus);
[[nodiscard]] Status changeNicModel(VmConfig &config, const QString &nicId, NicModel model);

/// Gives a network card another position in the list, counted from 0. The guest finds the cards in
/// that order as far as their kinds allow it (NIC-11, NIC-12).
[[nodiscard]] Status moveNic(VmConfig &config, const QString &nicId, qsizetype position);

/// Changes the chipset. All devices get new places; what the new chipset does not have becomes
/// what resembles it most (HW-5). What cannot be changed that way is an error.
[[nodiscard]] Status changeChipset(VmConfig &config, Chipset chipset, const QString &machineVersion);

/// Lowest unused identifier with the given prefix, such as `disk0`.
[[nodiscard]] QString nextDiskId(const VmConfig &config);
[[nodiscard]] QString nextNicId(const VmConfig &config);

/// An empty CD drive on a free port of the SATA or IDE controller, not in the boot order.
[[nodiscard]] Result<CdromConfig> newCdrom(const VmConfig &config);

/// An empty floppy drive, not in the boot order.
[[nodiscard]] Result<FloppyConfig> newFloppy(const VmConfig &config);

/// A random locally administered unicast MAC address in the 52:54:00 range that is not
/// in @p taken.
[[nodiscard]] QString generateMac(const QSet<QString> &taken);

/// Identifiers of the disks, CD drives and floppy drives the firmware tries, in that order (CFG-23).
[[nodiscard]] QStringList bootOrder(const VmConfig &config);

/// Makes the firmware try exactly the devices in @p ids, in that order.
[[nodiscard]] Status setBootOrder(VmConfig &config, const QStringList &ids);

} // namespace Allocator

/// What the user chooses when creating a VM.
struct NewVmOptions {
    QString name;
    QString description;
    QString os;
    QString machineVersion;
    Accel accel = Accel::Kvm;
    int sockets = 1;
    /// For each socket.
    int cores = 2;
    qint64 memoryMiB = 2048;
    HardwareProfile hardware;
};

/// Builds the configuration of a new VM with one logged serial port and the chosen hardware.
/// Disks, CD drives and network cards are added by the caller, who also has to make the UEFI
/// variable store.
[[nodiscard]] Result<VmConfig> makeNewVm(const NewVmOptions &options, const QUuid &uuid, const QDateTime &created);

} // namespace PlasmaVm
