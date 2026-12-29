// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/throwaway.h"

#include "config/vmconfig.h"
#include "config/vmstore.h"
#include "qemu/commandline.h"
#include "qemu/qemuimg.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>

using namespace Qt::Literals::StringLiterals;

namespace PlasmaVm::Throwaway
{

namespace
{

constexpr QFileDevice::Permissions OwnerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner;

QString markerFile(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"throwaway"_s);
}

Status copyPrivate(const QString &from, const QString &to)
{
    QFile source(from);
    if (!source.copy(to)) {
        return fail(ErrorCode::Io, i18n("Cannot copy %1: %2", from, source.errorString()));
    }
    QFile::setPermissions(to, OwnerOnly);
    return {};
}

} // namespace

Status prepare(const QString &vmFolder, const VmConfig &config)
{
    if (const Status removed = remove(vmFolder); !removed) {
        return removed;
    }
    const QString folder = CommandLine::throwawayDir(vmFolder);
    if (!QDir().mkdir(folder)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", folder));
    }
    QFile::setPermissions(folder, OwnerOnly | QFileDevice::ExeOwner);
    auto undo = qScopeGuard([&vmFolder] {
        (void)remove(vmFolder);
    });

    const QString qemuImg = Paths::qemuImgBinary();
    for (const DiskConfig &disk : config.disks) {
        if (!CommandLine::hasThrowawayLayer(disk)) {
            continue;
        }
        const Result<ImageInfo> image = QemuImg::info(qemuImg, VmStore::resolvePath(vmFolder, disk.file), QemuImg::formatOf(disk));
        if (!image) {
            return fail(image.error());
        }
        const QString layer = CommandLine::throwawayImage(vmFolder, disk.id);
        const Status made = disk.encrypted ? QemuImg::createEncrypted(qemuImg, layer, image->virtualSizeBytes)
                                           : QemuImg::createQcow2(qemuImg, layer, image->virtualSizeBytes);
        if (!made) {
            return made;
        }
        QFile::setPermissions(layer, OwnerOnly);
    }
    if (config.uefi) {
        if (const Status copied = copyPrivate(VmStore::resolvePath(vmFolder, config.uefi->variables), CommandLine::throwawayVariables(vmFolder)); !copied) {
            return copied;
        }
    }
    if (config.tpm.enabled) {
        const QString target = CommandLine::tpmStateDir(folder);
        if (!QDir().mkdir(target)) {
            return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", target));
        }
        QFile::setPermissions(target, OwnerOnly | QFileDevice::ExeOwner);
        // A VM that never ran has no TPM state yet. The lock file of swtpm belongs to its own run.
        QDirIterator files(CommandLine::tpmStateDir(vmFolder), QDir::Files | QDir::Hidden | QDir::NoSymLinks);
        while (files.hasNext()) {
            const QFileInfo file = files.nextFileInfo();
            if (file.fileName() == ".lock"_L1) {
                continue;
            }
            if (const Status copied = copyPrivate(file.filePath(), QDir(target).filePath(file.fileName())); !copied) {
                return copied;
            }
        }
    }
    undo.dismiss();
    return {};
}

Status remove(const QString &vmFolder)
{
    const QString folder = CommandLine::throwawayDir(vmFolder);
    const QFileInfo info(folder);
    // A link in a folder from elsewhere is removed itself, and never what it points to.
    const bool gone = info.isSymLink() || (info.exists() && !info.isDir()) ? QFile::remove(folder) : !info.exists() || QDir(folder).removeRecursively();
    return gone ? Status{} : Status(fail(ErrorCode::Io, i18n("Cannot remove the temporary folder %1.", folder)));
}

bool isActive(const QString &runtimeDir)
{
    return !runtimeDir.isEmpty() && QFileInfo::exists(markerFile(runtimeDir));
}

Status markActive(const QString &runtimeDir)
{
    return writeFileAtomic(markerFile(runtimeDir), {});
}

Status checkKept(const VmConfig &config)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    if (runtimeDir && isActive(*runtimeDir)) {
        return fail(ErrorCode::WrongState, i18n("%1 was started without keeping changes. Shut it down first.", config.name));
    }
    return {};
}

QStringList unprotected(const VmConfig &config)
{
    QStringList things;
    for (const DiskConfig &disk : config.disks) {
        if (disk.physical && !disk.readOnly) {
            things.append(i18n("the whole disk %1", disk.file));
        }
    }
    for (const FloppyConfig &floppy : config.floppies) {
        if (!floppy.file.isEmpty() && !floppy.readOnly) {
            things.append(i18n("the floppy disk %1", floppy.file));
        }
    }
    for (const SharedFolderConfig &folder : config.sharedFolders) {
        if (!folder.readOnly) {
            things.append(i18n("the shared folder %1", folder.path));
        }
    }
    return things;
}

QString question(const QString &vmName, const QStringList &things)
{
    return i18n("Not everything that %1 can write is protected. What the guest changes here stays changed:", vmName) + u"\n• "_s + things.join(u"\n• "_s);
}

} // namespace PlasmaVm::Throwaway
