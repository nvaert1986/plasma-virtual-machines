// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config/allocator.h"

#include <KLocalizedString>

#include <QRandomGenerator>
#include <QTimeZone>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

QSet<QString> occupiedPorts(const VmConfig &config)
{
    QSet<QString> occupied;
    const QList<Hardware::UsedAddress> used = Hardware::usedAddresses(config);
    for (const Hardware::UsedAddress &device : used) {
        occupied.insert(device.address.bus);
    }
    return occupied;
}

/// The lowest free slot of a bus with room for several devices.
Result<PciAddress> freeSlot(const VmConfig &config, const QString &bus, int first, int last)
{
    QSet<int> taken;
    const QList<Hardware::UsedAddress> used = Hardware::usedAddresses(config);
    for (const Hardware::UsedAddress &device : used) {
        if (device.address.bus == bus) {
            taken.insert(device.address.slot);
        }
    }
    for (int slot = first; slot <= last; ++slot) {
        if (!taken.contains(slot)) {
            return PciAddress{bus, slot, 0};
        }
    }
    return fail(ErrorCode::Failure, i18n("The VM has no free place for another PCI device."));
}

/// Whether no USB disk has this port.
bool isUsbPortFree(const VmConfig &config, int port)
{
    return std::ranges::none_of(config.disks, [port](const DiskConfig &disk) {
        return disk.bus == DiskBus::Usb && disk.unit == port;
    });
}

/// The first port of @p candidates that no disk or CD drive uses.
Result<int> freeControllerPort(const VmConfig &config, const QList<int> &candidates)
{
    QSet<int> taken;
    for (const DiskConfig &disk : config.disks) {
        if (disk.bus == DiskBus::Sata || disk.bus == DiskBus::Ide) {
            taken.insert(disk.unit);
        }
    }
    for (const CdromConfig &cdrom : config.cdroms) {
        taken.insert(cdrom.unit);
    }
    for (const int port : candidates) {
        if (!taken.contains(port)) {
            return port;
        }
    }
    return fail(ErrorCode::Usage,
                i18n("The controller for disks and CD drives has only %1 ports, and all of them are used.", Hardware::controllerPorts(config.machine.chipset)));
}

/// On IDE a disk starts at the first and a CD drive at the second cable, as in a PC of the time.
QList<int> portOrder(Chipset chipset, bool cdrom)
{
    if (chipset == Chipset::I440fx) {
        return cdrom ? QList<int>{2, 3, 1, 0} : QList<int>{0, 1, 3, 2};
    }
    return {0, 1, 2, 3, 4, 5};
}

template<typename Container>
QString nextId(const Container &items, const QString &prefix)
{
    QSet<QString> used;
    for (const auto &item : items) {
        used.insert(item.id);
    }
    for (int number = 0;; ++number) {
        const QString candidate = prefix + QString::number(number);
        if (!used.contains(candidate)) {
            return candidate;
        }
    }
}

} // namespace

namespace Allocator
{

Status addPortGroup(VmConfig &config)
{
    QList<PciPort> &ports = config.machine.pciPorts;
    if (ports.size() + PortsPerGroup > Limits::MaxPciPorts) {
        return fail(ErrorCode::Failure, i18n("The VM already has the maximum number of PCI ports."));
    }

    QSet<int> usedSlots;
    QSet<int> usedChassis;
    QSet<QString> usedIds;
    for (const PciPort &port : std::as_const(ports)) {
        usedSlots.insert(port.slot);
        usedChassis.insert(port.chassis);
        usedIds.insert(port.id);
    }

    int slot = Limits::FirstPortSlot;
    while (slot <= Limits::LastPortSlot && usedSlots.contains(slot)) {
        ++slot;
    }
    if (slot > Limits::LastPortSlot) {
        return fail(ErrorCode::Failure, i18n("No free slot is left for more PCI ports."));
    }

    int chassis = 1;
    int idNumber = 0;
    for (int function = 0; function < PortsPerGroup; ++function) {
        while (usedChassis.contains(chassis)) {
            ++chassis;
        }
        while (usedIds.contains(u"rp"_s + QString::number(idNumber))) {
            ++idNumber;
        }
        if (chassis > 255) {
            return fail(ErrorCode::Failure, i18n("No free chassis number is left for more PCI ports."));
        }
        PciPort port;
        port.id = u"rp"_s + QString::number(idNumber);
        port.slot = slot;
        port.function = function;
        port.chassis = chassis;
        usedChassis.insert(chassis);
        usedIds.insert(port.id);
        ports.append(port);
    }
    return {};
}

Result<PciAddress> freePortAddress(VmConfig &config)
{
    const auto lowestFree = [&config]() -> QString {
        const QSet<QString> occupied = occupiedPorts(config);
        QList<PciPort> ordered = config.machine.pciPorts;
        std::ranges::sort(ordered, [](const PciPort &a, const PciPort &b) {
            return a.slot != b.slot ? a.slot < b.slot : a.function < b.function;
        });
        for (const PciPort &port : std::as_const(ordered)) {
            if (!occupied.contains(port.id)) {
                return port.id;
            }
        }
        return {};
    };

    QString portId = lowestFree();
    if (portId.isEmpty()) {
        if (const Status added = addPortGroup(config); !added) {
            return fail(added.error());
        }
        portId = lowestFree();
    }
    return PciAddress{portId, 0, 0};
}

Result<PciAddress> freeAddress(VmConfig &config, Hardware::Place place)
{
    if (config.machine.chipset == Chipset::I440fx) {
        return freeSlot(config, QString(I440fxBus), Limits::FirstI440fxSlot, Limits::LastI440fxSlot);
    }
    if (place == Hardware::Place::Express) {
        return freePortAddress(config);
    }
    if (!config.machine.pciBridge) {
        const Result<PciAddress> port = freePortAddress(config);
        if (!port) {
            return fail(port.error());
        }
        config.machine.pciBridge = port->bus;
    }
    return freeSlot(config, QString(PciBridgeId), 1, 31);
}

namespace
{

/// A free place after those of the present network cards, so that the guest finds a new card as
/// the last one (NIC-10). When there is none, any free place.
Result<PciAddress> addressAfterCards(VmConfig &config, Hardware::Place place)
{
    QList<int> last;
    int lastSlot = 0;
    const bool shared = config.machine.chipset == Chipset::I440fx || place == Hardware::Place::Conventional;
    for (const NicConfig &nic : std::as_const(config.nics)) {
        const Hardware::Place other = Hardware::placeOf(nic.model);
        if (other == Hardware::Place::None) {
            continue;
        }
        last = std::max(last, Hardware::guestPosition(config, nic.pci));
        if (config.machine.chipset == Chipset::I440fx || other == place) {
            lastSlot = std::max(lastSlot, nic.pci.slot);
        }
    }
    if (last.isEmpty()) {
        return freeAddress(config, place);
    }
    if (shared) {
        const bool old = config.machine.chipset == Chipset::I440fx;
        if (old || config.machine.pciBridge) {
            if (Result<PciAddress> after = freeSlot(config, old ? QString(I440fxBus) : QString(PciBridgeId), lastSlot + 1, old ? Limits::LastI440fxSlot : 31)) {
                return after;
            }
        }
        return freeAddress(config, place);
    }
    const auto firstAfter = [&config, &last]() -> std::optional<PciAddress> {
        const QSet<QString> occupied = occupiedPorts(config);
        std::optional<PciAddress> best;
        for (const PciPort &port : std::as_const(config.machine.pciPorts)) {
            const PciAddress address{port.id, 0, 0};
            const QList<int> position = Hardware::guestPosition(config, address);
            if (!occupied.contains(port.id) && position > last && (!best || position < Hardware::guestPosition(config, *best))) {
                best = address;
            }
        }
        return best;
    };
    if (const std::optional<PciAddress> address = firstAfter()) {
        return *address;
    }
    VmConfig larger = config;
    if (addPortGroup(larger)) {
        std::swap(config, larger);
        if (const std::optional<PciAddress> address = firstAfter()) {
            return *address;
        }
        std::swap(config, larger);
    }
    return freeAddress(config, place);
}

} // namespace

Status placeDisk(VmConfig &config, DiskConfig &disk)
{
    disk.pci = {};
    disk.unit = 0;
    switch (disk.bus) {
    case DiskBus::VirtioBlk:
    case DiskBus::Nvme: {
        const Result<PciAddress> address = freeAddress(config, Hardware::placeOf(disk.bus));
        if (!address) {
            return fail(address.error());
        }
        disk.pci = *address;
        return {};
    }
    case DiskBus::VirtioScsi: {
        if (!config.scsiController) {
            const Result<PciAddress> address = freeAddress(config, Hardware::Place::Express);
            if (!address) {
                return fail(address.error());
            }
            config.scsiController = *address;
        }
        for (int unit = 0; unit < Limits::MaxScsiDisks; ++unit) {
            const bool taken = std::ranges::any_of(config.disks, [unit](const DiskConfig &other) {
                return other.bus == DiskBus::VirtioScsi && other.unit == unit;
            });
            if (!taken) {
                disk.unit = unit;
                return {};
            }
        }
        return fail(ErrorCode::Usage, i18n("A virtual machine can have at most %1 SCSI disks.", Limits::MaxScsiDisks));
    }
    case DiskBus::LsiSas:
    case DiskBus::Lsi53c895a:
    case DiskBus::MegaSas:
    case DiskBus::Pvscsi: {
        if (!std::ranges::contains(config.scsiCards, disk.bus, &ScsiCard::model)) {
            const Result<PciAddress> address = freeAddress(config, Hardware::Place::Conventional);
            if (!address) {
                return fail(address.error());
            }
            config.scsiCards.append(ScsiCard{disk.bus, *address});
        }
        const int units = Hardware::scsiCardUnits(disk.bus);
        for (int unit = 0; unit < units; ++unit) {
            if (std::ranges::none_of(config.disks, [&disk, unit](const DiskConfig &other) {
                    return other.bus == disk.bus && other.unit == unit;
                })) {
                disk.unit = unit;
                return {};
            }
        }
        return fail(ErrorCode::Usage, i18n("%1 can have at most %2 disks.", Hardware::label(disk.bus), units));
    }
    case DiskBus::Sata:
    case DiskBus::Ide: {
        const Result<int> port = freeControllerPort(config, portOrder(config.machine.chipset, false));
        if (!port) {
            return fail(port.error());
        }
        disk.unit = *port;
        return {};
    }
    case DiskBus::Usb: {
        VmConfig next = config;
        next.disks.append(disk);
        if (const Status fits = fitUsbPorts(next); !fits) {
            return fits;
        }
        config.input.usbPorts = next.input.usbPorts;
        for (int port = Hardware::FirstUsbDiskPort; port <= Hardware::usbPorts(config.input); ++port) {
            if (isUsbPortFree(config, port)) {
                disk.unit = port;
                return {};
            }
        }
        return fail(ErrorCode::Usage, i18n("The USB controller of the virtual machine has no free port."));
    }
    }
    return {};
}

Status fitUsbPorts(VmConfig &config)
{
    // A stick never uses the port of the tablet, so that one counts even without a tablet.
    const bool sticks = std::ranges::contains(config.disks, DiskBus::Usb, &DiskConfig::bus);
    const int needed = Hardware::usedUsbPorts(config) + (sticks && !config.input.tablet ? 1 : 0);
    if (needed <= Hardware::usbPorts(config.input)) {
        return {};
    }
    if (config.input.usbController != UsbController::Xhci || needed > Limits::MaxUsbPorts) {
        return fail(ErrorCode::Usage,
                    i18n("The USB controller of the virtual machine has only %1 ports. A USB 3 controller can have %2.",
                         Hardware::usbPorts(config.input),
                         Limits::MaxUsbPorts));
    }
    config.input.usbPorts = Limits::MaxUsbPorts;
    return {};
}

Status setUsbController(VmConfig &config, UsbController controller)
{
    if (config.input.usbController == controller) {
        return {};
    }
    VmConfig next = config;
    next.input.usbController = controller;
    next.input.usbPorts = InputConfig{}.usbPorts;
    if (const Status fits = fitUsbPorts(next); !fits) {
        return fits;
    }
    config = std::move(next);
    return {};
}

void addUsbDevice(QList<UsbDeviceConfig> &devices, UsbDeviceConfig device)
{
    device.id = nextId(devices, u"usbdev"_s);
    devices.append(std::move(device));
}

Status addUsbDevice(VmConfig &config, UsbDeviceConfig device)
{
    VmConfig next = config;
    addUsbDevice(next.usbDevices, std::move(device));
    if (const Status fits = fitUsbPorts(next); !fits) {
        return fits;
    }
    if (const Status valid = next.check(); !valid) {
        return valid;
    }
    config = std::move(next);
    return {};
}

Status addCard(VmConfig &config, CardConfig card)
{
    VmConfig next = config;
    if (next.cards.size() >= Limits::MaxCards) {
        return fail(ErrorCode::Usage, i18n("A virtual machine can have at most %1 cards of this computer.", Limits::MaxCards));
    }
    const bool twice = std::ranges::any_of(next.cards, [&card](const CardConfig &present) {
        return present.address == card.address && !(present.part && card.part);
    });
    if (twice) {
        return fail(ErrorCode::Usage, i18n("The virtual machine has this card already."));
    }
    card.id = nextId(next.cards, u"card"_s);
    const Result<PciAddress> address = freeAddress(next, Hardware::Place::Express);
    if (!address) {
        return fail(address.error());
    }
    card.pci = *address;
    next.cards.append(std::move(card));
    if (const Status valid = next.check(); !valid) {
        return valid;
    }
    config = std::move(next);
    return {};
}

Status addSharedFolder(VmConfig &config, SharedFolderConfig folder)
{
    VmConfig next = config;
    folder.id = nextId(next.sharedFolders, u"share"_s);
    const Result<PciAddress> address = freeAddress(next, Hardware::Place::Express);
    if (!address) {
        return fail(address.error());
    }
    folder.pci = *address;
    next.sharedFolders.append(folder);
    if (const Status valid = next.check(); !valid) {
        return valid;
    }
    config = std::move(next);
    return {};
}

void dropUnusedController(VmConfig &config)
{
    const bool used = std::ranges::any_of(config.disks, [](const DiskConfig &disk) {
        return disk.bus == DiskBus::VirtioScsi;
    });
    if (!used) {
        config.scsiController.reset();
    }
    config.scsiCards.removeIf([&config](const ScsiCard &card) {
        return !std::ranges::contains(config.disks, card.model, &DiskConfig::bus);
    });
}

Status placeNic(VmConfig &config, NicConfig &nic)
{
    nic.pci = {};
    const Hardware::Place place = Hardware::placeOf(nic.model);
    if (place == Hardware::Place::None) {
        return {};
    }
    const Result<PciAddress> address = addressAfterCards(config, place);
    if (!address) {
        return fail(address.error());
    }
    nic.pci = *address;
    return {};
}

Status setSoundModel(VmConfig &config, SoundModel model)
{
    VmConfig next = config;
    next.sound.model = model;
    next.sound.microphone = next.sound.microphone && model != SoundModel::None;
    next.sound.pci.reset();
    if (model == SoundModel::Hda && next.machine.chipset == Chipset::Q35) {
        next.sound.pci = PciAddress{QString(Q35RootBus), Limits::Q35HdaSlot, 0};
    } else if (Hardware::placeOf(model) != Hardware::Place::None) {
        const Result<PciAddress> address = freeAddress(next, Hardware::placeOf(model));
        if (!address) {
            return fail(address.error());
        }
        next.sound.pci = *address;
    }
    config = std::move(next);
    return {};
}

Status setBalloon(VmConfig &config, bool enabled)
{
    if (enabled == config.memory.balloon.has_value()) {
        return {};
    }
    VmConfig next = config;
    next.memory.balloon.reset();
    if (enabled) {
        const Result<PciAddress> address = freeAddress(next, Hardware::Place::Express);
        if (!address) {
            return fail(address.error());
        }
        next.memory.balloon = *address;
    }
    config = std::move(next);
    return {};
}

Status setRng(VmConfig &config, bool enabled)
{
    if (enabled == config.rng.enabled) {
        return {};
    }
    VmConfig next = config;
    next.rng = RngConfig{enabled, std::nullopt};
    if (enabled) {
        const Result<PciAddress> address = freeAddress(next, Hardware::Place::Express);
        if (!address) {
            return fail(address.error());
        }
        next.rng.pci = *address;
    }
    config = std::move(next);
    return {};
}

Status setWatchdog(VmConfig &config, bool enabled, WatchdogAction action)
{
    VmConfig next = config;
    next.watchdog.enabled = enabled;
    next.watchdog.action = action;
    if (!enabled || next.machine.chipset == Chipset::Q35) {
        next.watchdog.pci.reset();
    } else if (!next.watchdog.pci) {
        const Result<PciAddress> address = freeAddress(next, Hardware::Place::Conventional);
        if (!address) {
            return fail(address.error());
        }
        next.watchdog.pci = *address;
    }
    config = std::move(next);
    return {};
}

Status setVsock(VmConfig &config, qint64 number)
{
    VmConfig next = config;
    next.vsock.number = number;
    if (number == 0) {
        next.vsock.pci.reset();
    } else if (!next.vsock.pci) {
        const Result<PciAddress> address = freeAddress(next, Hardware::Place::Express);
        if (!address) {
            return fail(address.error());
        }
        next.vsock.pci = *address;
    }
    config = std::move(next);
    return {};
}

qint64 freeVsockNumber(const QSet<qint64> &taken)
{
    qint64 number = Limits::MinVsockNumber;
    while (taken.contains(number)) {
        ++number;
    }
    return number;
}

Status setMemoryBlock(VmConfig &config, const QString &name, int sizeMiB)
{
    VmConfig next = config;
    next.memoryBlock.name = name;
    next.memoryBlock.sizeMiB = name.isEmpty() ? 0 : sizeMiB;
    if (name.isEmpty()) {
        next.memoryBlock.pci.reset();
    } else if (!next.memoryBlock.pci) {
        const Result<PciAddress> address = freeAddress(next, Hardware::Place::Conventional);
        if (!address) {
            return fail(address.error());
        }
        next.memoryBlock.pci = *address;
    }
    config = std::move(next);
    return {};
}

Status setSmartcard(VmConfig &config, SmartcardConfig card)
{
    VmConfig next = config;
    card.pci = config.smartcard.pci;
    if (card.source == CardSource::None) {
        card.pci.reset();
    } else if (!card.pci) {
        const Result<PciAddress> address = freeAddress(next, Hardware::Place::Conventional);
        if (!address) {
            return fail(address.error());
        }
        card.pci = *address;
    }
    if (card.source != CardSource::Certificates) {
        card.folder.clear();
        card.certificates.clear();
    }
    next.smartcard = std::move(card);
    config = std::move(next);
    return {};
}

Status setGuestAgents(VmConfig &config, bool spice, bool qemu)
{
    VmConfig next = config;
    next.agents.spice = spice;
    next.agents.qemu = qemu;
    if (!spice && !qemu) {
        next.agents.pci.reset();
    } else if (!next.agents.pci) {
        const Result<PciAddress> address = freeAddress(next, Hardware::Place::Express);
        if (!address) {
            return fail(address.error());
        }
        next.agents.pci = *address;
    }
    config = std::move(next);
    return {};
}

Status addSerial(QList<SerialConfig> &serials, const QString &device)
{
    if (serials.size() >= Limits::MaxSerials) {
        return fail(ErrorCode::Usage, i18n("A virtual machine can have at most %1 serial ports.", Limits::MaxSerials));
    }
    serials.append(SerialConfig{u"serial"_s + QString::number(serials.size()), device.isEmpty() ? SerialBackend::Socket : SerialBackend::Host, true, device});
    return {};
}

Status removeSerial(QList<SerialConfig> &serials, const QString &serialId)
{
    if (serials.removeIf([&serialId](const SerialConfig &serial) {
            return serial.id == serialId;
        })
        == 0) {
        return fail(ErrorCode::NotFound, i18n("There is no serial port named %1.", serialId));
    }
    for (qsizetype i = 0; i < serials.size(); ++i) {
        serials[i].id = u"serial"_s + QString::number(i);
    }
    return {};
}

Status changeDiskBus(VmConfig &config, const QString &diskId, DiskBus bus)
{
    VmConfig next = config;
    const auto found = std::ranges::find(next.disks, diskId, &DiskConfig::id);
    if (found == next.disks.end()) {
        return fail(ErrorCode::NotFound, i18n("There is no disk named %1.", diskId));
    }
    if (found->bus == bus) {
        return {};
    }
    const qsizetype index = found - next.disks.begin();
    DiskConfig disk = next.disks.takeAt(index);
    if (disk.ssd == Hardware::ssdByDefault(disk.bus)) {
        disk.ssd = Hardware::ssdByDefault(bus);
    }
    disk.bus = bus;
    disk.ioThread = disk.ioThread && Hardware::canHaveIoThread(bus);
    if (const Status placed = placeDisk(next, disk); !placed) {
        return placed;
    }
    next.disks.insert(index, disk);
    dropUnusedController(next);
    config = std::move(next);
    return {};
}

Status moveNic(VmConfig &config, const QString &nicId, qsizetype position)
{
    const auto found = std::ranges::find(config.nics, nicId, &NicConfig::id);
    if (found == config.nics.end()) {
        return fail(ErrorCode::NotFound, i18n("There is no network card named %1.", nicId));
    }
    if (position < 0 || position >= config.nics.size()) {
        return fail(ErrorCode::Usage, i18n("The position must be between 1 and %1.", config.nics.size()));
    }
    // Before the copy: after it the lists are shared, and begin() would give a list of its own.
    const qsizetype from = std::distance(config.nics.begin(), found);
    VmConfig next = config;
    next.nics.move(from, position);
    // The places stay and are handed out again in the new order, for each kind of card.
    const auto kind = [&next](const NicConfig &nic) {
        const Hardware::Place place = Hardware::placeOf(nic.model);
        return next.machine.chipset == Chipset::I440fx && place != Hardware::Place::None ? Hardware::Place::Conventional : place;
    };
    for (const Hardware::Place place : {Hardware::Place::Express, Hardware::Place::Conventional}) {
        QList<PciAddress> places;
        for (const NicConfig &nic : std::as_const(next.nics)) {
            if (kind(nic) == place) {
                places.append(nic.pci);
            }
        }
        std::ranges::sort(places, {}, [&next](const PciAddress &address) {
            return Hardware::guestPosition(next, address);
        });
        for (NicConfig &nic : next.nics) {
            if (kind(nic) == place) {
                nic.pci = places.takeFirst();
            }
        }
    }
    config = std::move(next);
    return {};
}

Status changeNicModel(VmConfig &config, const QString &nicId, NicModel model)
{
    VmConfig next = config;
    const auto found = std::ranges::find(next.nics, nicId, &NicConfig::id);
    if (found == next.nics.end()) {
        return fail(ErrorCode::NotFound, i18n("There is no network card named %1.", nicId));
    }
    if (found->model == model) {
        return {};
    }
    const qsizetype index = found - next.nics.begin();
    NicConfig nic = next.nics.takeAt(index);
    const Hardware::Place before = Hardware::placeOf(nic.model);
    nic.model = model;
    if (!Hardware::canHaveMtu(nic)) {
        nic.mtu = 0;
    }
    // A card of the same kind stays where it is, so that the order of the cards does too.
    if (Hardware::placeOf(model) != before) {
        if (const Status placed = placeNic(next, nic); !placed) {
            return placed;
        }
    }
    next.nics.insert(index, nic);
    config = std::move(next);
    return {};
}

Status changeChipset(VmConfig &config, Chipset chipset, const QString &machineVersion)
{
    VmConfig next = config;
    next.machine.version = machineVersion;
    if (chipset != config.machine.chipset) {
        next.machine.chipset = chipset;
        next.machine.pciPorts.clear();
        next.machine.pciBridge.reset();
        next.scsiController.reset();
        next.scsiCards.clear();
        next.disks.clear();
        next.sharedFolders.clear();
        next.nics.clear();
        next.cdroms.clear();
        next.sound.pci.reset();
        next.rng.pci.reset();
        const bool balloon = next.memory.balloon.has_value();
        next.memory.balloon.reset();
        next.watchdog.pci.reset();
        next.vsock = {};
        next.memoryBlock = {};
        next.smartcard = {};
        next.cards.clear();
        if (chipset != Chipset::Q35) {
            next.machine.iommu = Iommu::None;
        }
        next.agents = {};
        if (chipset == Chipset::Q35) {
            if (!next.floppies.isEmpty()) {
                return fail(ErrorCode::Usage, i18n("The Q35 chipset has no floppy drives. Remove them first."));
            }
            if (const Status added = addPortGroup(next); !added) {
                return added;
            }
        } else if (next.tpm.enabled || (next.uefi && next.uefi->secureBoot)) {
            return fail(ErrorCode::Usage, i18n("The i440FX chipset has no Secure Boot and no TPM. Switch them off first."));
        }
        if (next.rng.enabled) {
            const Result<PciAddress> address = freeAddress(next, Hardware::Place::Express);
            if (!address) {
                return fail(address.error());
            }
            next.rng.pci = *address;
        }
        if (const Status changed = setBalloon(next, balloon); !changed) {
            return changed;
        }
        if (const Status changed = setGuestAgents(next, config.agents.spice, config.agents.qemu); !changed) {
            return changed;
        }
        if (const Status changed = setWatchdog(next, config.watchdog.enabled, config.watchdog.action); !changed) {
            return changed;
        }
        if (const Status changed = setVsock(next, config.vsock.number); !changed) {
            return changed;
        }
        if (const Status changed = setSmartcard(next, config.smartcard); !changed) {
            return changed;
        }
        if (const Status changed = setMemoryBlock(next, config.memoryBlock.name, config.memoryBlock.sizeMiB); !changed) {
            return changed;
        }
        for (const CardConfig &present : std::as_const(config.cards)) {
            CardConfig card = present;
            const Result<PciAddress> address = freeAddress(next, Hardware::Place::Express);
            if (!address) {
                return fail(address.error());
            }
            card.pci = *address;
            next.cards.append(card);
        }
        for (const SharedFolderConfig &present : std::as_const(config.sharedFolders)) {
            SharedFolderConfig folder = present;
            const Result<PciAddress> address = freeAddress(next, Hardware::Place::Express);
            if (!address) {
                return fail(address.error());
            }
            folder.pci = *address;
            next.sharedFolders.append(folder);
        }
        for (DiskConfig disk : std::as_const(config.disks)) {
            disk.bus = Hardware::nearest(chipset, disk.bus);
            disk.ioThread = disk.ioThread && Hardware::canHaveIoThread(disk.bus);
            if (const Status placed = placeDisk(next, disk); !placed) {
                return placed;
            }
            next.disks.append(disk);
        }
        for (CdromConfig cdrom : std::as_const(config.cdroms)) {
            const Result<int> port = freeControllerPort(next, portOrder(chipset, true));
            if (!port) {
                return fail(port.error());
            }
            cdrom.unit = *port;
            next.cdroms.append(cdrom);
        }
        for (NicConfig nic : std::as_const(config.nics)) {
            nic.model = Hardware::nearest(chipset, nic.model);
            if (!Hardware::canHaveMtu(nic)) {
                nic.mtu = 0;
            }
            if (const Status placed = placeNic(next, nic); !placed) {
                return placed;
            }
            next.nics.append(nic);
        }
        if (const Status sound = setSoundModel(next, Hardware::nearest(chipset, config.sound.model)); !sound) {
            return sound;
        }
    }
    if (const Status valid = next.check(); !valid) {
        return valid;
    }
    config = std::move(next);
    return {};
}

QString nextDiskId(const VmConfig &config)
{
    return nextId(config.disks, u"disk"_s);
}

QString nextNicId(const VmConfig &config)
{
    return nextId(config.nics, u"net"_s);
}

Result<CdromConfig> newCdrom(const VmConfig &config)
{
    if (config.cdroms.size() >= Limits::MaxCdroms) {
        return fail(ErrorCode::Usage, i18n("A virtual machine can have at most %1 CD drives.", Limits::MaxCdroms));
    }
    const Result<int> port = freeControllerPort(config, portOrder(config.machine.chipset, true));
    if (!port) {
        return fail(port.error());
    }
    CdromConfig cdrom;
    cdrom.id = nextId(config.cdroms, u"cd"_s);
    cdrom.unit = *port;
    return cdrom;
}

Result<FloppyConfig> newFloppy(const VmConfig &config)
{
    if (config.machine.chipset != Chipset::I440fx) {
        return fail(ErrorCode::Usage, i18n("Only the i440FX chipset has floppy drives."));
    }
    for (int unit = 0; unit < Limits::MaxFloppies; ++unit) {
        const bool taken = std::ranges::any_of(config.floppies, [unit](const FloppyConfig &floppy) {
            return floppy.unit == unit;
        });
        if (!taken) {
            FloppyConfig floppy;
            floppy.id = nextId(config.floppies, u"fd"_s);
            floppy.unit = unit;
            return floppy;
        }
    }
    return fail(ErrorCode::Usage, i18n("A virtual machine can have at most %1 floppy drives.", Limits::MaxFloppies));
}

QStringList bootOrder(const VmConfig &config)
{
    QMap<int, QString> ordered;
    for (const DiskConfig &disk : config.disks) {
        if (disk.bootIndex) {
            ordered.insert(*disk.bootIndex, disk.id);
        }
    }
    for (const CdromConfig &cdrom : config.cdroms) {
        if (cdrom.bootIndex) {
            ordered.insert(*cdrom.bootIndex, cdrom.id);
        }
    }
    for (const FloppyConfig &floppy : config.floppies) {
        if (floppy.bootIndex) {
            ordered.insert(*floppy.bootIndex, floppy.id);
        }
    }
    return ordered.values();
}

Status setBootOrder(VmConfig &config, const QStringList &ids)
{
    QHash<QString, int> positions;
    for (const QString &id : ids) {
        const auto hasId = [&id](const auto &device) {
            return device.id == id;
        };
        if (!std::ranges::any_of(config.disks, hasId) && !std::ranges::any_of(config.cdroms, hasId) && !std::ranges::any_of(config.floppies, hasId)) {
            return fail(ErrorCode::NotFound, i18n("There is no disk, CD drive or floppy drive named %1.", id));
        }
        if (positions.contains(id)) {
            return fail(ErrorCode::Usage, i18n("%1 is named more than once.", id));
        }
        positions.insert(id, static_cast<int>(positions.size()) + 1);
    }
    const auto apply = [&positions](auto &devices) {
        for (auto &device : devices) {
            device.bootIndex.reset();
            if (const auto found = positions.constFind(device.id); found != positions.cend()) {
                device.bootIndex = *found;
            }
        }
    };
    apply(config.disks);
    apply(config.cdroms);
    apply(config.floppies);
    return {};
}

QString generateMac(const QSet<QString> &taken)
{
    for (;;) {
        const quint32 random = QRandomGenerator::system()->generate();
        const QString mac = u"52:54:00:%1:%2:%3"_s.arg((random >> 16U) & 0xffU, 2, 16, QLatin1Char('0'))
                                .arg((random >> 8U) & 0xffU, 2, 16, QLatin1Char('0'))
                                .arg(random & 0xffU, 2, 16, QLatin1Char('0'));
        if (!taken.contains(mac)) {
            return mac;
        }
    }
}

} // namespace Allocator

Result<VmConfig> makeNewVm(const NewVmOptions &options, const QUuid &uuid, const QDateTime &created)
{
    VmConfig config;
    config.formatVersion = CurrentFormatVersion;
    config.uuid = uuid;
    config.name = options.name;
    config.description = options.description;
    config.os = options.os;
    // Whole seconds, which is what the file keeps.
    config.created = QDateTime::fromSecsSinceEpoch(created.toSecsSinceEpoch(), QTimeZone::UTC);
    config.revision = 0;
    const HardwareProfile &hardware = options.hardware;
    config.machine.chipset = hardware.chipset;
    config.machine.version = options.machineVersion;
    config.machine.accel = options.accel;
    config.machine.firmware = hardware.firmware;
    config.machine.clock = hardware.clock;
    if (hardware.firmware == Firmware::Uefi) {
        config.uefi = UefiConfig{hardware.secureBoot, u"uefi/variables.fd"_s, DiskFormat::Qcow2};
    }
    config.tpm.enabled = hardware.tpm;
    if (hardware.generationId) {
        config.machine.generationId = QUuid::createUuid();
    }
    const bool kvm = options.accel == Accel::Kvm;
    config.cpu.model = !kvm && hardware.cpu == CpuModel::Host ? CpuModel::Max : hardware.cpu;
    config.cpu.hyperv = hardware.hyperv && kvm;
    config.cpu.sockets = options.sockets;
    config.cpu.cores = options.cores;
    config.cpu.threads = 1;
    config.memory.sizeMiB = options.memoryMiB;
    config.video.model = hardware.video;
    config.input.tablet = hardware.tablet;
    config.input.usbController = hardware.usbController;
    config.serials.append(SerialConfig{u"serial0"_s, SerialBackend::Socket, true});

    if (config.machine.chipset == Chipset::Q35) {
        if (const Status added = Allocator::addPortGroup(config); !added) {
            return fail(added.error());
        }
    }
    if (hardware.rng) {
        const Result<PciAddress> address = Allocator::freeAddress(config, Hardware::Place::Express);
        if (!address) {
            return fail(address.error());
        }
        config.rng.enabled = true;
        config.rng.pci = *address;
    }
    if (const Status sound = Allocator::setSoundModel(config, hardware.sound); !sound) {
        return fail(sound.error());
    }
    config.sound.output = hardware.soundOutput;
    if (const Status agents = Allocator::setGuestAgents(config, hardware.agents, hardware.agents); !agents) {
        return fail(agents.error());
    }
    for (int i = 0; i < hardware.floppies; ++i) {
        const Result<FloppyConfig> floppy = Allocator::newFloppy(config);
        if (!floppy) {
            return fail(floppy.error());
        }
        config.floppies.append(*floppy);
    }

    if (const Status valid = config.check(); !valid) {
        return fail(valid.error());
    }
    return config;
}

} // namespace PlasmaVm
