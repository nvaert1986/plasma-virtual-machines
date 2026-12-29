// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/vmmanager.h"

#include "browse/browsing.h"
#include "manage/encrypteddisks.h"

#include "manage/sharedimages.h"

#include "config/vmstore.h"
#include "firmware/uefiimages.h"
#include "host/physicaldisks.h"
#include "host/qemuprobe.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/systemd.h"
#include "lifecycle/throwaway.h"
#include "lifecycle/vmcontrol.h"
#include "manage/templates.h"
#include "qemu/qemuimg.h"
#include "registry/groups.h"
#include "registry/localaccess.h"
#include "snapshot/snapshots.h"
#include "storage/diskimport.h"
#include "unattended/firststart.h"
#include "unattended/unattendedinstall.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::VmManager
{

namespace
{

constexpr QLatin1StringView DefaultVariables("uefi/variables.fd");

struct Attachable {
    DiskFormat format = DiskFormat::Raw;
    bool encrypted = false;
};
Result<Attachable> attachableFormat(const QString &file, const QString &statedFormat, const QString &folder, const VmConfig &config)
{
    const Result<ImageInfo> info = QemuImg::info(Paths::qemuImgBinary(), file, statedFormat);
    if (!info) {
        return fail(info.error());
    }
    // The format is read once and recorded; QEMU is never left to guess it (GEN-5).
    if (info->format == u"raw"_s) {
        return Attachable{DiskFormat::Raw, false};
    }
    if (info->format == u"qcow2"_s) {
        return Attachable{DiskFormat::Qcow2, false};
    }
    if (info->format == u"luks"_s) {
        // One of this application, when the password finds a qcow2 image in it. All disks of a VM have one
        // password.
        if (const Status opens = EncryptedDisks::checkForNew(folder, config, {file}); !opens) {
            return fail(opens.error());
        }
        return Attachable{DiskFormat::Qcow2, true};
    }
    return fail(ErrorCode::Usage, i18n("%1 is a %2 image. Only qcow2 and raw images can be used in place; import it instead.", file, info->format));
}

/// The variables that get a new file must not be those that a snapshot needs (SNAP-10): the snapshot
/// is inside that file.
Status checkStoreUnused(const VmConfig &next, const QString &folder)
{
    return next.uefi ? Snapshots::checkUnused(folder, VmStore::resolvePath(folder, next.uefi->variables)) : Status{};
}

} // namespace

QString freeImagePath(const QString &folder, const QString &diskId)
{
    const QDir disks(QDir(folder).filePath(QString(VmStore::DisksDirName)));
    QString path = disks.filePath(diskId + u".qcow2"_s);
    for (int number = 2; QFileInfo::exists(path); ++number) {
        path = disks.filePath(u"%1-%2.qcow2"_s.arg(diskId).arg(number));
    }
    return path;
}

Status checkName(const QString &name, const Inventory &inventory, const QString &exceptFolder)
{
    if (!isValidVmName(name)) {
        return fail(
            ErrorCode::Usage,
            i18n("\"%1\" cannot be used as a name. Use 1 to 64 letters, digits, dots, underscores and hyphens, starting with a letter or digit.", name));
    }
    if (inventory.nameTaken(name, exceptFolder)) {
        return fail(ErrorCode::WrongState, i18n("A virtual machine named \"%1\" already exists.", name));
    }
    return {};
}

void makeAnother(VmConfig &config, const Inventory &inventory)
{
    QSet<QString> takenMacs = inventory.macs();
    if (config.vsock.number != 0) {
        config.vsock.number = Allocator::freeVsockNumber(inventory.vsockNumbers());
    }
    const QUuid before = config.uuid;
    config.uuid = QUuid::createUuid();
    if (config.machine.generationId) {
        config.machine.generationId = QUuid::createUuid();
    }
    for (NicConfig &nic : config.nics) {
        nic.mac = Allocator::generateMac(takenMacs);
        takenMacs.insert(nic.mac);
        // A mirror of another card of the same VM.
        if (nic.port.mirror.vm == before) {
            nic.port.mirror.vm = config.uuid;
        }
    }
}

Status makeLocationKnown(const QString &location)
{
    // As it is now: a copy can take a long time.
    return Registry::change([&location](Registry &registry) {
        return registry.locations().contains(location) ? Status() : registry.addLocation(location);
    });
}

Result<qint64> diskSize(const KnownVm &vm, const DiskConfig &disk)
{
    if (disk.physical) {
        return disk.physical->sizeBytes;
    }
    if (disk.encrypted) {
        if (const Status opens = EncryptedDisks::checkImage(VmStore::resolvePath(vm.folder, disk.file), vm.validConfig()); !opens) {
            return fail(opens.error());
        }
    }
    const Result<ImageInfo> image = QemuImg::info(Paths::qemuImgBinary(), VmStore::resolvePath(vm.folder, disk.file), QemuImg::formatOf(disk));
    if (!image) {
        return fail(image.error());
    }
    return image->virtualSizeBytes;
}

bool canGrowWhileRunning(DiskBus bus)
{
    return bus == DiskBus::VirtioBlk || bus == DiskBus::VirtioScsi;
}

Result<qint64> growDisk(const KnownVm &vm, const DiskConfig &disk, qint64 sizeBytes)
{
    if (disk.physical) {
        return fail(ErrorCode::WrongState, i18n("%1 is a physical disk, which has the size that it has.", disk.id));
    }
    if (disk.readOnly) {
        return fail(ErrorCode::WrongState, i18n("%1 is write-protected.", disk.id));
    }
    if (const Status usual = vm.config ? Templates::checkNoTemplate(*vm.config) : Status(); !usual) {
        return fail(usual.error());
    }
    if (const Status kept = vm.config ? Throwaway::checkKept(*vm.config) : Status(); !kept) {
        return fail(kept.error());
    }
    const Result<qint64> present = diskSize(vm, disk);
    if (!present) {
        return fail(present.error());
    }
    constexpr qint64 BytesPerMiB = 1024LL * 1024;
    if (sizeBytes > MaxDiskBytes) {
        return fail(ErrorCode::Usage, i18n("A disk can be at most %1.", KFormat().formatByteSize(static_cast<double>(MaxDiskBytes))));
    }
    const qint64 wanted = (sizeBytes + BytesPerMiB - 1) / BytesPerMiB * BytesPerMiB;
    if (sizeBytes <= *present) {
        return fail(ErrorCode::Usage,
                    i18n("%1 already has a size of %2. A disk can only become larger.", disk.id, KFormat().formatByteSize(static_cast<double>(*present))));
    }
    const bool running = isRunningFromFolder(vm);
    if (const Status room = running ? Status() : Browsing::makeRoom(vm); !room) {
        return fail(room.error());
    }
    Status live =
        fail(ErrorCode::WrongState, i18n("With this connection the guest does not notice a larger disk while it runs. Shut the virtual machine down first."));
    if (running && canGrowWhileRunning(disk.bus)) {
        live = VmControl::growDisk(vm, disk.id, wanted);
        if (live) {
            return wanted;
        }
    }
    // A disk that was added after the start is not in use yet. For one that is, the lock of QEMU
    // on the image makes this fail.
    if (const Status done = QemuImg::grow(Paths::qemuImgBinary(), VmStore::resolvePath(vm.folder, disk.file), QemuImg::formatOf(disk), wanted); !done) {
        return fail(running ? live.error() : done.error());
    }
    return wanted;
}

Result<AddedDisk> addDisk(VmConfig &config, const QString &folder, const DiskSource &source, DiskBus bus, bool readOnly, const TaskControl &control)
{
    AddedDisk added;
    DiskConfig disk;
    disk.id = Allocator::nextDiskId(config);
    disk.bus = bus;
    disk.readOnly = readOnly;
    disk.ssd = Hardware::ssdByDefault(bus);
    added.id = disk.id;

    // The address comes first: when none is left, no image has been made yet.
    VmConfig next = config;
    if (const Status placed = Allocator::placeDisk(next, disk); !placed) {
        return fail(placed.error());
    }
    if (readOnly && !Hardware::canBeReadOnly(bus)) {
        return fail(ErrorCode::Usage, i18n("A disk on %1 cannot be read-only.", Hardware::label(bus)));
    }

    if (source.kind == DiskSource::Kind::Physical) {
        const Result<PhysicalDisks::Disk> found = PhysicalDisks::find(PhysicalDisks::read(HostUse::thisComputer()), source.file);
        if (!found) {
            return fail(found.error());
        }
        if (const QString reason = PhysicalDisks::problem(*found); !reason.isEmpty()) {
            return fail(ErrorCode::Busy, reason);
        }
        if (found->readOnly && !readOnly) {
            return fail(ErrorCode::Usage, i18n("The physical disk %1 is write-protected. Connect it read-only.", PhysicalDisks::title(*found)));
        }
        if (source.identity && found->identity != *source.identity) {
            return fail(ErrorCode::NotFound, i18n("The physical disk %1 is not the one that was chosen any more.", source.file));
        }
        disk.file = found->lastingName;
        disk.physical = found->identity;
        disk.format = DiskFormat::Raw;
        added.imagePath = disk.file;
    } else if (source.kind == DiskSource::Kind::UseInPlace) {
        added.imagePath = QDir::cleanPath(QDir(source.file).absolutePath());
        const Result<Attachable> format = attachableFormat(added.imagePath, source.format, folder, config);
        if (!format) {
            return fail(format.error());
        }
        disk.format = format->format;
        disk.encrypted = format->encrypted;
    } else {
        if (!QDir(folder).mkpath(QString(VmStore::DisksDirName))) {
            return fail(ErrorCode::Io, i18n("Cannot create the disks folder in %1.", folder));
        }
        added.imagePath = freeImagePath(folder, disk.id);
        disk.format = DiskFormat::Qcow2;
        disk.encrypted = source.encrypt;
        if (source.encrypt) {
            // All disks of a VM have one password.
            if (const Status same = EncryptedDisks::checkForNew(folder, config); !same) {
                return fail(same.error());
            }
        }
        if (source.kind == DiskSource::Kind::New) {
            const Status made = source.encrypt ? QemuImg::createEncrypted(Paths::qemuImgBinary(), added.imagePath, source.sizeBytes)
                                               : QemuImg::createQcow2(Paths::qemuImgBinary(), added.imagePath, source.sizeBytes);
            if (!made) {
                return fail(made.error());
            }
        } else {
            const QString file = QDir::cleanPath(QDir(source.file).absolutePath());
            QString format = source.format;
            if (format.isEmpty()) {
                const Result<ImageInfo> info = DiskImport::inspect(Paths::qemuImgBinary(), file);
                if (!info) {
                    return fail(info.error());
                }
                if (info->format == u"raw"_s) {
                    return fail(ErrorCode::Usage, i18n("%1 was not recognised as a disk image. If it holds plain disk content, state the format raw.", file));
                }
                format = info->format;
            }
            if (const Status converted = DiskImport::convert(Paths::qemuImgBinary(), file, format, added.imagePath, control, QemuImg::formatOf(disk));
                !converted) {
                return fail(converted.error());
            }
        }
        added.createdFile = true;
    }

    disk.file = VmStore::storablePath(folder, added.imagePath);
    if (Allocator::bootOrder(next).isEmpty()) {
        disk.bootIndex = 1;
    }
    next.disks.append(disk);
    if (const Status valid = next.check(); !valid) {
        if (added.createdFile) {
            QFile::remove(added.imagePath);
        }
        return fail(valid.error());
    }
    config = std::move(next);
    return added;
}

NicLink linkOf(const NicConfig &nic)
{
    return NicLink{nic.backend, nic.bridge, nic.network, nic.hostInterface, nic.port};
}

Status checkLink(const NicLink &link)
{
    if (link.backend == NicBackend::Bridge && !isInterfaceName(link.bridge)) {
        return fail(ErrorCode::Usage,
                    link.bridge.isEmpty() ? i18n("Give the name of the bridge.") : i18n("\"%1\" cannot be the name of a bridge.", link.bridge));
    }
    if (link.backend == NicBackend::Internal && !isNetworkName(link.network)) {
        return fail(ErrorCode::Usage,
                    link.network.isEmpty()
                        ? i18n("Give the internal network a name.")
                        : i18n("\"%1\" cannot be the name of a network. Use at most 32 letters without accents, digits, \"-\" or \"_\".", link.network));
    }
    if (link.backend == NicBackend::Internal && !link.hostInterface.isEmpty() && !isInterfaceName(link.hostInterface)) {
        return fail(ErrorCode::Usage, i18n("\"%1\" cannot be the name of an interface.", link.hostInterface));
    }
    if (link.backend != NicBackend::Internal && link.port != NetworkPort{}) {
        return fail(ErrorCode::Usage, i18n("Only a card in an internal network has a VLAN, a trunk, a mirror port or a bad link."));
    }
    if (link.port.use == PortUse::Trunk && normalizedVlans(link.port.trunk).isEmpty()) {
        return fail(ErrorCode::Usage, i18n("Give the VLANs of the trunk, such as 10,20-30."));
    }
    return {};
}

void setLink(NicConfig &nic, const NicLink &link)
{
    nic.backend = link.backend;
    nic.bridge = link.bridge;
    nic.vhost = nic.vhost || link.backend != NicBackend::Bridge;
    nic.network = link.network;
    nic.hostInterface = link.hostInterface;
    nic.port = link.port;
    if (link.backend != NicBackend::Passt) {
        nic.forwards.clear();
    }
    if (!Hardware::canHaveMtu(nic)) {
        nic.mtu = 0;
    }
}

Status connectNic(VmConfig &config, const QString &nicId, const NicLink &link)
{
    VmConfig next = config;
    const auto found = std::ranges::find(next.nics, nicId, &NicConfig::id);
    if (found == next.nics.end()) {
        return fail(ErrorCode::NotFound, i18n("There is no network card named %1.", nicId));
    }
    if (const Status named = checkLink(link); !named) {
        return named;
    }
    setLink(*found, link);
    if (const Status valid = next.check(); !valid) {
        return valid;
    }
    config = std::move(next);
    return {};
}

Result<QString> addNic(VmConfig &config, const NicLink &link, NicModel model, const QSet<QString> &takenMacs)
{
    NicConfig nic;
    nic.id = Allocator::nextNicId(config);
    nic.mac = Allocator::generateMac(takenMacs);
    setLink(nic, link);
    nic.model = model;
    VmConfig next = config;
    if (const Status placed = Allocator::placeNic(next, nic); !placed) {
        return fail(placed.error());
    }
    next.nics.append(nic);
    if (const Status valid = next.check(); !valid) {
        return fail(valid.error());
    }
    config = std::move(next);
    return nic.id;
}

QString targetFolder(const CreateRequest &request, const Inventory &inventory)
{
    const QString location = request.location.isEmpty() ? inventory.defaultLocation() : QDir::cleanPath(QDir(request.location).absolutePath());
    return QDir(location).filePath(request.options.name);
}

namespace
{

/// UNA-6: only the empty disk that is made for it, and an edition that the ISO file really has.
Status checkAnswers(const CreateRequest &request)
{
    if (!request.answers || !request.disk || request.disk->kind != DiskSource::Kind::New || !request.iso || request.iso->isEmpty()) {
        return fail(ErrorCode::Usage, i18n("Only a new virtual machine with an empty disk and an ISO file of Microsoft Windows can install itself."));
    }
    if (const Status valid = request.answers->check(); !valid) {
        return valid;
    }
    const bool driversCd = request.driversIso && !request.driversIso->isEmpty();
    if (const Status possible = UnattendedInstall::checkHardware(request.options.hardware.disk, driversCd); !possible) {
        return possible;
    }
    const Result<QList<WindowsEdition>> editions = WindowsMedia::readIso(*request.iso);
    if (!editions) {
        return fail(editions.error());
    }
    if (!editions->contains(request.answers->edition)) {
        return fail(ErrorCode::NotFound, i18n("The ISO file has no edition \"%1\".", request.answers->edition.name));
    }
    return {};
}

/// The same for Linux (UNL-1).
Status checkLinuxAnswers(const CreateRequest &request)
{
    if (!request.linuxAnswers || !request.disk || request.disk->kind != DiskSource::Kind::New || !request.iso || request.iso->isEmpty()) {
        return fail(ErrorCode::Usage, i18n("Only a new virtual machine with an empty disk and an ISO file can install itself."));
    }
    const Result<LinuxMedium> medium = LinuxMedia::readIso(*request.iso);
    if (!medium) {
        return fail(medium.error());
    }
    if (*medium != request.linuxAnswers->medium) {
        return fail(ErrorCode::WrongState, i18n("The ISO file changed. Choose it again."));
    }
    if (medium->family == LinuxMedium::Family::Debian && request.options.hardware.firmware != Firmware::Uefi) {
        return fail(ErrorCode::Usage, i18n("Debian can only install itself in a virtual machine with UEFI. Choose that as the firmware."));
    }
    return request.linuxAnswers->check();
}

} // namespace

Status checkRequest(const CreateRequest &request, const Inventory &inventory)
{
    if (const Status name = checkName(request.options.name, inventory, {}); !name) {
        return name;
    }
    const QString folder = targetFolder(request, inventory);
    if (QFileInfo::exists(folder)) {
        return fail(ErrorCode::WrongState, i18n("%1 already exists.", folder));
    }
    for (const std::optional<QString> &file : {request.iso, request.driversIso}) {
        if (!file || file->isEmpty()) {
            continue;
        }
        const QFileInfo iso(*file);
        if (!iso.isFile() || !iso.isReadable()) {
            return fail(ErrorCode::NotFound, i18n("The ISO file %1 cannot be read.", *file));
        }
    }
    if (const Status link = checkLink(request.nicLink); !link) {
        return link;
    }
    const HardwareProfile &hardware = request.options.hardware;
    if (hardware.firmware == Firmware::Uefi) {
        const QString machine = hardware.chipset == Chipset::Q35 ? u"pc-q35-10.0"_s : u"pc-i440fx-10.0"_s;
        if (!UefiImages::choose(UefiImages::available(), machine, hardware.secureBoot)) {
            return fail(ErrorCode::Preflight,
                        hardware.secureBoot ? i18n("No UEFI image with Secure Boot was found on this computer.")
                                            : i18n("No UEFI image was found on this computer."),
                        {i18n("Install the UEFI firmware for virtual machines (OVMF, edk2). When it is installed, plasma-vm doctor says what it lacks.")});
        }
    }
    if (request.answers) {
        return checkAnswers(request);
    }
    if (request.linuxAnswers) {
        return checkLinuxAnswers(request);
    }
    return {};
}

Result<QString> create(CreateRequest request, const TaskControl &control)
{
    Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    if (const Status valid = checkRequest(request, *inventory); !valid) {
        return fail(valid.error());
    }
    if (request.options.machineVersion.isEmpty()) {
        // The machine type is pinned to the newest one the installed QEMU offers.
        const Result<QemuInfo> qemu = QemuProbe::cached(Paths::qemuBinary());
        if (!qemu) {
            return fail(qemu.error());
        }
        request.options.machineVersion = qemu->newestMachine(request.options.hardware.chipset);
        if (request.options.machineVersion.isEmpty()) {
            return fail(ErrorCode::Preflight, i18n("The installed QEMU offers no %1 machine type.", toString(request.options.hardware.chipset)));
        }
    }
    Result<VmConfig> config = makeNewVm(request.options, QUuid::createUuid(), QDateTime::currentDateTimeUtc());
    if (!config) {
        return fail(config.error());
    }
    if (request.nic) {
        if (const Result<QString> nic = addNic(*config, request.nicLink, request.options.hardware.nic, inventory->macs()); !nic) {
            return fail(nic.error());
        }
        for (int i = 0; i < std::clamp(request.extraNics, 0, Limits::MaxNics - 1); ++i) {
            const NicLink inside{NicBackend::Internal, {}, u"internal"_s, {}};
            if (const Result<QString> nic = addNic(*config, inside, request.options.hardware.nic, inventory->macs()); !nic) {
                return fail(nic.error());
            }
        }
    }

    // The folder did not exist (see checkRequest), so removing it again is safe. The
    // configuration is written last: until then the folder is not a VM to anybody.
    QString folder = targetFolder(request, *inventory);
    if (!QDir().mkpath(folder)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1. Check that the location exists and is writable.", folder));
    }
    auto rollBack = qScopeGuard([&folder] {
        QDir(folder).removeRecursively();
    });

    if (config->uefi) {
        if (const Result<QString> made = UefiImages::makeVariables(*config, folder, UefiImages::available()); !made) {
            return fail(made.error());
        }
    }

    QStringList bootOrder;
    if (request.disk) {
        const Result<AddedDisk> disk = addDisk(*config, folder, *request.disk, request.options.hardware.disk, false, control);
        if (!disk) {
            return fail(disk.error());
        }
        bootOrder.append(disk->id);
    }
    const auto addCdrom = [&config, &folder](const QString &iso) -> Result<QString> {
        Result<CdromConfig> cdrom = Allocator::newCdrom(*config);
        if (!cdrom) {
            return fail(cdrom.error());
        }
        if (!iso.isEmpty()) {
            cdrom->file = VmStore::storablePath(folder, QDir::cleanPath(QDir(iso).absolutePath()));
        }
        config->cdroms.append(*cdrom);
        return cdrom->id;
    };
    if (request.iso) {
        const Result<QString> cdrom = addCdrom(*request.iso);
        if (!cdrom) {
            return fail(cdrom.error());
        }
        bootOrder.append(*cdrom);
    }
    if (request.driversIso) {
        // Nothing can be started from this one, so it is not in the boot order.
        if (const Result<QString> cdrom = addCdrom(*request.driversIso); !cdrom) {
            return fail(cdrom.error());
        }
    }
    if (request.answers) {
        const bool driversCd = request.driversIso && !request.driversIso->isEmpty();
        if (const Status prepared = UnattendedInstall::prepare(folder, *config, *request.answers, driversCd); !prepared) {
            return fail(prepared.error());
        }
        const QList<WindowsRegional::Choice> &keyboards = WindowsRegional::keyboards();
        if (const auto keyboard = std::ranges::find(keyboards, request.answers->keyboard, &WindowsRegional::Choice::id); keyboard != keyboards.cend()) {
            config->input.keyboardLayout = keyboard->layout;
        }
    }
    if (request.linuxAnswers) {
        if (const Status prepared = UnattendedInstall::prepare(folder, *config, *request.linuxAnswers, bootOrder); !prepared) {
            return fail(prepared.error());
        }
        config->input.keyboardLayout = request.linuxAnswers->keyboard;
    }
    if (request.firstStart) {
        if (const Status prepared = FirstStart::prepare(folder, *config, *request.firstStart); !prepared) {
            return fail(prepared.error());
        }
    }
    for (const FloppyConfig &floppy : std::as_const(config->floppies)) {
        bootOrder.append(floppy.id);
    }
    // The disk comes first: while it is empty the firmware goes on to the CD (CD-4).
    if (request.options.hardware.removableFirst) {
        std::ranges::reverse(bootOrder);
    }
    if (const Status ordered = Allocator::setBootOrder(*config, bootOrder); !ordered) {
        return fail(ordered.error());
    }
    if (control.isCancelled()) {
        return fail(ErrorCode::Cancelled, i18n("Creating the virtual machine was cancelled."));
    }

    // A VM outside every known location would be invisible; make its location known.
    if (const Status known = makeLocationKnown(QFileInfo(folder).path()); !known) {
        return fail(known.error());
    }
    // The images that the user chose for it.
    if (const Status agreed = LocalAccess::agreeToAdded(folder, VmConfig{}, *config); !agreed) {
        return fail(agreed.error());
    }
    if (const Status created = VmStore::create(folder, *config); !created) {
        return fail(created.error());
    }
    rollBack.dismiss();
    return folder;
}

void chooseFirmware(VmConfig &config, Firmware firmware, bool secureBoot)
{
    config.machine.firmware = firmware;
    if (firmware == Firmware::Bios) {
        // The store stays in the folder; a new one is made when UEFI is chosen again.
        config.uefi.reset();
    } else if (!config.uefi || config.uefi->secureBoot != secureBoot) {
        config.uefi = UefiConfig{secureBoot, QString(DefaultVariables), DiskFormat::Qcow2};
    }
}

Status saveSettings(const QString &folder, const VmConfig &before, VmConfig &next, bool resetUefi)
{
    if (const Status valid = next.check(); !valid) {
        return valid;
    }
    // What was added is chosen by the user. When saving fails after this, it does no harm.
    if (const Status agreed = LocalAccess::agreeToAdded(folder, before, next); !agreed) {
        return agreed;
    }
    if (resetUefi) {
        if (const Status usable = Templates::checkNoTemplate(before); !usable) {
            return usable;
        }
    }
    const bool newStore = next.uefi && (resetUefi || !before.uefi || before.uefi->secureBoot != next.uefi->secureBoot);
    if (!newStore) {
        return VmStore::save(folder, next);
    }
    KnownVm vm;
    vm.folder = folder;
    vm.config = before;
    if (isRunningFromFolder(vm)) {
        // It has the present store open.
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", before.name));
    }
    if (const Status unused = checkStoreUnused(next, folder); !unused) {
        return unused;
    }
    const Result<QString> backup = UefiImages::makeVariables(next, folder, UefiImages::available());
    if (!backup) {
        return fail(backup.error());
    }
    const Status saved = VmStore::save(folder, next);
    if (!saved) {
        const QString store = VmStore::resolvePath(folder, next.uefi->variables);
        QFile::remove(store);
        if (!backup->isEmpty()) {
            QFile::rename(*backup, store);
        }
    }
    return saved;
}

Status setFirmware(VmConfig &config, const QString &folder, Firmware firmware, bool secureBoot)
{
    if (const Status usable = Templates::checkNoTemplate(config); !usable) {
        return usable;
    }
    VmConfig next = config;
    const bool newStore = firmware == Firmware::Uefi && (!next.uefi || next.uefi->secureBoot != secureBoot);
    chooseFirmware(next, firmware, secureBoot);
    if (newStore) {
        if (const Status valid = next.check(); !valid) {
            return valid;
        }
        if (const Status unused = checkStoreUnused(next, folder); !unused) {
            return unused;
        }
        if (const Result<QString> made = UefiImages::makeVariables(next, folder, UefiImages::available()); !made) {
            return fail(made.error());
        }
    }
    if (const Status valid = next.check(); !valid) {
        return valid;
    }
    config = std::move(next);
    return {};
}

Result<QString> resetUefi(const KnownVm &vm)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    if (isRunningFromFolder(vm)) {
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", vm.config->name));
    }
    // What is made from a template gets a copy of its variables.
    if (const Status usable = Templates::checkNoTemplate(*vm.config); !usable) {
        return fail(usable.error());
    }
    VmConfig config = *vm.config;
    if (const Status unused = checkStoreUnused(config, vm.folder); !unused) {
        return fail(unused.error());
    }
    const Result<QString> backup = UefiImages::makeVariables(config, vm.folder, UefiImages::available());
    if (!backup) {
        return fail(backup.error());
    }
    if (const Status saved = VmStore::save(vm.folder, config); !saved) {
        return fail(saved.error());
    }
    return *backup;
}

bool isRunningFromFolder(const KnownVm &vm)
{
    if (!vm.config) {
        return false;
    }
    const UnitState state = Systemd::state(Paths::unitName(vm.config->uuid)).value_or(UnitState::Absent);
    if (state == UnitState::Absent || state == UnitState::Inactive || state == UnitState::Failed) {
        return false;
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(vm.config->uuid);
    if (!runtimeDir) {
        return true;
    }
    const Result<LaunchPlan> plan = LaunchPlan::load(*runtimeDir);
    // Without a readable plan the safe answer is that it runs from here.
    return !plan || QDir::cleanPath(plan->vmFolder) == QDir::cleanPath(vm.folder);
}

QStringList imagesOfOthers(const QString &folder, const QList<KnownVm> &all)
{
    QStringList images;
    for (const KnownVm &other : all) {
        if (!other.config || QDir::cleanPath(other.folder) == QDir::cleanPath(folder)) {
            continue;
        }
        images += SharedImages::neededFiles(other.folder, *other.config);
    }
    images.removeAll(QString());
    return images;
}

QString protectedText(const QString &name)
{
    return i18n("%1 is protected against deleting. Switch that off in its settings first.", name);
}

Result<bool> remove(const KnownVm &known, bool keepDisks)
{
    if (!known.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    // Nobody may start it, or make a clone of it, from the first check to the last file.
    const Result<FolderLock> lock = FolderLock::acquire(known.folder, 10000);
    if (!lock) {
        return fail(lock.error());
    }
    const Result<VmConfig> present = VmStore::load(known.folder);
    if (!present) {
        return fail(present.error());
    }
    if (present->uuid != known.config->uuid) {
        return fail(ErrorCode::WrongState, i18n("%1 now holds a different virtual machine.", known.folder));
    }
    KnownVm vm = known;
    vm.config = *present;
    if (vm.config->lifecycle.isProtected) {
        return fail(ErrorCode::WrongState, protectedText(vm.config->name));
    }
    if (isRunningFromFolder(vm)) {
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", vm.config->name));
    }

    const QDir dir(vm.folder);
    // While its images are still there to tell.
    const QStringList originals = keepDisks ? QStringList() : SharedImages::originals(vm.folder, *vm.config);
    if (!keepDisks) {
        // An image in this folder can have moved to another VM meanwhile.
        const Result<Inventory> inventory = Inventory::load();
        if (!inventory) {
            return fail(inventory.error());
        }
        const QStringList own = SharedImages::neededFiles(vm.folder, *vm.config);
        if (const Status unused = SharedImages::checkUnused(vm.folder, own, inventory->discovery.vms); !unused) {
            return fail(unused.error());
        }
        const QStringList others = imagesOfOthers(vm.folder, inventory->discovery.vms);
        const auto removeImage = [&](const QString &path) {
            if (VmStore::mayDelete(vm.folder, path) && !others.contains(QFileInfo(path).canonicalFilePath())) {
                QFile::remove(path);
            }
        };
        // Disks that only a snapshot still has.
        const QStringList ofSnapshots = Snapshots::images(vm.folder).value_or(QStringList());
        for (const QString &path : ofSnapshots) {
            removeImage(path);
        }
        removeFolder(Snapshots::folder(vm.folder));
        for (const QString &path : own) {
            removeImage(path);
        }
        QFile::remove(SharedImages::listFile(vm.folder));
        // Without its disks nothing needs these any more. With a disk that is kept, they may
        // be what is needed to read it: an encrypted Windows has its key in the TPM.
        if (vm.config->uefi) {
            const QString store = VmStore::resolvePath(vm.folder, vm.config->uefi->variables);
            if (VmStore::mayDelete(vm.folder, store)) {
                QFile::remove(store);
                const QFileInfo info(store);
                const QStringList backups = info.dir().entryList({info.fileName() + u".*.bak"_s}, QDir::Files);
                for (const QString &name : backups) {
                    QFile::remove(info.dir().filePath(name));
                }
                if (info.path() != QDir::cleanPath(vm.folder)) {
                    dir.rmdir(info.path());
                }
            }
        }
        removeFolder(dir.filePath(QString(VmStore::TpmDirName)));
    }
    QDir(dir.filePath(QString(VmStore::LogsDirName))).removeRecursively();
    if (!keepDisks) {
        QFile::remove(CommandLine::printFile(vm.folder));
    }
    // The password in it, also when the disks stay.
    UnattendedInstall::removeFiles(vm.folder);
    FirstStart::removeFiles(vm.folder);
    QFile::remove(VmStore::configPath(vm.folder));
    const QStringList oldFormats = dir.entryList({QString(VmStore::ConfigFileName) + u".v*.bak"_s}, QDir::Files);
    for (const QString &name : oldFormats) {
        QFile::remove(dir.filePath(name));
    }
    QFile::remove(dir.filePath(u".plasma-vm.lock"_s));
    dir.rmdir(QString(VmStore::DisksDirName));
    const bool folderRemoved = QDir().rmdir(vm.folder);
    SharedImages::withdraw(originals, vm.config->uuid, vm.folder);
    LocalAccess::forget(vm.folder);
    if (vm.config && Groups::load().value_or(Groups()).groupOf(vm.config->uuid) != QString()) {
        // When this fails, a number without a VM stays in the file, which does no harm.
        (void)Groups::change([&vm](Groups &groups) {
            return groups.assign(vm.config->uuid, {});
        });
    }

    const Status forgotten = Registry::change([&vm](Registry &registry) {
        return registry.folders().contains(vm.folder) ? registry.unregisterFolder(vm.folder) : Status();
    });
    if (!forgotten) {
        return fail(forgotten.error());
    }
    return folderRemoved;
}

Result<QString> rename(const KnownVm &vm, const QString &newName)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    const Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    if (const Status name = checkName(newName, *inventory, vm.folder); !name) {
        return fail(name.error());
    }
    // Until the folder has its new name, so that no clone is made of what is in the old one.
    const Result<FolderLock> lock = FolderLock::acquire(vm.folder, 10000);
    if (!lock) {
        return fail(lock.error());
    }
    if (isRunningFromFolder(vm)) {
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it before renaming it.", vm.config->name));
    }

    VmConfig config = *vm.config;
    const QString oldName = config.name;
    config.name = newName;
    if (const Status saved = VmStore::saveLocked(vm.folder, config); !saved) {
        return fail(saved.error());
    }

    // The folder follows the name when it carried the old one and the new one is free.
    const QFileInfo folderInfo(vm.folder);
    QString newFolder = QDir(folderInfo.absolutePath()).filePath(newName);
    // The images of a linked clone have the present folder in them.
    const bool needed = !SharedImages::users(vm.folder, SharedImages::neededFiles(vm.folder, config), inventory->discovery.vms).isEmpty();
    if (folderInfo.fileName() != oldName || needed || QFileInfo::exists(newFolder)) {
        return vm.folder;
    }
    // A linked clone itself: the original knows its folder.
    if (!SharedImages::announce(vm.folder, config, config.uuid, {config.uuid, newName, newFolder})) {
        return vm.folder;
    }
    if (!QDir().rename(vm.folder, newFolder)) {
        SharedImages::withdraw(SharedImages::originals(vm.folder, config), config.uuid, newFolder);
        return vm.folder;
    }
    // It names this program, which goes on, so it would count as held.
    QFile::remove(QDir(newFolder).filePath(u".plasma-vm.lock"_s));
    SharedImages::withdraw(SharedImages::originals(newFolder, config), config.uuid, vm.folder);
    LocalAccess::moved(vm.folder, newFolder);
    const Status moved = Registry::change([&](Registry &registry) {
        if (!registry.folders().contains(vm.folder)) {
            return Status();
        }
        (void)registry.unregisterFolder(vm.folder);
        return registry.registerFolder(newFolder);
    });
    if (!moved) {
        return fail(moved.error());
    }
    return newFolder;
}

Result<VmConfig> newIdentity(const KnownVm &vm, const QString &newName)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    const Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    if (isRunningFromFolder(vm)) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine in %1 is running. Stop it first.", vm.folder));
    }
    VmConfig config = *vm.config;
    if (!newName.isEmpty()) {
        config.name = newName;
    }
    if (const Status name = checkName(config.name, *inventory, vm.folder); !name) {
        return fail(name.error());
    }

    // VmStore::save() checks the stored identity, so this is done by hand under the lock:
    // the identity is exactly what changes here.
    const Result<FolderLock> lock = FolderLock::acquire(vm.folder);
    if (!lock) {
        return fail(lock.error());
    }
    const Result<VmConfig> onDisk = VmStore::load(vm.folder);
    if (!onDisk || onDisk->revision != config.revision) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine was changed by another program in the meantime. Nothing was saved."));
    }
    const bool agreed = LocalAccess::open(vm.folder, config).isEmpty();
    makeAnother(config, *inventory);
    config.revision += 1;
    if (const Status valid = config.check(); !valid) {
        return fail(valid.error());
    }
    // The VM that this one is a copy of can still be there, so the original has to know both.
    if (const Status announced = SharedImages::announce(vm.folder, config, onDisk->uuid, {config.uuid, config.name, vm.folder}); !announced) {
        return fail(announced.error());
    }
    if (const Status kept = VmStore::keepOldFormat(vm.folder); !kept) {
        return fail(kept.error());
    }
    if (const Status written = writeFileAtomic(VmStore::configPath(vm.folder), config.toJson()); !written) {
        return fail(written.error());
    }
    if (agreed) {
        // The same VM under another number. When this fails, the user is asked once more.
        (void)LocalAccess::agree(vm.folder, config);
    }
    return config;
}

} // namespace PlasmaVm::VmManager
