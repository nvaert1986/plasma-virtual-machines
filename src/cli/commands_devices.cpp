// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Commands for disks, network cards and the registry.

#include "common.h"
#include "password.h"

#include "config/allocator.h"
#include "config/forwardspec.h"
#include "config/hardware.h"
#include "config/vmstore.h"
#include "host/hostnetwork.h"
#include "host/hostsetup.h"
#include "host/physicaldisks.h"
#include "lifecycle/capture.h"
#include "lifecycle/guestcontrol.h"
#include "lifecycle/systemd.h"
#include "lifecycle/vmcontrol.h"
#include "manage/diskfiles.h"
#include "manage/encrypteddisks.h"
#include "manage/inventory.h"
#include "manage/sharedimages.h"
#include "profile/profile.h"
#include "qemu/commandline.h"
#include "qemu/qemuimg.h"
#include "snapshot/snapshots.h"
#include "storage/diskimport.h"
#include "storage/diskkey.h"
#include "storage/wallet.h"
#include "util/paths.h"
#include "util/process.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QMap>

#include <algorithm>
#include <array>
#include <cmath>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

/// Saves after a disk was added and removes a newly made image again when that fails.
void reportStartNote(const VmConfig &config)
{
    if (const QString note = Hardware::startNote(config); !note.isEmpty()) {
        out() << i18n("Warning: %1", note) << u"\n"_s;
        out().flush();
    }
}

int finishAddedDisk(const Target &target, VmConfig &config, const VmManager::AddedDisk &added)
{
    const int code = saveAndReport(target, config, i18n("Added %1 (%2).", added.id, added.imagePath));
    if (code != Exit::Success && added.createdFile) {
        QFile::remove(added.imagePath);
    }
    if (code == Exit::Success) {
        reportStartNote(config);
    }
    return code;
}

// ---------------------------------------------------------------------------------------
// Disks
// ---------------------------------------------------------------------------------------

int runDiskList(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    if (parsed.json()) {
        QJsonArray disks;
        for (const DiskConfig &disk : target->config.disks) {
            QJsonObject object{
                {u"id"_s, disk.id},
                {u"file"_s, VmStore::resolvePath(target->vm.folder, disk.file)},
                {u"format"_s, toString(disk.format)},
                {u"bus"_s, toString(disk.bus)},
                {u"readOnly"_s, disk.readOnly},
                {u"physical"_s, disk.physical.has_value()},
                {u"encrypted"_s, disk.encrypted},
            };
            if (disk.bootIndex) {
                object.insert(u"bootIndex"_s, *disk.bootIndex);
            }
            disks.append(object);
        }
        printJson(QJsonObject{{u"disks"_s, disks}});
        return Exit::Success;
    }
    QList<QStringList> rows{{i18nc("column", "ID"),
                             i18nc("column", "CONNECTION"),
                             i18nc("column", "FORMAT"),
                             i18nc("column", "BOOT"),
                             i18nc("column", "ACCESS"),
                             i18nc("column", "FILE")}};
    for (const DiskConfig &disk : target->config.disks) {
        rows.append({disk.id,
                     toString(disk.bus),
                     disk.encrypted ? i18nc("the format of a disk", "%1, encrypted", toString(disk.format)) : toString(disk.format),
                     disk.bootIndex ? QString::number(*disk.bootIndex) : u"-"_s,
                     disk.readOnly ? i18n("read-only") : i18n("read-write"),
                     VmStore::resolvePath(target->vm.folder, disk.file)});
    }
    printTable(rows);
    return Exit::Success;
}

/// The connection given with --bus, or the one that suits the VM (SET-7).
Result<DiskBus> chosenBus(const Parsed &parsed, const VmConfig &config)
{
    if (!parsed.isSet(u"bus"_s)) {
        return Profiles::diskBusFor(config);
    }
    return parseChoice(parsed.value(u"bus"_s), Hardware::diskBuses(config.machine.chipset));
}

int runDiskBus(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<DiskBus> bus = parseChoice(parsed.positional.at(2), Hardware::diskBuses(target->config.machine.chipset));
    if (!bus) {
        return reportError(bus.error());
    }
    const QString id = parsed.positional.at(1);
    if (const Status changed = Allocator::changeDiskBus(target->config, id, *bus); !changed) {
        return reportError(changed.error());
    }
    const int code = saveAndReport(*target, target->config, i18n("%1 is connected to %2 now.", id, Hardware::label(*bus)));
    if (code == Exit::Success) {
        reportStartNote(target->config);
    }
    return code;
}

int runDiskGrow(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const auto disk = std::ranges::find(target->config.disks, id, &DiskConfig::id);
    if (disk == target->config.disks.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no disk \"%2\". See: plasma-vm disk list %1", target->config.name, id), {}});
    }
    const QString text = parsed.positional.at(2);
    const bool more = text.startsWith(u'+');
    Result<qint64> size = parseSize(more ? text.mid(1) : text, u'G');
    if (!size) {
        return reportError(size.error());
    }
    if (more) {
        const Result<qint64> present = VmManager::diskSize(target->vm, *disk);
        if (!present) {
            return reportError(present.error());
        }
        if (*size > VmManager::MaxDiskBytes) {
            size = VmManager::MaxDiskBytes;
        }
        *size += *present;
    }
    const Result<qint64> grown = VmManager::growDisk(target->vm, *disk, *size);
    if (!grown) {
        return reportError(grown.error());
    }
    out() << i18n("%1 has a size of %2 now. The partitions in it are as they were: make them larger in the guest.",
                  id,
                  KFormat().formatByteSize(static_cast<double>(*grown)))
          << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int reportDiskFile(const Result<DiskFiles::Outcome> &done, const QString &id)
{
    if (!done) {
        return reportError(done.error());
    }
    const KFormat format;
    out() << i18n("%1 took %2 on the drive and takes %3 now: %4",
                  id,
                  format.formatByteSize(static_cast<double>(done->usedBefore)),
                  format.formatByteSize(static_cast<double>(done->usedAfter)),
                  done->file)
          << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runDiskCompact(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString only = parsed.positional.value(1);
    int code = Exit::Success;
    for (const DiskConfig &disk : target->config.disks) {
        if (only.isEmpty() ? disk.physical.has_value() : disk.id != only) {
            continue;
        }
        code = reportDiskFile(DiskFiles::compact(target->vm, disk.id, terminalProgress(i18n("Copying and comparing %1", disk.id))), disk.id);
        if (code != Exit::Success || !only.isEmpty()) {
            return code;
        }
    }
    return only.isEmpty() ? code
                          : reportError(Error{ErrorCode::NotFound, i18n("%1 has no disk \"%2\". See: plasma-vm disk list %1", target->config.name, only), {}});
}

int runDiskMove(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const QString folder = QDir::cleanPath(QDir(parsed.positional.at(2)).absolutePath());
    return reportDiskFile(DiskFiles::move(target->vm, id, folder, terminalProgress(i18n("Copying and comparing %1", id))), id);
}

/// STO-10.
struct LimitKey {
    QStringView key;
    qint64 DiskLimits::*field;
    /// An amount of data in a second, and not a number of operations.
    bool isData;
};
constexpr std::array LimitKeys{
    LimitKey{u"limit", &DiskLimits::totalKiB, true},
    LimitKey{u"limit-read", &DiskLimits::readKiB, true},
    LimitKey{u"limit-write", &DiskLimits::writeKiB, true},
    LimitKey{u"limit-ops", &DiskLimits::totalOperations, false},
    LimitKey{u"limit-read-ops", &DiskLimits::readOperations, false},
    LimitKey{u"limit-write-ops", &DiskLimits::writeOperations, false},
};

/// Data in KiB, or a number. Anything outside the limits is refused with the rest of the settings.
Result<qint64> parseLimit(const QString &text, bool isData)
{
    if (text == u"none"_s) {
        return 0;
    }
    if (isData) {
        const Result<qint64> bytes = parseSize(text, u'M');
        return bytes ? Result<qint64>(*bytes / 1024) : fail(bytes.error());
    }
    bool isNumber = false;
    const qint64 number = text.toLongLong(&isNumber);
    return isNumber ? Result<qint64>(number) : fail(ErrorCode::Usage, i18n("\"%1\" is not a number of operations.", text));
}

int runDiskSet(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const auto disk = std::ranges::find(target->config.disks, id, &DiskConfig::id);
    if (disk == target->config.disks.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no disk \"%2\". See: plasma-vm disk list %1", target->config.name, id), {}});
    }
    const QString key = parsed.positional.at(2);
    const QString value = parsed.positional.at(3);
    if (key == u"cache"_s) {
        const Result<DiskCache> cache = parseChoice(value, Hardware::diskCaches());
        if (!cache) {
            return reportError(cache.error());
        }
        disk->cache = *cache;
    } else if (key == u"discard"_s || key == u"ssd"_s || key == u"iothread"_s || key == u"readonly"_s) {
        const Result<bool> on = parseBool(value);
        if (!on) {
            return reportError(on.error());
        }
        if (key == u"readonly"_s && disk->physical && disk->readOnly && !*on) {
            DiskConfig writable = *disk;
            writable.readOnly = false;
            if (const int answer =
                    confirm(parsed, i18n("%1 Do you want that?", PhysicalDisks::consequence(writable, PhysicalDisks::read(HostUse::thisComputer()))));
                answer != Exit::Success) {
                return answer;
            }
        }
        (key == u"discard"_s ? disk->discard : key == u"ssd"_s ? disk->ssd : key == u"iothread"_s ? disk->ioThread : disk->readOnly) = *on;
    } else if (const auto field = std::ranges::find(LimitKeys, key, &LimitKey::key); field != LimitKeys.end()) {
        const Result<qint64> limit = parseLimit(value, field->isData);
        if (!limit) {
            return reportError(limit.error());
        }
        disk->limits.*(field->field) = *limit;
    } else {
        return reportError(Error{ErrorCode::Usage,
                                 i18n("\"%1\" is not a setting. Settings: %2",
                                      key,
                                      u"cache, discard, ssd, iothread, readonly, limit, limit-read, limit-write, limit-ops, limit-read-ops, limit-write-ops"_s),
                                 {}});
    }
    return saveAndReport(*target, target->config, i18n("%1 has a new setting: %2 = %3", id, key, value));
}

/// Lets the new disk be encrypted when that was asked. The first one of a VM needs a new password, and
/// the others get the same.
Result<QString> newDiskPassword(const Parsed &parsed, const VmConfig &config, VmManager::DiskSource &source)
{
    source.encrypt = parsed.isSet(u"encrypt"_s);
    return source.encrypt && !CommandLine::needsDiskKey(config) ? Password::askNew() : Result<QString>(QString());
}

int runDiskPassword(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const VmConfig &config = target->config;
    if (parsed.isSet(u"forget"_s)) {
        Wallet::remove(config.uuid);
        out() << i18n("KWallet has no password for %1 any more.", config.name) << u"\n"_s;
        out().flush();
        return Exit::Success;
    }
    // First, so that the lines of --password-stdin have the order in which somebody would type them.
    if (const Status opens = EncryptedDisks::check(target->vm.folder, config); !opens) {
        return reportError(opens.error());
    }
    const Result<QString> password = Password::askNew();
    if (!password) {
        return reportError(password.error());
    }
    const bool remembered = Wallet::has(config.uuid);
    const Result<QStringList> changed = EncryptedDisks::changePassword(target->vm, *password);
    if (!changed) {
        return reportError(changed.error());
    }
    // In any case: the new one counts now.
    const Status written = remembered ? Wallet::write(config.uuid, *password) : Status{};
    if (!changed->isEmpty()) {
        return reportError(EncryptedDisks::oldStillOpens(*changed));
    }
    out() << i18n("The encrypted disks of %1 have a new password.", config.name) << u"\n"_s;
    out().flush();
    return written ? Exit::Success : reportError(written.error());
}

int runDiskAdd(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const bool create = parsed.isSet(u"create"_s);
    const bool attach = parsed.isSet(u"file"_s);
    const bool physical = parsed.isSet(u"physical"_s);
    if (static_cast<int>(create) + static_cast<int>(attach) + static_cast<int>(physical) != 1) {
        return reportError(Error{ErrorCode::Usage, i18n("Give exactly one of --create <size>, --file <image> and --physical <disk>."), {}});
    }
    const Result<DiskBus> bus = chosenBus(parsed, target->config);
    if (!bus) {
        return reportError(bus.error());
    }
    VmManager::DiskSource source;
    if (create) {
        const Result<qint64> size = parseSize(parsed.value(u"create"_s), u'G');
        if (!size) {
            return reportError(size.error());
        }
        source.sizeBytes = *size;
        const std::optional<qint64> available = DiskImport::freeSpace(target->vm.folder);
        if (available && *available < *size) {
            out() << i18n("Warning: the disk can grow larger than the free space on its file system.") << u"\n"_s;
        }
    } else if (physical) {
        const Result<PhysicalDisks::Disk> disk = PhysicalDisks::find(PhysicalDisks::read(HostUse::thisComputer()), parsed.value(u"physical"_s));
        if (!disk) {
            return reportError(disk.error());
        }
        if (const QString reason = PhysicalDisks::problem(*disk); !reason.isEmpty()) {
            return reportError(Error{ErrorCode::Busy, reason, {}});
        }
        if (const int answer = confirm(parsed, i18n("%1 Do you want that?", PhysicalDisks::consequence(*disk, parsed.isSet(u"readonly"_s))));
            answer != Exit::Success) {
            return answer;
        }
        source.kind = VmManager::DiskSource::Kind::Physical;
        source.file = disk->lastingName;
        source.identity = disk->identity;
    } else {
        source.kind = VmManager::DiskSource::Kind::UseInPlace;
        source.file = parsed.value(u"file"_s);
        source.format = parsed.value(u"format"_s);
    }
    if (parsed.isSet(u"encrypt"_s) && !create) {
        return reportError(
            Error{ErrorCode::Usage, i18n("Only a new disk can be encrypted. Use \"disk import --encrypt\" for an encrypted copy of an image."), {}});
    }
    const Result<QString> password = newDiskPassword(parsed, target->config, source);
    if (!password) {
        return reportError(password.error());
    }
    const DiskKey::Scope scope(*password);
    const Result<VmManager::AddedDisk> added = VmManager::addDisk(target->config, target->vm.folder, source, *bus, parsed.isSet(u"readonly"_s));
    if (!added) {
        return reportError(added.error());
    }
    return finishAddedDisk(*target, target->config, *added);
}

int runDiskPhysical(const Parsed &parsed)
{
    const QList<PhysicalDisks::Disk> disks = PhysicalDisks::read(HostUse::thisComputer());
    QJsonArray array;
    QList<QStringList> rows{
        {i18nc("column", "NAME"), i18nc("column", "CONNECTION"), i18nc("column", "DISK"), i18nc("column", "USE"), i18nc("column", "CONTENTS")}};
    for (const PhysicalDisks::Disk &disk : disks) {
        array.append(QJsonObject{
            {u"name"_s, disk.lastingName},
            {u"device"_s, QString(u"/dev/"_s + disk.name)},
            {u"model"_s, disk.model},
            {u"sizeBytes"_s, disk.identity.sizeBytes},
            {u"connection"_s, disk.connection},
            {u"contents"_s, QJsonArray::fromStringList(disk.contents)},
            {u"problem"_s, PhysicalDisks::problem(disk)},
        });
        const QString use = disk.uses.isEmpty() ? i18nc("a disk that a VM can have", "free") : disk.uses.join(u", "_s);
        rows.append({disk.name, disk.connection, PhysicalDisks::title(disk), use, disk.contents.join(u", "_s)});
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"physicalDisks"_s, array}});
    } else {
        printTable(rows);
    }
    return Exit::Success;
}

int runDiskImport(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<DiskBus> bus = chosenBus(parsed, target->config);
    if (!bus) {
        return reportError(bus.error());
    }
    VmManager::DiskSource source;
    source.kind = VmManager::DiskSource::Kind::Import;
    source.file = parsed.positional.at(1);
    source.format = parsed.value(u"format"_s);
    const Result<QString> password = newDiskPassword(parsed, target->config, source);
    if (!password) {
        return reportError(password.error());
    }
    const DiskKey::Scope scope(*password);
    const Result<VmManager::AddedDisk> added = VmManager::addDisk(target->config, target->vm.folder, source, *bus);
    if (!added) {
        return reportError(added.error());
    }
    return finishAddedDisk(*target, target->config, *added);
}

int runDiskRemove(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    VmConfig &config = target->config;
    const auto found = std::ranges::find_if(config.disks, [&id](const DiskConfig &disk) {
        return disk.id == id;
    });
    if (found == config.disks.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no disk \"%2\". See: plasma-vm disk list %1", config.name, id), {}});
    }
    const QString imagePath = VmStore::resolvePath(target->vm.folder, found->file);
    const QString format = QemuImg::formatOf(*found);
    const bool isPhysical = found->physical.has_value();
    QList<KnownVm> all;
    const bool deleteFile = parsed.isSet(u"delete-file"_s);
    if (deleteFile) {
        if (config.lifecycle.isProtected) {
            return reportError(Error{ErrorCode::WrongState, VmManager::protectedText(config.name), {}});
        }
        if (!VmStore::mayDelete(target->vm.folder, imagePath)) {
            return reportError(Error{ErrorCode::Usage, i18n("%1 is outside the VM folder and is never deleted by this tool.", imagePath), {}});
        }
        if (isRunningFromFolder(target->vm)) {
            return reportError(Error{ErrorCode::WrongState, i18n("%1 is running and uses this image. Stop it before deleting the file.", config.name), {}});
        }
        if (const Status unused = Snapshots::checkUnused(target->vm.folder, imagePath); !unused) {
            return reportError(unused.error());
        }
        const Result<Inventory> inventory = Inventory::load();
        if (!inventory) {
            return reportError(inventory.error());
        }
        all = inventory->discovery.vms;
        if (const Status unused = SharedImages::checkUnused(target->vm.folder, SharedImages::chain(imagePath, format), all); !unused) {
            return reportError(unused.error());
        }
        if (const int answer = confirm(parsed, i18n("Remove %1 and delete %2?", id, imagePath)); answer != Exit::Success) {
            return answer;
        }
    }
    config.disks.erase(found);
    Allocator::dropUnusedController(config);
    if (const Status saved = VmStore::save(target->vm.folder, config); !saved) {
        return reportError(saved.error());
    }
    if (deleteFile) {
        SharedImages::removeImage(target->vm.folder, imagePath, format, config, all);
        out() << i18n("Removed %1 and deleted its image.", id) << u"\n"_s;
    } else {
        out() << (isPhysical ? i18n("Removed %1. Nothing on the physical disk was changed.", id) : i18n("Removed %1. The image %2 was kept.", id, imagePath))
              << u"\n"_s;
    }
    applyToRunning(target->vm, config);
    out().flush();
    return Exit::Success;
}

// ---------------------------------------------------------------------------------------
// CD drives and boot order
// ---------------------------------------------------------------------------------------

int runCdList(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    QJsonArray drives;
    QList<QStringList> rows{{i18nc("column", "ID"), i18nc("column", "BOOT"), i18nc("column", "FILE")}};
    for (const CdromConfig &cdrom : target->config.cdroms) {
        const QString file = cdrom.file.isEmpty() ? QString() : VmStore::resolvePath(target->vm.folder, cdrom.file);
        QJsonObject object{{u"id"_s, cdrom.id}, {u"file"_s, file}};
        if (cdrom.bootIndex) {
            object.insert(u"bootIndex"_s, *cdrom.bootIndex);
        }
        drives.append(object);
        rows.append({cdrom.id, cdrom.bootIndex ? QString::number(*cdrom.bootIndex) : u"-"_s, file.isEmpty() ? i18n("(empty)") : file});
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"cdroms"_s, drives}});
    } else {
        printTable(rows);
    }
    return Exit::Success;
}

int runCdAdd(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    Result<CdromConfig> cdrom = Allocator::newCdrom(target->config);
    if (!cdrom) {
        return reportError(cdrom.error());
    }
    if (parsed.positional.size() > 1) {
        const QFileInfo iso(QDir::cleanPath(QDir(parsed.positional.at(1)).absolutePath()));
        if (!iso.isFile() || !iso.isReadable()) {
            return reportError(Error{ErrorCode::NotFound, i18n("The ISO file %1 cannot be read.", iso.filePath()), {}});
        }
        cdrom->file = VmStore::storablePath(target->vm.folder, iso.filePath());
    }
    QStringList order = Allocator::bootOrder(target->config);
    target->config.cdroms.append(*cdrom);
    // Last in the boot order: it is tried when nothing else can be booted.
    if (const Status ordered = Allocator::setBootOrder(target->config, order << cdrom->id); !ordered) {
        return reportError(ordered.error());
    }
    return saveAndReport(*target, target->config, i18n("Added %1.", cdrom->id));
}

int runCdRemove(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    if (target->config.cdroms.removeIf([&id](const CdromConfig &cdrom) {
            return cdrom.id == id;
        })
        == 0) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no CD drive \"%2\".", target->config.name, id), {}});
    }
    return saveAndReport(*target, target->config, i18n("Removed %1.", id));
}

int changeCd(const Parsed &parsed, const QString &isoPath, const QString &message)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Status changed = GuestControl::changeCd(target->vm, parsed.positional.at(1), isoPath, parsed.isSet(u"force"_s));
    if (!changed) {
        Error error = changed.error();
        if (error.code == ErrorCode::Busy) {
            error.details.append(i18n("Eject it in the guest first, or use --force."));
        }
        return reportError(error);
    }
    out() << message << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runCdInsert(const Parsed &parsed)
{
    return changeCd(parsed, parsed.positional.at(2), i18n("%1 now holds %2.", parsed.positional.at(1), parsed.positional.at(2)));
}

int runCdEject(const Parsed &parsed)
{
    return changeCd(parsed, {}, i18n("%1 is empty now.", parsed.positional.at(1)));
}

// ---------------------------------------------------------------------------------------
// Floppy drives
// ---------------------------------------------------------------------------------------

int runFloppyAdd(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<FloppyConfig> floppy = Allocator::newFloppy(target->config);
    if (!floppy) {
        return reportError(floppy.error());
    }
    QStringList order = Allocator::bootOrder(target->config);
    target->config.floppies.append(*floppy);
    if (const Status ordered = Allocator::setBootOrder(target->config, order << floppy->id); !ordered) {
        return reportError(ordered.error());
    }
    return saveAndReport(*target, target->config, i18n("Added %1.", floppy->id));
}

int runFloppyRemove(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const auto isIt = [&id](const FloppyConfig &floppy) {
        return floppy.id == id;
    };
    if (target->config.floppies.removeIf(isIt) == 0) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no floppy drive \"%2\".", target->config.name, id), {}});
    }
    return saveAndReport(*target, target->config, i18n("Removed %1.", id));
}

int changeFloppy(const Parsed &parsed, const QString &imagePath, const QString &message)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    if (const Status changed = GuestControl::changeFloppy(target->vm, parsed.positional.at(1), imagePath, parsed.isSet(u"readonly"_s)); !changed) {
        return reportError(changed.error());
    }
    out() << message << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runFloppyInsert(const Parsed &parsed)
{
    return changeFloppy(parsed, parsed.positional.at(2), i18n("%1 now holds %2.", parsed.positional.at(1), parsed.positional.at(2)));
}

int runFloppyEject(const Parsed &parsed)
{
    return changeFloppy(parsed, {}, i18n("%1 is empty now.", parsed.positional.at(1)));
}

int runBootOrder(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    if (parsed.positional.size() == 1) {
        out() << Allocator::bootOrder(target->config).join(u' ') << u"\n"_s;
        out().flush();
        return Exit::Success;
    }
    const QStringList order = parsed.positional.mid(1);
    if (const Status ordered = Allocator::setBootOrder(target->config, order); !ordered) {
        return reportError(ordered.error());
    }
    return saveAndReport(*target, target->config, i18n("Boot order: %1", order.join(u' ')));
}

// ---------------------------------------------------------------------------------------
// Network cards
// ---------------------------------------------------------------------------------------

QString qualityText(const LinkQuality &quality)
{
    QStringList parts;
    if (quality.delayMs != 0) {
        parts.append(u"%1 ms"_s.arg(quality.delayMs));
    }
    if (quality.jitterMs != 0) {
        parts.append(u"+/- %1 ms"_s.arg(quality.jitterMs));
    }
    if (quality.lossPerMille != 0) {
        parts.append(u"%1% loss"_s.arg(quality.lossPerMille / 10.0));
    }
    if (quality.rateKbit != 0) {
        parts.append(u"%1 kbit/s"_s.arg(quality.rateKbit));
    }
    return parts.join(u", "_s);
}

/// The use of a port, after the name of the network.
QString portText(const NetworkPort &port)
{
    QString text;
    switch (port.use) {
    case PortUse::All:
        break;
    case PortUse::Vlan:
        text = u" vlan %1"_s.arg(port.vlan);
        break;
    case PortUse::Trunk:
        text = u" trunk "_s + port.trunk + (port.vlan == 0 ? QString() : u" untagged %1"_s.arg(port.vlan));
        break;
    case PortUse::Mirror:
        text = port.mirror.vlan != 0 ? u" mirror of vlan %1"_s.arg(port.mirror.vlan)
                                     : u" mirror of "_s + port.mirror.vm.toString(QUuid::WithoutBraces) + u':' + port.mirror.nic;
        break;
    }
    if (port.toGuest == port.fromGuest && port.toGuest != LinkQuality{}) {
        return text + u" ("_s + qualityText(port.toGuest) + u')';
    }
    if (port.toGuest != LinkQuality{}) {
        text += u" (to guest: "_s + qualityText(port.toGuest) + u')';
    }
    if (port.fromGuest != LinkQuality{}) {
        text += u" (from guest: "_s + qualityText(port.fromGuest) + u')';
    }
    return text;
}

QJsonObject qualityJson(const LinkQuality &quality)
{
    return {{u"delayMs"_s, static_cast<qint64>(quality.delayMs)},
            {u"jitterMs"_s, static_cast<qint64>(quality.jitterMs)},
            {u"lossPercent"_s, quality.lossPerMille / 10.0},
            {u"rateKbit"_s, static_cast<qint64>(quality.rateKbit)}};
}

/// What a card is connected to, in words for a list.
QString linkText(const NicConfig &nic)
{
    switch (nic.backend) {
    case NicBackend::Bridge:
        return u"bridge "_s + nic.bridge;
    case NicBackend::Internal:
        return u"internal "_s + nic.network + portText(nic.port) + (nic.hostInterface.isEmpty() ? QString() : u" + "_s + nic.hostInterface);
    case NicBackend::None:
    case NicBackend::Passt:
        break;
    }
    return toString(nic.backend);
}

int runNicList(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    // The place in which the guest finds each card (NIC-12).
    const QStringList order = Hardware::guestNicOrder(target->config);
    if (parsed.json()) {
        QJsonArray nics;
        for (const NicConfig &nic : target->config.nics) {
            QStringList forwards;
            for (const PortForward &forward : nic.forwards) {
                forwards.append(formatPortForward(forward));
            }
            nics.append(QJsonObject{
                {u"id"_s, nic.id},
                {u"mac"_s, nic.mac},
                {u"type"_s, toString(nic.backend)},
                {u"model"_s, toString(nic.model)},
                {u"forwards"_s, QJsonArray::fromStringList(forwards)},
                {u"bridge"_s, nic.bridge},
                {u"network"_s, nic.network},
                {u"hostInterface"_s, nic.hostInterface},
                {u"vlan"_s, nic.port.vlan},
                {u"trunk"_s, nic.port.trunk},
                {u"mirrorVlan"_s, nic.port.mirror.vlan},
                {u"mirrorCard"_s, nic.port.mirror.vm.isNull() ? QString() : nic.port.mirror.vm.toString(QUuid::WithoutBraces) + u':' + nic.port.mirror.nic},
                {u"toGuest"_s, qualityJson(nic.port.toGuest)},
                {u"fromGuest"_s, qualityJson(nic.port.fromGuest)},
                {u"cable"_s, nic.cable},
                {u"guestPosition"_s, order.indexOf(nic.id) + 1},
            });
        }
        printJson(QJsonObject{{u"nics"_s, nics}});
        return Exit::Success;
    }
    QList<QStringList> rows{{i18nc("column", "PORT"),
                             i18nc("column", "ID"),
                             i18nc("column", "MODEL"),
                             i18nc("column", "CONNECTED TO"),
                             i18nc("column", "CABLE"),
                             i18nc("column", "MAC"),
                             i18nc("column", "FORWARDS")}};
    for (const NicConfig &nic : target->config.nics) {
        QStringList forwards;
        for (const PortForward &forward : nic.forwards) {
            forwards.append(formatPortForward(forward));
        }
        rows.append({QString::number(order.indexOf(nic.id) + 1),
                     nic.id,
                     toString(nic.model),
                     linkText(nic),
                     nic.cable ? i18nc("the cable of a network card", "in") : i18nc("the cable of a network card", "out"),
                     nic.mac,
                     forwards.isEmpty() ? u"-"_s : forwards.join(u' ')});
    }
    printTable(rows);
    return Exit::Success;
}

int runNicAdd(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    VmConfig &config = target->config;
    const Result<VmManager::NicLink> link = parseNicLink(parsed, u"type"_s);
    if (!link) {
        return reportError(link.error());
    }
    NicConfig nic;
    nic.backend = link->backend;
    const QStringList forwardTexts = parsed.values(u"forward"_s);
    if (nic.backend != NicBackend::Passt && !forwardTexts.isEmpty()) {
        return reportError(Error{ErrorCode::Usage, i18n("Port forwards need a passt network card."), {}});
    }
    for (const QString &text : forwardTexts) {
        const Result<PortForward> forward = parsePortForward(text);
        if (!forward) {
            return reportError(forward.error());
        }
        nic.forwards.append(*forward);
    }
    const Result<NicModel> model =
        parsed.isSet(u"model"_s) ? parseChoice(parsed.value(u"model"_s), Hardware::nicModels(config.machine.chipset)) : Profiles::nicModelFor(config);
    if (!model) {
        return reportError(model.error());
    }
    const Result<QString> id = VmManager::addNic(config, *link, *model, target->world.macs());
    if (!id) {
        return reportError(id.error());
    }
    config.nics.last().forwards = nic.forwards;
    return saveAndReport(*target, config, i18n("Added %1 (%2).", *id, config.nics.constLast().mac));
}

int runNicConnect(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<VmManager::NicLink> link = parseNicLink(parsed, u"type"_s);
    if (!link) {
        return reportError(link.error());
    }
    const QString id = parsed.positional.at(1);
    if (const Status connected = VmManager::connectNic(target->config, id, *link); !connected) {
        return reportError(connected.error());
    }
    const auto nic = std::ranges::find(target->config.nics, id, &NicConfig::id);
    return saveAndReport(*target, target->config, i18n("%1 is connected to: %2", id, linkText(*nic)));
}

/// A number in the range of @p max; for the loss also with one decimal.
Result<unsigned> parseAmount(const Parsed &parsed, const QString &option, unsigned max, int factor = 1)
{
    if (!parsed.isSet(option)) {
        return 0U;
    }
    bool ok = false;
    const double number = parsed.value(option).toDouble(&ok) * factor;
    if (!ok || std::isnan(number) || number < 0 || number > max || std::abs(number - std::round(number)) > 1e-6) {
        return fail(ErrorCode::Usage, i18n("--%1 must be a number from 0 to %2.", option, max / static_cast<unsigned>(factor)));
    }
    return static_cast<unsigned>(std::lround(number));
}

/// In kbit/s, from text such as "512K", "10M" or "1G".
Result<unsigned> parseRate(const Parsed &parsed)
{
    QString text = parsed.value(u"rate"_s).trimmed().toUpper();
    if (!parsed.isSet(u"rate"_s) || text == u"0"_s) {
        return 0U;
    }
    const qsizetype unit = text.isEmpty() ? -1 : u"KMG"_s.indexOf(text.back());
    bool ok = false;
    text.chop(1);
    const uint number = text.toUInt(&ok);
    const quint64 rate = unit < 0 ? 0 : number * std::array<quint64, 3>{1, 1000, 1000000}.at(static_cast<std::size_t>(unit));
    if (!ok || rate < LinkQuality::MinRateKbit || rate > LinkQuality::MaxRateKbit) {
        return fail(ErrorCode::Usage, i18n("--rate must be a speed from 8K to 10G, such as 512K or 10M, or 0 for no limit."));
    }
    return static_cast<unsigned>(rate);
}

int runNicQuality(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const auto nic = std::ranges::find(target->config.nics, id, &NicConfig::id);
    if (nic == target->config.nics.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no network card \"%2\". See: plasma-vm nic list %1", target->config.name, id), {}});
    }
    if (nic->backend != NicBackend::Internal) {
        return reportError(Error{ErrorCode::Usage, i18n("Only the cable of a card in an internal network can be made worse."), {}});
    }
    const Result<unsigned> delay = parseAmount(parsed, u"delay"_s, LinkQuality::MaxDelayMs);
    const Result<unsigned> jitter = parseAmount(parsed, u"jitter"_s, LinkQuality::MaxDelayMs);
    const Result<unsigned> loss = parseAmount(parsed, u"loss"_s, LinkQuality::AllLost, 10);
    const Result<unsigned> rate = parseRate(parsed);
    for (const Result<unsigned> *part : {&delay, &jitter, &loss, &rate}) {
        if (!*part) {
            return reportError(part->error());
        }
    }
    const LinkQuality quality{*delay, *jitter, *loss, *rate};
    if (!quality.isValid()) {
        return reportError(Error{ErrorCode::Usage, i18n("--jitter cannot be larger than --delay."), {}});
    }
    const QString direction = parsed.isSet(u"direction"_s) ? parsed.value(u"direction"_s) : u"both"_s;
    if (!QStringList{u"both"_s, u"to-guest"_s, u"from-guest"_s}.contains(direction)) {
        return reportError(Error{ErrorCode::Usage, i18n("--direction must be both, to-guest or from-guest."), {}});
    }
    if (direction != u"from-guest"_s) {
        nic->port.toGuest = quality;
    }
    if (direction != u"to-guest"_s) {
        nic->port.fromGuest = quality;
    }
    return saveAndReport(*target, target->config, i18n("%1 is connected to: %2", id, linkText(*nic)));
}

/// What a capture is, and how large its file is now.
QJsonObject captureJson(const Capture::State &state)
{
    return {{u"nic"_s, state.nic},
            {u"file"_s, state.file},
            {u"bytes"_s, QFileInfo(state.file).size()},
            {u"maxBytes"_s, state.maxBytes},
            {u"started"_s, state.started.toString(Qt::ISODate)},
            {u"active"_s, state.ended.isEmpty()},
            {u"ended"_s, state.ended}};
}

int runCaptureStart(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    qint64 maxBytes = Capture::DefaultBytes;
    if (parsed.isSet(u"max-size"_s)) {
        const Result<qint64> size = parseSize(parsed.value(u"max-size"_s), u'M');
        if (!size) {
            return reportError(size.error());
        }
        maxBytes = *size;
    }
    const QString nic = parsed.positional.at(1);
    const QString file = parsed.isSet(u"file"_s) ? QFileInfo(parsed.value(u"file"_s)).absoluteFilePath() : Capture::defaultFile(target->vm.folder, nic);
    if (const Status started = Capture::start(target->config.uuid, nic, file, maxBytes); !started) {
        return reportError(started.error());
    }
    out() << i18n("The traffic of %1 goes to %2 until \"plasma-vm capture stop\", or until the file has %3.",
                  nic,
                  file,
                  KFormat().formatByteSize(static_cast<double>(maxBytes)))
          << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runCaptureStop(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(target->config.uuid);
    QStringList nics = parsed.positional.mid(1);
    if (nics.isEmpty() && runtimeDir) {
        const QList<Capture::State> states = Capture::all(*runtimeDir);
        for (const Capture::State &state : states) {
            nics.append(state.nic);
        }
    }
    for (const QString &nic : std::as_const(nics)) {
        const Result<Capture::State> stopped = Capture::stop(target->config.uuid, nic);
        if (!stopped) {
            return reportError(stopped.error());
        }
        out() << i18n("%1: %2 (%3)", nic, stopped->file, KFormat().formatByteSize(static_cast<double>(QFileInfo(stopped->file).size()))) << u"\n"_s;
    }
    if (nics.isEmpty()) {
        out() << i18n("Nothing is being captured.") << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

int runCaptureList(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(target->config.uuid);
    const QList<Capture::State> states = runtimeDir ? Capture::all(*runtimeDir) : QList<Capture::State>();
    if (parsed.json()) {
        QJsonArray captures;
        for (const Capture::State &state : states) {
            captures.append(captureJson(state));
        }
        printJson(QJsonObject{{u"captures"_s, captures}});
        return Exit::Success;
    }
    QList<QStringList> rows{{i18nc("column", "ID"), i18nc("column", "SIZE"), i18nc("column", "STATE"), i18nc("column", "FILE")}};
    for (const Capture::State &state : states) {
        rows.append({state.nic,
                     KFormat().formatByteSize(static_cast<double>(QFileInfo(state.file).size())),
                     state.ended.isEmpty() ? i18nc("state of a packet capture", "running") : state.ended,
                     state.file});
    }
    printTable(rows);
    return Exit::Success;
}

int runNicMove(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    bool ok = false;
    const int position = parsed.positional.at(2).toInt(&ok);
    if (!ok) {
        return reportError(Error{ErrorCode::Usage, i18n("The position must be a number, counted from 1."), {}});
    }
    if (const Status moved = Allocator::moveNic(target->config, id, position - 1); !moved) {
        return reportError(moved.error());
    }
    return saveAndReport(*target, target->config, i18n("The guest finds the cards in this order now: %1", Hardware::guestNicOrder(target->config).join(u' ')));
}

int runNicCable(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const QString wanted = parsed.positional.at(2);
    if (wanted != u"in"_s && wanted != u"out"_s) {
        return reportError(Error{ErrorCode::Usage, i18n("The cable is \"in\" or \"out\"."), {}});
    }
    const auto nic = std::ranges::find(target->config.nics, id, &NicConfig::id);
    if (nic == target->config.nics.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no network card \"%2\". See: plasma-vm nic list %1", target->config.name, id), {}});
    }
    nic->cable = wanted == u"in"_s;
    if (const Status saved = VmStore::save(target->vm.folder, target->config); !saved) {
        return reportError(saved.error());
    }
    applyToRunning(target->vm, target->config);
    out() << (nic->cable ? i18n("The cable of %1 is plugged in.", id) : i18n("The cable of %1 is pulled out.", id)) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runNetworkList(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    // Network, then its interface of this computer and its VMs.
    QMap<QString, std::pair<QString, QStringList>> networks;
    for (const KnownVm &vm : world->discovery.vms) {
        const VmConfig config = vm.config.value_or(VmConfig());
        for (const NicConfig &nic : config.nics) {
            if (nic.backend == NicBackend::Internal) {
                auto &entry = networks[nic.network];
                entry.first = nic.hostInterface.isEmpty() ? entry.first : nic.hostInterface;
                entry.second.append(config.name + u':' + nic.id);
            }
        }
    }
    QJsonArray array;
    QList<QStringList> rows{{i18nc("column", "NETWORK"), i18nc("column", "STATE"), i18nc("column", "HOST INTERFACE"), i18nc("column", "CARDS")}};
    for (auto it = networks.cbegin(); it != networks.cend(); ++it) {
        const bool active = Systemd::state(Paths::networkUnitName(it.key())).value_or(UnitState::Absent) == UnitState::Active;
        array.append(
            QJsonObject{{u"name"_s, it.key()}, {u"active"_s, active}, {u"hostInterface"_s, it->first}, {u"cards"_s, QJsonArray::fromStringList(it->second)}});
        rows.append({it.key(),
                     active ? i18nc("state of a network", "in use") : i18nc("state of a network", "not in use"),
                     it->first.isEmpty() ? u"-"_s : it->first,
                     it->second.join(u' ')});
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"networks"_s, array}});
    } else {
        printTable(rows);
    }
    return Exit::Success;
}

int runAllowBridge(const Parsed &parsed)
{
    const QString &bridge = parsed.positional.at(0);
    if (const Status allowed = HostSetup::allowBridge(bridge); !allowed) {
        return reportError(allowed.error());
    }
    out() << i18n("Virtual machines can use the bridge %1.", bridge) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runCreateInterface(const Parsed &parsed)
{
    const QString &name = parsed.positional.at(0);
    const QString address = parsed.isSet(u"address"_s) ? parsed.value(u"address"_s) : HostNetwork::freeAddress();
    if (HostNetwork::isOwnTap(name)) {
        out() << i18n("The interface %1 is there already.", name) << u"\n"_s;
        out().flush();
        return Exit::Success;
    }
    if (const Status created = HostSetup::createHostInterface(name, address); !created) {
        return reportError(created.error());
    }
    out() << i18n("Created the interface %1 with the address %2. NetworkManager keeps it; to remove it: nmcli connection delete %1", name, address) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runSerialList(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    QJsonArray array;
    QList<QStringList> rows{{i18nc("column", "ID"), i18nc("column", "CONNECTED TO"), i18nc("column", "LOG")}};
    for (const SerialConfig &serial : target->config.serials) {
        array.append(QJsonObject{{u"id"_s, serial.id}, {u"backend"_s, toString(serial.backend)}, {u"device"_s, serial.device}, {u"log"_s, serial.log}});
        rows.append({serial.id, serial.backend == SerialBackend::Host ? serial.device : u"console"_s, serial.log ? i18n("yes") : i18n("no")});
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"serials"_s, array}, {u"hostPorts"_s, QJsonArray::fromStringList(HostNetwork::serialPorts())}});
    } else {
        printTable(rows);
    }
    return Exit::Success;
}

int runSerialConnect(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const QString to = parsed.positional.at(2);
    const auto serial = std::ranges::find(target->config.serials, id, &SerialConfig::id);
    if (serial == target->config.serials.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no serial port \"%2\". See: plasma-vm serial list %1", target->config.name, id), {}});
    }
    const bool ofHost = to != u"console"_s;
    serial->backend = ofHost ? SerialBackend::Host : SerialBackend::Socket;
    serial->device = ofHost ? to : QString();
    if (const Status valid = target->config.check(); !valid) {
        return reportError(valid.error());
    }
    return saveAndReport(*target, target->config, i18n("%1 is connected to: %2", id, to));
}

int runSerialAdd(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString device = parsed.positional.value(1);
    if (const Status added = Allocator::addSerial(target->config.serials, device == u"console"_s ? QString() : device); !added) {
        return reportError(added.error());
    }
    return saveAndReport(*target, target->config, i18n("Added %1.", target->config.serials.constLast().id));
}

int runSerialRemove(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    if (const Status removed = Allocator::removeSerial(target->config.serials, id); !removed) {
        return reportError(removed.error());
    }
    return saveAndReport(*target, target->config, i18n("Removed %1.", id));
}

int runNicSet(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const auto nic = std::ranges::find(target->config.nics, id, &NicConfig::id);
    if (nic == target->config.nics.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no network card \"%2\". See: plasma-vm nic list %1", target->config.name, id), {}});
    }
    const QString key = parsed.positional.at(2);
    const QString value = parsed.positional.at(3);
    if (key == u"mac"_s) {
        nic->mac = value.toLower();
    } else if (key == u"mtu"_s) {
        bool ok = false;
        nic->mtu = value.toInt(&ok);
        if (!ok) {
            return reportError(Error{ErrorCode::Usage, i18n("%1 needs a number.", key), {}});
        }
    } else if (key == u"vhost"_s) {
        if (value != u"on"_s && value != u"off"_s) {
            return reportError(Error{ErrorCode::Usage, i18n("%1 is on or off.", key), {}});
        }
        if (nic->backend != NicBackend::Bridge) {
            return reportError(Error{ErrorCode::Usage, i18n("Only a card on a bridge can use vhost-net."), {}});
        }
        nic->vhost = value == u"on"_s;
    } else {
        return reportError(Error{ErrorCode::Usage, i18n("\"%1\" is not a setting. Settings: %2", key, u"mac, mtu, vhost"_s), {}});
    }
    return saveAndReport(*target, target->config, i18n("%1 has a new setting: %2 = %3", id, key, value));
}

int runNicModel(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<NicModel> model = parseChoice(parsed.positional.at(2), Hardware::nicModels(target->config.machine.chipset));
    if (!model) {
        return reportError(model.error());
    }
    const QString id = parsed.positional.at(1);
    if (const Status changed = Allocator::changeNicModel(target->config, id, *model); !changed) {
        return reportError(changed.error());
    }
    return saveAndReport(*target, target->config, i18n("%1 is a %2 card now.", id, Hardware::label(*model)));
}

int runNicRemove(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    VmConfig &config = target->config;
    const auto found = std::ranges::find_if(config.nics, [&id](const NicConfig &nic) {
        return nic.id == id;
    });
    if (found == config.nics.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no network card \"%2\". See: plasma-vm nic list %1", config.name, id), {}});
    }
    config.nics.erase(found);
    return saveAndReport(*target, config, i18n("Removed %1.", id));
}

int changeForward(const Parsed &parsed, bool add)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const Result<PortForward> forward = parsePortForward(parsed.positional.at(2));
    if (!forward) {
        return reportError(forward.error());
    }
    VmConfig &config = target->config;
    const auto nic = std::ranges::find_if(config.nics, [&id](const NicConfig &candidate) {
        return candidate.id == id;
    });
    if (nic == config.nics.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no network card \"%2\". See: plasma-vm nic list %1", config.name, id), {}});
    }
    if (add) {
        if (nic->backend != NicBackend::Passt) {
            return reportError(Error{ErrorCode::Usage, i18n("Port forwards need a passt network card."), {}});
        }
        nic->forwards.append(*forward);
        return saveAndReport(*target, config, i18n("Added the forward %1 to %2.", formatPortForward(*forward), id));
    }
    if (nic->forwards.removeAll(*forward) == 0) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no forward %2.", id, formatPortForward(*forward)), {}});
    }
    return saveAndReport(*target, config, i18n("Removed the forward %1 from %2.", formatPortForward(*forward), id));
}

int runForwardAdd(const Parsed &parsed)
{
    return changeForward(parsed, true);
}

int runForwardRemove(const Parsed &parsed)
{
    return changeForward(parsed, false);
}

// ---------------------------------------------------------------------------------------
// Registry
// ---------------------------------------------------------------------------------------

int runLocationList(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    if (parsed.json()) {
        printJson(QJsonObject{
            {u"locations"_s, QJsonArray::fromStringList(world->registry.locations())},
            {u"folders"_s, QJsonArray::fromStringList(world->registry.folders())},
        });
        return Exit::Success;
    }
    const QStringList locations = world->registry.locations();
    for (const QString &location : locations) {
        out() << location << (QFileInfo(location).isDir() ? QString() : QString(u"  "_s + i18n("(does not exist yet)"))) << u"\n"_s;
    }
    const QStringList folders = world->registry.folders();
    for (const QString &folder : folders) {
        out() << folder << u"  "_s << i18n("(single virtual machine)") << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

int changeRegistry(const QString &path, Status (Registry::*change)(const QString &), const QString &message)
{
    const Status changed = Registry::change([&](Registry &registry) {
        return (registry.*change)(path);
    });
    if (!changed) {
        return reportError(changed.error());
    }
    out() << message << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runLocationAdd(const Parsed &parsed)
{
    const QString path = QDir::cleanPath(QDir(parsed.positional.at(0)).absolutePath());
    return changeRegistry(path, &Registry::addLocation, i18n("%1 is now a VM location.", path));
}

int runLocationRemove(const Parsed &parsed)
{
    const QString path = QDir::cleanPath(QDir(parsed.positional.at(0)).absolutePath());
    return changeRegistry(path, &Registry::removeLocation, i18n("%1 is no longer a VM location. Its virtual machines were not touched.", path));
}

int runRegister(const Parsed &parsed)
{
    const QString path = QDir::cleanPath(QDir(parsed.positional.at(0)).absolutePath());
    return changeRegistry(path, &Registry::registerFolder, i18n("Registered %1.", path));
}

int runUnregister(const Parsed &parsed)
{
    const QString path = QDir::cleanPath(QDir(parsed.positional.at(0)).absolutePath());
    return changeRegistry(path, &Registry::unregisterFolder, i18n("%1 is no longer registered. The virtual machine was not touched.", path));
}

} // namespace

QList<CommandSpec> deviceCommands()
{
    const OptionSpec bridgeOption{u"bridge"_s, u"name"_s, i18n("Connect to this bridge of the computer.")};
    const OptionSpec networkOption{u"network"_s, u"name"_s, i18n("Connect to the internal network with this name.")};
    const OptionSpec hostInterfaceOption{u"host-interface"_s,
                                         u"name"_s,
                                         i18n("With --network: the TAP interface with which this computer takes part in the network.")};
    const OptionSpec vlanOption{u"vlan"_s,
                                u"number"_s,
                                i18n("With --network: the VLAN of the card. Without it the card gets all frames, tagged ones included.")};
    const OptionSpec trunkOption{u"trunk"_s, u"vlans"_s, i18n("With --network: the card gets these VLANs with their tags, such as 10,20-30, and no others.")};
    const OptionSpec untaggedOption{u"untagged"_s,
                                    u"number"_s,
                                    i18n("With --trunk: the VLAN of the frames without a tag. Without it such frames do not pass.")};
    const OptionSpec mirrorOption{u"mirror"_s,
                                  u"vm:nic"_s,
                                  i18n("With --network: the card gets a copy of the traffic of this card, such as router:net0, and sends nothing.")};
    const OptionSpec mirrorVlanOption{u"mirror-vlan"_s,
                                      u"number"_s,
                                      i18n("With --network: the card gets a copy of the traffic of this VLAN, and sends nothing.")};
    return {
        CommandSpec{{u"disk"_s, u"list"_s}, u"<vm>"_s, 1, 1, i18n("List the disks of a virtual machine."), {jsonOption()}, runDiskList},
        CommandSpec{{u"disk"_s, u"physical"_s}, {}, 0, 0, i18n("List the physical disks of this computer."), {jsonOption()}, runDiskPhysical},
        CommandSpec{{u"disk"_s, u"add"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Add a disk: a new qcow2 image, an existing qcow2 or raw image used in place, or a whole physical disk."),
                    {
                        OptionSpec{u"encrypt"_s, {}, i18n("Encrypt the disk with a password. Nobody can read it without that password.")},
                        OptionSpec{u"create"_s, u"size"_s, i18n("Create a new image of this size, such as 20G.")},
                        OptionSpec{u"file"_s, u"image"_s, i18n("Attach this existing image.")},
                        OptionSpec{u"physical"_s, u"disk"_s, i18n("Attach this whole disk of the computer. The password is asked at every start.")},
                        yesOption(),
                        OptionSpec{u"format"_s, u"format"_s, i18n("With --file: qcow2 or raw, when the detected format is wrong.")},
                        OptionSpec{u"readonly"_s, {}, i18n("Attach the disk read-only.")},
                        OptionSpec{u"bus"_s,
                                   u"connection"_s,
                                   i18n("Connection: virtio-blk, virtio-scsi, sata, nvme, ide, lsi-sas, lsi53c895a, megasas, pvscsi or usb (default: that of "
                                        "the first disk).")},
                    },
                    runDiskAdd},
        CommandSpec{{u"disk"_s, u"bus"_s},
                    u"<vm> <disk> <connection>"_s,
                    3,
                    3,
                    i18n("Change the connection of a disk. An installed system may not start any more when it has no driver for the new one."),
                    {},
                    runDiskBus},
        CommandSpec{{u"disk"_s, u"set"_s},
                    u"<vm> <disk> <setting> <value>"_s,
                    4,
                    4,
                    i18n("Change a setting of a disk: cache (standard, none, writethrough, directsync or unsafe), discard, ssd, iothread or readonly."),
                    {yesOption()},
                    runDiskSet},
        CommandSpec{{u"disk"_s, u"grow"_s},
                    u"<vm> <disk> <size>"_s,
                    3,
                    3,
                    i18n("Make a disk larger: a new size such as 80G, or +20G to add to it. This cannot be undone. Works while the virtual machine runs when "
                         "the disk is connected with VirtIO."),
                    {},
                    runDiskGrow},
        CommandSpec{{u"disk"_s, u"password"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Give the encrypted disks of a virtual machine that is off another password."),
                    {OptionSpec{u"forget"_s, {}, i18n("Only remove the password from KWallet, so that it is asked again.")}},
                    runDiskPassword},
        CommandSpec{{u"disk"_s, u"compact"_s},
                    u"<vm> [<disk>]"_s,
                    1,
                    2,
                    i18n("Make the image of a disk, or of all disks, as small as its content. The virtual machine has to be off. A linked clone gets disks of "
                         "its own this way."),
                    {},
                    runDiskCompact},
        CommandSpec{
            {u"disk"_s, u"move"_s},
            u"<vm> <disk> <folder>"_s,
            3,
            3,
            i18n("Move the image of a disk to another folder or drive; the folder of the virtual machine brings it back. The virtual machine has to be off."),
            {},
            runDiskMove},
        CommandSpec{{u"disk"_s, u"remove"_s},
                    u"<vm> <disk>"_s,
                    2,
                    2,
                    i18n("Remove a disk from a virtual machine. The image file is kept unless asked otherwise."),
                    {OptionSpec{u"delete-file"_s, {}, i18n("Also delete the image file (only inside the VM folder).")}, yesOption()},
                    runDiskRemove},
        CommandSpec{
            {u"disk"_s, u"import"_s},
            u"<vm> <image>"_s,
            2,
            2,
            i18n("Copy a VDI, VMDK, VHD, VHDX, qcow2 or raw image into a new disk. The image itself is not changed."),
            {OptionSpec{u"encrypt"_s, {}, i18n("Encrypt the disk with a password. Nobody can read it without that password.")},
             OptionSpec{u"format"_s, u"format"_s, i18n("The format, when it is not recognised (such as raw).")},
             OptionSpec{
                 u"bus"_s,
                 u"connection"_s,
                 i18n("Connection: virtio-blk, virtio-scsi, sata, nvme, ide, lsi-sas, lsi53c895a, megasas, pvscsi or usb (default: that of the first disk).")}},
            runDiskImport},
        CommandSpec{{u"cd"_s, u"list"_s}, u"<vm>"_s, 1, 1, i18n("List the CD drives of a virtual machine."), {jsonOption()}, runCdList},
        CommandSpec{{u"cd"_s, u"add"_s}, u"<vm> [<iso>]"_s, 1, 2, i18n("Add a CD drive, empty or with an ISO file in it."), {}, runCdAdd},
        CommandSpec{{u"cd"_s, u"remove"_s}, u"<vm> <drive>"_s, 2, 2, i18n("Remove a CD drive. The ISO file is kept."), {}, runCdRemove},
        CommandSpec{{u"cd"_s, u"insert"_s},
                    u"<vm> <drive> <iso>"_s,
                    3,
                    3,
                    i18n("Put an ISO file in a CD drive, also while the virtual machine runs."),
                    {OptionSpec{u"force"_s, {}, i18n("Also when the guest has locked the drive.")}},
                    runCdInsert},
        CommandSpec{{u"cd"_s, u"eject"_s},
                    u"<vm> <drive>"_s,
                    2,
                    2,
                    i18n("Empty a CD drive, also while the virtual machine runs."),
                    {OptionSpec{u"force"_s, {}, i18n("Also when the guest has locked the drive.")}},
                    runCdEject},
        CommandSpec{{u"floppy"_s, u"add"_s}, u"<vm>"_s, 1, 1, i18n("Add an empty floppy drive (i440fx only)."), {}, runFloppyAdd},
        CommandSpec{{u"floppy"_s, u"remove"_s}, u"<vm> <drive>"_s, 2, 2, i18n("Remove a floppy drive. The image file is kept."), {}, runFloppyRemove},
        CommandSpec{{u"floppy"_s, u"insert"_s},
                    u"<vm> <drive> <image>"_s,
                    3,
                    3,
                    i18n("Put a floppy image in a drive, also while the virtual machine runs."),
                    {OptionSpec{u"readonly"_s, {}, i18n("Write-protected.")}},
                    runFloppyInsert},
        CommandSpec{{u"floppy"_s, u"eject"_s}, u"<vm> <drive>"_s, 2, 2, i18n("Empty a floppy drive, also while the virtual machine runs."), {}, runFloppyEject},
        CommandSpec{{u"boot-order"_s},
                    u"<vm> [<device>...]"_s,
                    1,
                    1 + Limits::MaxDisks + Limits::MaxCdroms + Limits::MaxFloppies,
                    i18n("Show the boot order, or set it to the given disks and CD drives, such as cd0 disk0."),
                    {},
                    runBootOrder},
        CommandSpec{{u"nic"_s, u"list"_s}, u"<vm>"_s, 1, 1, i18n("List the network cards of a virtual machine."), {jsonOption()}, runNicList},
        CommandSpec{
            {u"nic"_s, u"add"_s},
            u"<vm>"_s,
            1,
            1,
            i18n("Add a network card."),
            {
                OptionSpec{u"type"_s, u"type"_s, i18n("passt for NAT (default), bridge, internal, or none for a card that is connected to nothing.")},
                bridgeOption,
                networkOption,
                hostInterfaceOption,
                vlanOption,
                trunkOption,
                untaggedOption,
                mirrorOption,
                mirrorVlanOption,
                OptionSpec{
                    u"model"_s,
                    u"model"_s,
                    i18n("virtio-net, e1000e, e1000, igb, i82559, rtl8139, pcnet, tulip, vmxnet3, ne2000 or ne2000-pci (default: that of the first card).")},
                OptionSpec{u"forward"_s, u"spec"_s, i18n("Port forward such as tcp:2222:22; may be given more than once.")},
            },
            runNicAdd},
        CommandSpec{{u"nic"_s, u"connect"_s},
                    u"<vm> <nic>"_s,
                    2,
                    2,
                    i18n("Connect a network card to something else."),
                    {OptionSpec{u"type"_s, u"type"_s, i18n("passt for NAT (default), bridge, internal or none.")},
                     bridgeOption,
                     networkOption,
                     hostInterfaceOption,
                     vlanOption,
                     trunkOption,
                     untaggedOption,
                     mirrorOption,
                     mirrorVlanOption},
                    runNicConnect},
        CommandSpec{{u"nic"_s, u"move"_s},
                    u"<vm> <nic> <position>"_s,
                    3,
                    3,
                    i18n("Give a network card another place in the order in which the guest finds them, counted from 1."),
                    {},
                    runNicMove},
        CommandSpec{{u"nic"_s, u"quality"_s},
                    u"<vm> <nic>"_s,
                    2,
                    2,
                    i18n("Give a card in an internal network a bad cable, also while the virtual machine runs. What is not given is perfect; without options "
                         "all of it is."),
                    {OptionSpec{u"delay"_s, u"ms"_s, i18n("Delay in milliseconds, for each direction.")},
                     OptionSpec{u"jitter"_s, u"ms"_s, i18n("How much shorter or longer the delay of each frame can be.")},
                     OptionSpec{u"loss"_s, u"percent"_s, i18n("How many frames get lost, such as 1.5.")},
                     OptionSpec{u"rate"_s, u"speed"_s, i18n("Highest speed in bits per second, such as 512K or 10M.")},
                     OptionSpec{u"direction"_s, u"direction"_s, i18n("both (default), to-guest or from-guest; the other direction stays as it is.")}},
                    runNicQuality},
        CommandSpec{{u"nic"_s, u"cable"_s},
                    u"<vm> <nic> in|out"_s,
                    3,
                    3,
                    i18n("Plug in or pull out the cable of a network card, also while the virtual machine runs."),
                    {},
                    runNicCable},
        CommandSpec{{u"capture"_s, u"start"_s},
                    u"<vm> <nic>"_s,
                    2,
                    2,
                    i18n("Write the traffic of a network card of a running virtual machine to a file for Wireshark."),
                    {OptionSpec{u"file"_s, u"file"_s, i18n("The new file (default: one in the folder \"captures\" of the virtual machine).")},
                     OptionSpec{u"max-size"_s, u"size"_s, i18n("Stop when the file has this size, such as 500M (default: 1G).")}},
                    runCaptureStart},
        CommandSpec{{u"capture"_s, u"stop"_s},
                    u"<vm> [<nic>]"_s,
                    1,
                    2,
                    i18n("End the packet capture of a network card, or all of them. The file stays."),
                    {},
                    runCaptureStop},
        CommandSpec{{u"capture"_s, u"list"_s}, u"<vm>"_s, 1, 1, i18n("List the packet captures of a running virtual machine."), {jsonOption()}, runCaptureList},
        CommandSpec{{u"network"_s, u"list"_s}, {}, 0, 0, i18n("List the internal networks and the network cards in them."), {jsonOption()}, runNetworkList},
        CommandSpec{{u"network"_s, u"allow-bridge"_s},
                    u"<bridge>"_s,
                    1,
                    1,
                    i18n("Let virtual machines use a bridge of this computer. Asks once for the password of an administrator."),
                    {},
                    runAllowBridge},
        CommandSpec{
            {u"network"_s, u"create-interface"_s},
            u"<name>"_s,
            1,
            1,
            i18n("Create an interface with which this computer takes part in an internal network, through NetworkManager."),
            {OptionSpec{u"address"_s, u"address"_s, i18n("Address of this computer in that network, such as 192.168.56.1/24 (default: one in a free range).")}},
            runCreateInterface},
        CommandSpec{{u"serial"_s, u"list"_s}, u"<vm>"_s, 1, 1, i18n("List the serial ports of a virtual machine."), {jsonOption()}, runSerialList},
        CommandSpec{{u"serial"_s, u"connect"_s},
                    u"<vm> <serial> <device>"_s,
                    3,
                    3,
                    i18n("Give a serial port of this computer, such as one in /dev/serial/by-id, to a virtual machine. The device \"console\" connects it to "
                         "the console again."),
                    {},
                    runSerialConnect},
        CommandSpec{{u"serial"_s, u"add"_s},
                    u"<vm> [<device>]"_s,
                    1,
                    2,
                    i18n("Add a serial port. It is connected to the console, or to the given serial port of this computer."),
                    {},
                    runSerialAdd},
        CommandSpec{{u"serial"_s, u"remove"_s}, u"<vm> <serial>"_s, 2, 2, i18n("Remove a serial port. The ports after it move up."), {}, runSerialRemove},
        CommandSpec{{u"nic"_s, u"set"_s},
                    u"<vm> <nic> <setting> <value>"_s,
                    4,
                    4,
                    i18n("Change a setting of a network card: mac, mtu (0 leaves it to the guest), or vhost (on or off; whether the kernel moves the traffic "
                         "of a card on a bridge)."),
                    {},
                    runNicSet},
        CommandSpec{{u"nic"_s, u"model"_s}, u"<vm> <nic> <model>"_s, 3, 3, i18n("Change the model of a network card."), {}, runNicModel},
        CommandSpec{{u"nic"_s, u"remove"_s}, u"<vm> <nic>"_s, 2, 2, i18n("Remove a network card."), {}, runNicRemove},
        CommandSpec{{u"nic"_s, u"forward"_s, u"add"_s},
                    u"<vm> <nic> <spec>"_s,
                    3,
                    3,
                    i18n("Add a port forward such as tcp:2222:22 or tcp:[::1]:8080:80."),
                    {},
                    runForwardAdd},
        CommandSpec{{u"nic"_s, u"forward"_s, u"remove"_s}, u"<vm> <nic> <spec>"_s, 3, 3, i18n("Remove a port forward."), {}, runForwardRemove},
        CommandSpec{{u"location"_s, u"list"_s}, {}, 0, 0, i18n("List the VM locations and individually registered folders."), {jsonOption()}, runLocationList},
        CommandSpec{{u"location"_s, u"add"_s}, u"<folder>"_s, 1, 1, i18n("Add a folder whose subfolders are virtual machines."), {}, runLocationAdd},
        CommandSpec{{u"location"_s, u"remove"_s}, u"<folder>"_s, 1, 1, i18n("Forget a VM location. Nothing on disk is touched."), {}, runLocationRemove},
        CommandSpec{{u"register"_s}, u"<folder>"_s, 1, 1, i18n("Register a single virtual machine folder outside the VM locations."), {}, runRegister},
        CommandSpec{{u"unregister"_s}, u"<folder>"_s, 1, 1, i18n("Forget a registered folder. Nothing on disk is touched."), {}, runUnregister},
    };
}

} // namespace PlasmaVm::Cli
