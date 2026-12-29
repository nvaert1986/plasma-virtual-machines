// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/diskfiles.h"

#include "browse/browsing.h"
#include "config/vmstore.h"
#include "manage/copytools.h"
#include "manage/encrypteddisks.h"
#include "manage/sharedimages.h"
#include "manage/vmmanager.h"
#include "qemu/qemuimg.h"
#include "registry/localaccess.h"
#include "snapshot/snapshots.h"
#include "storage/diskimport.h"
#include "storage/diskkey.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>

#include <algorithm>
#include <cstdio>
#include <optional>

#include <fcntl.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::DiskFiles
{

namespace
{

/// What a new image is called until it takes the place of the old one.
constexpr QLatin1StringView NewSuffix{".plasma-vm-new"};

/// A VM that stays off and unchanged for as long as this exists.
struct Held {
    FolderLock lock;
    KnownVm vm;
    QList<KnownVm> all;
    DiskConfig disk;
    /// The image as a real path.
    QString file;
};

QString realPath(const KnownVm &vm, const DiskConfig &disk)
{
    return QFileInfo(VmStore::resolvePath(vm.folder, disk.file)).canonicalFilePath();
}

QString snapshotObstacle(const KnownVm &vm)
{
    const Result<SnapshotIndex> snapshots = Snapshots::list(vm.folder);
    if (!snapshots) {
        return snapshots.error().message;
    }
    return snapshots->snapshots.isEmpty() ? QString() : i18n("%1 has snapshots, which are inside its disks. Delete them first.", vm.validConfig().name);
}

/// What is in the way of both.
QString obstacle(const KnownVm &vm, const DiskConfig &disk, const QString &file, const QList<KnownVm> &all)
{
    if (disk.physical) {
        return i18n("%1 is a physical disk.", disk.id);
    }
    if (file.isEmpty()) {
        return i18n("The image %1 does not exist.", VmStore::resolvePath(vm.folder, disk.file));
    }
    if (const QString snapshots = snapshotObstacle(vm); !snapshots.isEmpty()) {
        return snapshots;
    }
    if (VmManager::imagesOfOthers(vm.folder, all).contains(file)) {
        return i18n("Another virtual machine uses the image %1 too.", file);
    }
    return {};
}

/// An image that shares its content with clones becomes larger without them, not smaller.
QString compactObstacle(const KnownVm &vm, const DiskConfig &disk, const QString &file, const QList<KnownVm> &all)
{
    if (const QString both = obstacle(vm, disk, file, all); !both.isEmpty()) {
        return both;
    }
    const Status unused = SharedImages::checkUnused(vm.folder, SharedImages::chain(file, QemuImg::formatOf(disk)), all);
    return unused ? QString() : unused.error().message;
}

Result<Held> hold(const KnownVm &vm, const QString &diskId)
{
    Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    Result<FolderLock> lock = FolderLock::acquire(vm.folder, 10000);
    if (!lock) {
        return fail(lock.error());
    }
    const Result<VmConfig> config = VmStore::load(vm.folder);
    if (!config) {
        return fail(config.error());
    }
    KnownVm present = vm;
    present.config = *config;
    const auto disk = std::ranges::find(config->disks, diskId, &DiskConfig::id);
    if (disk == config->disks.end()) {
        return fail(ErrorCode::NotFound, i18n("%1 has no disk \"%2\". See: plasma-vm disk list %1", config->name, diskId));
    }
    if (VmManager::isRunningFromFolder(present)) {
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", config->name));
    }
    if (const Status room = Browsing::makeRoom(present); !room) {
        return fail(room.error());
    }
    if (const Status whole = Snapshots::checkFinished(vm.folder); !whole) {
        return fail(whole.error());
    }
    // The content of another file would come along into the new image.
    if (const QStringList things = LocalAccess::open(vm.folder, *config); !things.isEmpty()) {
        return fail(ErrorCode::WrongState, i18n("The settings of %1 name things of this computer that nobody agreed to here.", config->name), things);
    }
    if (disk->encrypted) {
        if (const Status opens = EncryptedDisks::checkImage(VmStore::resolvePath(vm.folder, disk->file), *config); !opens) {
            return fail(opens.error());
        }
    }
    QString file = realPath(present, *disk);
    return Held{std::move(*lock), std::move(present), inventory->discovery.vms, *disk, std::move(file)};
}

Result<qint64> usedBytes(const QString &file, const QString &format)
{
    if (format == QemuImg::EncryptedFormat) {
        return EncryptedDisks::usedBytes(file);
    }
    const Result<ImageInfo> info = QemuImg::info(Paths::qemuImgBinary(), file, format);
    return info ? Result<qint64>(info->actualSizeBytes) : fail(info.error());
}

/// Writes the whole content of an image to a new file, compares both, and makes sure that the drive has it.
Status writeAgain(const QString &file, const QString &format, const QString &target, const TaskControl &control)
{
    const QString program = Paths::qemuImgBinary();
    // An image with a backing file needs the space of both.
    const Result<qint64> needed = QemuImg::neededBytes(program, file, format);
    if (!needed) {
        return fail(needed.error());
    }
    if (const std::optional<qint64> available = DiskImport::freeSpace(QFileInfo(target).path()); available && *available < *needed) {
        const KFormat text;
        return fail(ErrorCode::Io,
                    i18n("There is not enough free space. The new image needs %1 and %2 are free.",
                         text.formatByteSize(static_cast<double>(*needed)),
                         text.formatByteSize(static_cast<double>(*available))));
    }
    auto removeTarget = qScopeGuard([&target] {
        QFile::remove(target);
    });
    Parts parts(control, 100);
    if (const Status written = DiskImport::flatten(program, file, format, target, parts.next(60), format); !written) {
        return written;
    }
    if (const Status same = DiskImport::compare(program, file, format, target, format, parts.next(40)); !same) {
        return same;
    }
    QFile::setPermissions(target, QFile::permissions(file) | QFile::ReadOwner | QFile::WriteOwner);
    if (!syncToDrive(target)) {
        return fail(ErrorCode::Io, i18n("Cannot write %1.", target));
    }
    removeTarget.dismiss();
    return {};
}

/// Images in the folder of the VM that it needed before and does not need any more.
void removeOldBase(const Held &held, const QList<SharedImages::Part> &oldChain, const VmConfig &config)
{
    if (oldChain.size() > 1) {
        SharedImages::removeImage(held.vm.folder, oldChain.at(1).file, oldChain.at(1).format, config, held.all);
    }
}

/// A free name for the image in its new folder.
QString freeName(const Held &held, const QString &folder)
{
    const QString suffix = held.disk.format == DiskFormat::Raw ? u"img"_s : u"qcow2"_s;
    const QString base = QDir(folder).filePath(held.vm.validConfig().name + u'-' + held.disk.id);
    QString path = base + u'.' + suffix;
    for (int number = 2; QFileInfo::exists(path); ++number) {
        path = u"%1-%2.%3"_s.arg(base).arg(number).arg(suffix);
    }
    return path;
}

} // namespace

Result<Usage> usage(const KnownVm &vm, const DiskConfig &disk)
{
    Usage result;
    result.file = VmStore::resolvePath(vm.folder, disk.file);
    const Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    const QString file = realPath(vm, disk);
    result.moveObstacle = obstacle(vm, disk, file, inventory->discovery.vms);
    result.compactObstacle = compactObstacle(vm, disk, file, inventory->discovery.vms);
    if (disk.physical || file.isEmpty()) {
        return result;
    }
    if (disk.encrypted && !DiskKey::current()) {
        result.usedBytes = EncryptedDisks::usedBytes(file);
        return result;
    }
    const Result<ImageInfo> info = QemuImg::info(Paths::qemuImgBinary(), file, QemuImg::formatOf(disk));
    if (!info) {
        return fail(info.error());
    }
    result.sizeBytes = info->virtualSizeBytes;
    result.usedBytes = info->actualSizeBytes;
    result.isLinked = info->hasBackingFile;
    return result;
}

Result<Outcome> compact(const KnownVm &vm, const QString &diskId, const TaskControl &control)
{
    const Result<Held> held = hold(vm, diskId);
    if (!held) {
        return fail(held.error());
    }
    if (const QString reason = compactObstacle(held->vm, held->disk, held->file, held->all); !reason.isEmpty()) {
        return fail(ErrorCode::WrongState, reason);
    }
    const QString format = QemuImg::formatOf(held->disk);
    const Result<qint64> before = usedBytes(held->file, format);
    if (!before) {
        return fail(before.error());
    }
    const QList<SharedImages::Part> oldChain = SharedImages::parts(held->file, format);
    const QString fresh = held->file + NewSuffix;
    // Left behind when the computer lost its power.
    QFile::remove(fresh);
    if (const Status written = writeAgain(held->file, format, fresh, control); !written) {
        return fail(written.error());
    }
    const Result<qint64> after = usedBytes(fresh, format);
    if (!after || (oldChain.size() == 1 && *after >= *before)) {
        QFile::remove(fresh);
        return after ? Result<Outcome>(Outcome{held->file, *before, *before}) : fail(after.error());
    }
    // In one step, so that there is always a whole image.
    if (std::rename(QFile::encodeName(fresh).constData(), QFile::encodeName(held->file).constData()) != 0) {
        QFile::remove(fresh);
        return fail(ErrorCode::Io, i18n("Cannot write %1.", held->file));
    }
    // Without the new name on the drive, a power failure would bring back the image that needs the old base.
    if (syncToDrive(QFileInfo(held->file).path())) {
        removeOldBase(*held, oldChain, held->vm.validConfig());
    }
    control.report(100);
    return Outcome{held->file, *before, *after};
}

Result<Outcome> move(const KnownVm &vm, const QString &diskId, const QString &folder, const TaskControl &control)
{
    const Result<Held> held = hold(vm, diskId);
    if (!held) {
        return fail(held.error());
    }
    if (const QString reason = obstacle(held->vm, held->disk, held->file, held->all); !reason.isEmpty()) {
        return fail(ErrorCode::WrongState, reason);
    }
    if (const Status unused = SharedImages::checkUnused(held->vm.folder, {held->file}, held->all); !unused) {
        return fail(unused.error());
    }
    const QString wanted = QFileInfo(folder).canonicalFilePath();
    if (wanted.isEmpty() || !QFileInfo(wanted).isDir()) {
        return fail(ErrorCode::NotFound, i18n("The folder %1 does not exist.", folder));
    }
    const QString own = QFileInfo(held->vm.folder).canonicalFilePath();
    const bool home = wanted == own || wanted.startsWith(own + u'/');
    if (home ? VmStore::mayDelete(held->vm.folder, held->file) : wanted == QFileInfo(held->file).path()) {
        return fail(ErrorCode::WrongState, i18n("%1 is already in that folder.", diskId));
    }
    if (home) {
        (void)QDir(held->vm.folder).mkpath(QString(VmStore::DisksDirName));
    }
    const QString target = home && held->disk.format == DiskFormat::Qcow2
        ? VmManager::freeImagePath(held->vm.folder, diskId)
        : freeName(*held, home ? QDir(held->vm.folder).filePath(QString(VmStore::DisksDirName)) : wanted);
    const QString format = QemuImg::formatOf(held->disk);
    const Result<qint64> before = usedBytes(held->file, format);
    if (!before) {
        return fail(before.error());
    }
    const QList<SharedImages::Part> oldChain = SharedImages::parts(held->file, format);
    // On the same drive the file only gets another name, and has both until the VM knows the new one.
    const bool sameDrive = oldChain.size() == 1 && ::link(QFile::encodeName(held->file).constData(), QFile::encodeName(target).constData()) == 0;
    if (!sameDrive) {
        const QString fresh = target + NewSuffix;
        QFile::remove(fresh);
        if (const Status written = writeAgain(held->file, format, fresh, control); !written) {
            return fail(written.error());
        }
        if (!QFile::rename(fresh, target)) {
            QFile::remove(fresh);
            return fail(ErrorCode::Io, i18n("Cannot create the image %1.", target));
        }
    }
    auto removeTarget = qScopeGuard([&target] {
        QFile::remove(target);
    });
    // The VM may only name a file whose name is on the drive too.
    if (!syncToDrive(QFileInfo(target).path())) {
        return fail(ErrorCode::Io, i18n("Cannot write %1.", target));
    }
    const Result<qint64> after = usedBytes(target, format);
    if (!after) {
        return fail(after.error());
    }
    VmConfig config = held->vm.validConfig();
    for (DiskConfig &disk : config.disks) {
        if (disk.id == diskId) {
            disk.file = home ? QDir(own).relativeFilePath(QFileInfo(target).canonicalFilePath()) : target;
        }
    }
    if (const Status saved = VmStore::saveLocked(held->vm.folder, config); !saved) {
        return fail(saved.error());
    }
    removeTarget.dismiss();
    // The user chose the place just now. When this fails, there is one more question at the next start.
    (void)LocalAccess::agree(held->vm.folder, config);
    QFile::remove(held->file);
    removeOldBase(*held, oldChain, config);
    control.report(100);
    return Outcome{target, *before, *after};
}

} // namespace PlasmaVm::DiskFiles
