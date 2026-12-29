// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/vmcopy.h"

#include "manage/encrypteddisks.h"

#include "config/allocator.h"
#include "config/forwardspec.h"
#include "config/vmstore.h"
#include "lifecycle/vmcontrol.h"
#include "host/hostcards.h"
#include "manage/copytools.h"
#include "manage/inventory.h"
#include "manage/sharedimages.h"
#include "manage/vmmanager.h"
#include "qemu/qemuimg.h"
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
#include <QTemporaryDir>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::VmCopy
{

namespace
{

/// The hardware of the clone, still with the files of the original.
VmConfig makeConfig(const VmConfig &original, const QString &name, const Inventory &inventory)
{
    VmConfig config = original;
    config.formatVersion = CurrentFormatVersion;
    config.name = name;
    VmManager::makeAnother(config, inventory);
    config.created = QDateTime::currentDateTimeUtc();
    config.revision = 0;
    // Both starting at login, or a clone that cannot be deleted, is not what a copy is for.
    config.lifecycle.autostart = false;
    config.lifecycle.isProtected = false;
    // What is made from a template is there to be used.
    config.isTemplate = false;
    config.cards.clear();
    config.disks.removeIf([](const DiskConfig &disk) {
        return disk.physical.has_value();
    });
    Allocator::dropUnusedController(config);
    for (NicConfig &nic : config.nics) {
        nic.forwards.clear();
    }
    return config;
}

/// What the user wants different from the original (TPL-2).
Status applyWishes(VmConfig &config, const CloneRequest &request)
{
    const int before = config.cpu.total();
    config.cpu.sockets = request.sockets.value_or(config.cpu.sockets);
    config.cpu.cores = request.cores.value_or(config.cpu.cores);
    if (config.cpu.total() != before) {
        // All of what was asked for, and not as many as the original starts with.
        config.cpu.inUse = 0;
    }
    config.memory.sizeMiB = request.memoryMiB.value_or(config.memory.sizeMiB);
    // Room to grow that is less than what there is means nothing.
    if (config.memory.maximumMiB > 0 && config.memory.maximumMiB < config.memory.sizeMiB) {
        config.memory.maximumMiB = config.memory.sizeMiB;
    }
    if (request.nicLink) {
        if (config.nics.isEmpty()) {
            return fail(ErrorCode::Usage, i18n("The original has no network card."));
        }
        if (const Status connected = VmManager::connectNic(config, config.nics.constFirst().id, *request.nicLink); !connected) {
            return connected;
        }
    }
    // Before anything is copied.
    return config.check();
}

/// The file in the clone for one that the original names: at the same place, or in @p otherwise.
QString placeFor(const QString &vmFolder, const QString &stored, const QString &otherwise)
{
    const QString storable = VmStore::storablePath(vmFolder, VmStore::resolvePath(vmFolder, stored));
    return isAbsolutePath(storable) ? otherwise : storable;
}

/// What is no disk: the variables of the firmware, and media. The TPM stays empty (choice L2).
Status copySmallFiles(const QString &vmFolder, const QString &target, VmConfig &config, const TaskControl &control)
{
    if (config.uefi) {
        const QString from = VmStore::resolvePath(vmFolder, config.uefi->variables);
        config.uefi->variables = placeFor(vmFolder, config.uefi->variables, u"uefi/variables.fd"_s);
        const QString to = VmStore::resolvePath(target, config.uefi->variables);
        if (!QDir().mkpath(QFileInfo(to).path())) {
            return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", QFileInfo(to).path()));
        }
        // A plain copy of the file would bring its snapshots.
        const Status copied =
            config.uefi->format == DiskFormat::Qcow2 ? DiskImport::flatten(Paths::qemuImgBinary(), from, u"qcow2"_s, to, control) : copyFile(from, to, control);
        if (!copied) {
            return copied;
        }
    }
    for (CdromConfig &cdrom : config.cdroms) {
        const QString from = VmStore::resolvePath(vmFolder, cdrom.file);
        const QString stored = placeFor(vmFolder, cdrom.file, {});
        // An ISO file elsewhere is only read, so both can have it.
        if (cdrom.file.isEmpty() || stored.isEmpty()) {
            continue;
        }
        cdrom.file = stored;
        const QString to = VmStore::resolvePath(target, stored);
        if (!QFileInfo::exists(from) || QFileInfo::exists(to)) {
            continue;
        }
        if (const Status copied = copyFile(from, to, control); !copied) {
            return copied;
        }
    }
    for (FloppyConfig &floppy : config.floppies) {
        const QString from = VmStore::resolvePath(vmFolder, floppy.file);
        const QString stored = placeFor(vmFolder, floppy.file, floppy.readOnly ? QString() : u"disks/%1.img"_s.arg(floppy.id));
        if (floppy.file.isEmpty() || stored.isEmpty()) {
            continue;
        }
        floppy.file = stored;
        const QString to = VmStore::resolvePath(target, stored);
        if (!QFileInfo::exists(from) || QFileInfo::exists(to)) {
            continue;
        }
        if (const Status copied = copyFile(from, to, control); !copied) {
            return copied;
        }
    }
    return {};
}

QString cloneDisk(const DiskConfig &disk)
{
    return QString(VmStore::DisksDirName) + u'/' + disk.id + u".qcow2"_s;
}

/// Copies the disks in full.
Status copyDisks(const QString &vmFolder, const QString &target, VmConfig &config, const TaskControl &control)
{
    QHash<QString, qint64> sizes;
    qint64 total = 0;
    for (const DiskConfig &disk : std::as_const(config.disks)) {
        const Result<qint64> size = QemuImg::neededBytes(Paths::qemuImgBinary(), VmStore::resolvePath(vmFolder, disk.file), QemuImg::formatOf(disk));
        if (!size) {
            return fail(size.error());
        }
        sizes.insert(disk.id, *size);
        total += *size;
    }
    if (const std::optional<qint64> available = DiskImport::freeSpace(target); available && *available < total) {
        const KFormat format;
        return fail(ErrorCode::Io,
                    i18n("There is not enough free space. The copy needs about %1 and %2 are free.",
                         format.formatByteSize(static_cast<double>(total)),
                         format.formatByteSize(static_cast<double>(*available))));
    }
    Parts parts(control, total);
    for (DiskConfig &disk : config.disks) {
        const QString from = VmStore::resolvePath(vmFolder, disk.file);
        const QString stored = cloneDisk(disk);
        if (const Status copied = DiskImport::flatten(Paths::qemuImgBinary(),
                                                      from,
                                                      QemuImg::formatOf(disk),
                                                      VmStore::resolvePath(target, stored),
                                                      parts.next(sizes.value(disk.id)),
                                                      disk.encrypted ? QString(QemuImg::EncryptedFormat) : u"qcow2"_s);
            !copied) {
            return copied;
        }
        disk.file = stored;
        disk.format = DiskFormat::Qcow2;
    }
    return {};
}

/// The change of the original for a linked clone. Without commit() it is as if nothing happened.
class Link
{
public:
    explicit Link(QString vmFolder, const VmConfig &config)
        : m_folder(std::move(vmFolder))
        , m_before(config)
        , m_after(config)
    {
    }
    ~Link()
    {
        if (m_committed) {
            return;
        }
        if (m_saved) {
            // The lock is still held, so nothing has written to the new images yet.
            m_before.revision = m_after.revision;
            if (!VmStore::saveLocked(m_folder, m_before)) {
                return;
            }
        }
        for (const auto &[file, permissions] : std::as_const(m_permissions)) {
            QFile::setPermissions(file, permissions);
        }
        for (const QString &file : std::as_const(m_created)) {
            QFile::remove(file);
        }
    }
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;

    /// Gives the clone and the original each an image on top of the present one.
    [[nodiscard]] Status linkDisk(const QString &target, DiskConfig &disk)
    {
        const QString qemuImg = Paths::qemuImgBinary();
        QString base = VmStore::resolvePath(m_folder, disk.file);
        QString format = QemuImg::formatOf(disk);
        const Result<ImageInfo> info = QemuImg::info(qemuImg, base, format);
        if (!info) {
            return fail(info.error());
        }
        bool shareItself = true;
        // After an earlier clone nothing may have been written yet. Then there is no need for one more layer.
        // Not for what belongs to another VM, which would not know this clone.
        if (info->hasBackingFile && !info->backingFormat.isEmpty() && isAbsolutePath(info->backingFile)
            && VmStore::mayDelete(m_folder, QDir::cleanPath(info->backingFile)) && QemuImg::isUntouched(qemuImg, base)) {
            base = QDir::cleanPath(info->backingFile);
            format = info->backingFormat;
            shareItself = false;
        }
        const QString stored = cloneDisk(disk);
        if (const Status made = QemuImg::createOverlay(qemuImg, VmStore::resolvePath(target, stored), base, format, info->virtualSizeBytes); !made) {
            return made;
        }
        // Also for a disk that cannot be written, because that is only a setting.
        if (shareItself) {
            const QString own = VmManager::freeImagePath(m_folder, disk.id);
            if (!QDir().mkpath(QFileInfo(own).path())) {
                return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", QFileInfo(own).path()));
            }
            // By its place from here, so that the folder of the original can be moved.
            const QString relative = VmStore::isInsideFolder(m_folder, base) ? QDir(QFileInfo(own).path()).relativeFilePath(base) : base;
            const QString backing = isAbsolutePath(relative) || relative.startsWith("../"_L1) ? relative : u"./"_s + relative;
            m_created.append(own);
            if (const Status made = QemuImg::createOverlay(qemuImg, own, backing, format, info->virtualSizeBytes); !made) {
                return made;
            }
            const auto present = std::ranges::find(m_after.disks, disk.id, &DiskConfig::id);
            present->file = VmStore::storablePath(m_folder, own);
            present->format = DiskFormat::Qcow2;
            m_permissions.append({base, QFile::permissions(base)});
        }
        disk.file = stored;
        disk.format = DiskFormat::Qcow2;
        return {};
    }

    /// From here on the original writes to its new images.
    [[nodiscard]] Status save()
    {
        if (m_after == m_before) {
            return {};
        }
        if (const Status saved = VmStore::saveLocked(m_folder, m_after); !saved) {
            return saved;
        }
        m_saved = true;
        for (const auto &[file, permissions] : std::as_const(m_permissions)) {
            // Not on every file system. It only guards against other programs.
            QFile::setPermissions(file, permissions & ~(QFile::WriteOwner | QFile::WriteUser | QFile::WriteGroup | QFile::WriteOther));
        }
        return {};
    }

    void commit()
    {
        m_committed = true;
    }
    [[nodiscard]] const VmConfig &config() const
    {
        return m_after;
    }

private:
    QString m_folder;
    VmConfig m_before;
    VmConfig m_after;
    QStringList m_created;
    QList<std::pair<QString, QFile::Permissions>> m_permissions;
    bool m_saved = false;
    bool m_committed = false;
};

QString linkObstacle(const QString &vmFolder, const VmConfig &config)
{
    const Result<SnapshotIndex> snapshots = Snapshots::list(vmFolder);
    if (!snapshots) {
        return snapshots.error().message;
    }
    if (!snapshots->snapshots.isEmpty()) {
        return i18n("%1 has snapshots, which are inside its disks. A linked clone is possible without them.", config.name);
    }
    if (std::ranges::contains(config.disks, true, &DiskConfig::encrypted)) {
        return i18n("%1 has an encrypted disk, whose content cannot be shared. A complete clone is possible.", config.name);
    }
    const bool anyImage = std::ranges::any_of(config.disks, [](const DiskConfig &disk) {
        return !disk.physical;
    });
    return anyImage ? QString() : i18n("%1 has no disk image to share.", config.name);
}

} // namespace

QString tpmText()
{
    return i18n(
        "The clone gets an empty TPM. Microsoft Windows with BitLocker or device encryption asks once for the recovery key, and signing in with a PIN has to "
        "be set up "
        "again. Have that key ready.");
}

ClonePreview preview(const KnownVm &vm)
{
    ClonePreview result;
    if (!vm.config) {
        return result;
    }
    VmConfig config = *vm.config;
    for (const DiskConfig &disk : std::as_const(config.disks)) {
        if (disk.physical) {
            result.leftOut.append(i18n("The physical disk %1", disk.file));
        }
    }
    for (const CardConfig &card : std::as_const(config.cards)) {
        result.leftOut.append(i18n("The card %1", HostCards::title(card)));
    }
    for (const NicConfig &nic : std::as_const(config.nics)) {
        for (const PortForward &forward : nic.forwards) {
            result.leftOut.append(i18n("The forwarded port %1", formatPortForward(forward)));
        }
    }
    // The clone gets files of its own for these.
    config.disks.clear();
    config.uefi.reset();
    config.floppies.removeIf([](const FloppyConfig &floppy) {
        return !floppy.readOnly;
    });
    result.shared = LocalAccess::things(vm.folder, config);
    result.hasTpm = config.tpm.enabled;
    result.linkObstacle = linkObstacle(vm.folder, *vm.config);
    return result;
}

Result<QString> clone(const KnownVm &vm, const CloneRequest &request, const TaskControl &control)
{
    Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    if (const Status name = VmManager::checkName(request.name, *inventory); !name) {
        return fail(name.error());
    }
    const QString location = QDir::cleanPath(request.location.isEmpty() ? QFileInfo(vm.folder).path() : QDir(request.location).absolutePath());
    QString folder = QDir(location).filePath(request.name);
    if (QFileInfo::exists(folder)) {
        return fail(ErrorCode::WrongState, i18n("The folder %1 already exists.", folder));
    }
    if (!QDir().mkpath(location)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1. Check that the location exists and is writable.", location));
    }

    // Held until the end, so that the original does not start or change meanwhile.
    const Result<FolderLock> lock = FolderLock::acquire(vm.folder, 10000);
    if (!lock) {
        return fail(lock.error());
    }
    const Result<VmConfig> original = VmStore::load(vm.folder);
    if (!original) {
        return fail(original.error());
    }
    if (VmManager::isRunningFromFolder(KnownVm{vm.folder, *original, {}})) {
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", original->name));
    }
    if (const Status whole = Snapshots::checkFinished(vm.folder); !whole) {
        return fail(whole.error());
    }
    if (const Status installed = UnattendedInstall::checkReady(vm.folder, original->name); !installed) {
        return fail(installed.error());
    }
    if (const Status taken = FirstStart::checkTaken(vm.folder, original->name); !taken) {
        return fail(taken.error());
    }
    if (const QStringList things = LocalAccess::open(vm.folder, *original); !things.isEmpty()) {
        return fail(ErrorCode::WrongState, i18n("The settings of %1 name things of this computer that nobody agreed to here.", original->name), things);
    }
    if (const Status opens = EncryptedDisks::check(vm.folder, *original); !opens) {
        return fail(opens.error());
    }
    if (request.linked) {
        if (const QString obstacle = linkObstacle(vm.folder, *original); !obstacle.isEmpty()) {
            return fail(ErrorCode::WrongState, obstacle);
        }
    }

    QTemporaryDir work(QDir(location).filePath(u".%1-XXXXXX"_s.arg(request.name)));
    if (!work.isValid() || !QDir(work.path()).mkpath(QString(VmStore::DisksDirName))) {
        return fail(ErrorCode::Io, i18n("Cannot create a folder in %1. Check that the location exists and is writable.", location));
    }
    VmConfig config = makeConfig(*original, request.name, *inventory);
    if (const Status changed = applyWishes(config, request); !changed) {
        return fail(changed.error());
    }
    if (const Status copied = copySmallFiles(vm.folder, work.path(), config, control); !copied) {
        return fail(copied.error());
    }
    Link link(vm.folder, *original);
    if (request.linked) {
        for (DiskConfig &disk : config.disks) {
            if (const Status linked = link.linkDisk(work.path(), disk); !linked) {
                return fail(linked.error());
            }
        }
    } else if (const Status copied = copyDisks(vm.folder, work.path(), config, control); !copied) {
        return fail(copied.error());
    }
    if (const Status created = VmStore::create(work.path(), config); !created) {
        return fail(created.error());
    }
    if (control.isCancelled()) {
        return fail(cancelledError());
    }
    if (request.linked) {
        // First, so that there is never a clone that the original does not know.
        if (const Status remembered = SharedImages::remember(vm.folder, {config.uuid, config.name, folder}); !remembered) {
            return fail(remembered.error());
        }
        if (const Status saved = link.save(); !saved) {
            return fail(saved.error());
        }
    }
    QFile::remove(QDir(work.path()).filePath(u".plasma-vm.lock"_s));
    if (!QDir().rename(work.path(), folder)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1. Check that the location exists and is writable.", folder));
    }
    work.setAutoRemove(false);
    link.commit();
    if (request.linked) {
        // An image outside its folder is now read as the base of another one.
        (void)LocalAccess::agree(vm.folder, link.config());
    }
    // The user saw what it has. When this fails, there is one more question at its first start.
    (void)LocalAccess::agree(folder, config);

    if (const Status known = VmManager::makeLocationKnown(location); !known) {
        return fail(known.error().code,
                    i18n("The clone is ready in %1, but this location could not be added to the list.", folder),
                    {known.error().fullText()});
    }
    control.report(100);
    return folder;
}

} // namespace PlasmaVm::VmCopy
