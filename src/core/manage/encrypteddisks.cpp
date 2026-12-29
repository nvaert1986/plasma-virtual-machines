// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/encrypteddisks.h"

#include "browse/browsing.h"
#include "config/vmstore.h"
#include "manage/vmmanager.h"
#include "qemu/qemuimg.h"
#include "snapshot/snapshots.h"
#include "storage/diskkey.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <functional>
#include <sys/stat.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::EncryptedDisks
{

namespace
{

/// Those of the VM as it is now.
QStringList imagesOf(const QString &vmFolder, const VmConfig &config)
{
    QStringList images;
    for (const DiskConfig &disk : config.disks) {
        if (disk.encrypted) {
            images.append(VmStore::resolvePath(vmFolder, disk.file));
        }
    }
    return images;
}

Status openImage(const QString &absolutePath)
{
    const Result<ImageInfo> info = QemuImg::info(Paths::qemuImgBinary(), absolutePath, QString(QemuImg::EncryptedFormat));
    if (!info) {
        return fail(info.error());
    }
    if (!info->otherFiles.isEmpty()) {
        return fail(ErrorCode::WrongState,
                    i18n("The encrypted disk %1 takes content from another file and is not opened.", absolutePath),
                    {i18n("It refers to: %1", info->otherFiles.join(u", "_s))});
    }
    return {};
}

/// Opens @p images with one password. After the first of them it is known to be the right one, and @p kept
/// are the images that only a snapshot still needs.
Status openAll(const QStringList &images, const QStringList &kept, const VmConfig &config)
{
    if (images.isEmpty()) {
        return {};
    }
    DiskKey::forgetOthers(config.uuid);
    bool again = false;
    while (true) {
        std::function<void()> accepted;
        if (!DiskKey::current()) {
            const DiskKey::Asker &asker = DiskKey::asker();
            if (!asker) {
                return fail(DiskKey::needed().error());
            }
            const Result<DiskKey::Answer> answer = asker(DiskKey::Question{config.uuid, config.name, again});
            if (!answer) {
                return fail(answer.error());
            }
            DiskKey::keep(config.uuid, answer->password);
            accepted = answer->accepted;
        }
        Status opened;
        QString refused;
        for (const QString &image : images) {
            opened = openImage(image);
            if (!opened) {
                refused = image;
                break;
            }
        }
        if (opened) {
            if (accepted) {
                accepted();
            }
            return {};
        }
        if (opened.error().code != ErrorCode::Password) {
            return opened;
        }
        const bool canAskAgain = DiskKey::isKept() && DiskKey::asker();
        DiskKey::forget();
        if (refused != images.constFirst()) {
            return fail(ErrorCode::WrongState,
                        i18n("The encrypted disk %1 has another password than %2. All encrypted disks of a virtual machine need the same one.",
                             refused,
                             images.constFirst()));
        }
        if (!canAskAgain) {
            return kept.contains(refused)
                ? fail(ErrorCode::Password,
                       i18n("A snapshot still needs the encrypted disk %1, and this is not its password. Use the same one, or delete the snapshot.", refused))
                : opened;
        }
        again = true;
    }
}

} // namespace

Status checkImage(const QString &absolutePath, const VmConfig &config)
{
    return openAll({absolutePath}, {}, config);
}

Status check(const QString &vmFolder, const VmConfig &config)
{
    return openAll(imagesOf(vmFolder, config), {}, config);
}

Status checkForNew(const QString &vmFolder, const VmConfig &config, const QStringList &added)
{
    const Result<QStringList> kept = Snapshots::encryptedImages(vmFolder);
    if (!kept) {
        return fail(kept.error());
    }
    QStringList images = imagesOf(vmFolder, config);
    for (const QString &image : *kept) {
        // One on a drive that is not connected cannot be asked.
        if (!images.contains(image) && QFile::exists(image)) {
            images.append(image);
        }
    }
    return openAll(images + added, *kept, config);
}

Status open(const QString &absolutePath)
{
    return openImage(absolutePath);
}

Result<QStringList> changePassword(const KnownVm &vm, const QString &password)
{
    if (const Status usable = DiskKey::checkNew(password); !usable) {
        return fail(usable.error());
    }
    const Result<FolderLock> lock = FolderLock::acquire(vm.folder, 10000);
    if (!lock) {
        return fail(lock.error());
    }
    Result<VmConfig> config = VmStore::load(vm.folder);
    if (!config) {
        return fail(config.error());
    }
    if (VmManager::isRunningFromFolder(KnownVm{vm.folder, *config, {}})) {
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", config->name));
    }
    if (const Status room = Browsing::makeRoom(KnownVm{vm.folder, *config, {}}); !room) {
        return fail(room.error());
    }
    QStringList images = imagesOf(vm.folder, *config);
    const Result<QStringList> kept = Snapshots::encryptedImages(vm.folder);
    if (!kept) {
        return fail(kept.error());
    }
    images += *kept;
    images.removeDuplicates();
    if (images.isEmpty()) {
        return fail(ErrorCode::WrongState, i18n("%1 has no encrypted disk.", config->name));
    }
    // One image that is left out would never fit the others again.
    const Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    QStringList others = VmManager::imagesOfOthers(vm.folder, inventory->discovery.vms);
    for (const KnownVm &other : inventory->discovery.vms) {
        if (QDir::cleanPath(other.folder) == QDir::cleanPath(vm.folder)) {
            continue;
        }
        // An image can have moved here from a VM whose snapshots still need it.
        const Result<QStringList> ofSnapshots = Snapshots::encryptedImages(other.folder);
        if (!ofSnapshots) {
            return fail(ofSnapshots.error());
        }
        for (const QString &image : *ofSnapshots) {
            others.append(QFileInfo(image).canonicalFilePath());
        }
    }
    for (const QString &image : std::as_const(images)) {
        if (!QFile::exists(image)) {
            return fail(ErrorCode::NotFound, i18n("The encrypted disk %1 is not there. Connect its drive first, or delete the snapshots that need it.", image));
        }
        if (others.contains(QFileInfo(image).canonicalFilePath())) {
            return fail(ErrorCode::WrongState, i18n("Another virtual machine uses the image %1 too.", image));
        }
    }
    if (const Status opens = openAll(images, *kept, *config); !opens) {
        return fail(opens.error());
    }

    const Result<QByteArray> present = DiskKey::needed();
    if (!present) {
        return fail(present.error());
    }
    const QString program = Paths::qemuImgBinary();
    struct Change {
        QString image;
        /// The places of every password up to now, also of one that an interrupted change left behind.
        QList<int> before;
        int place = 0;
    };
    QList<Change> changes;
    bool isClean = true;
    for (const QString &image : std::as_const(images)) {
        const Result<QemuImg::PasswordPlaces> places = QemuImg::passwordPlaces(program, image);
        if (!places) {
            return fail(places.error());
        }
        if (places->unused.isEmpty()) {
            return fail(ErrorCode::WrongState, i18n("%1 has no room for another password.", image));
        }
        isClean = isClean && places->used.size() == 1;
        changes.append({image, places->used, places->unused.constFirst()});
    }
    const DiskKey::Scope scope(password);
    const QByteArray next = DiskKey::current().value_or(QByteArray());
    if (next == *present && isClean) {
        return fail(ErrorCode::Usage, i18n("The new password is the same as the present one."));
    }
    if (const Status saved = VmStore::saveLocked(vm.folder, *config); !saved) {
        return fail(saved.error());
    }
    for (qsizetype i = 0; i < changes.size(); ++i) {
        Status added = QemuImg::addPassword(program, changes.at(i).image, *present, next, changes.at(i).place);
        if (added) {
            added = openImage(changes.at(i).image);
        }
        if (!added) {
            // Everything opens with the present one still. The new one may be in this image already.
            for (qsizetype done = i; done >= 0; --done) {
                (void)QemuImg::removePassword(program, changes.at(done).image, *present, changes.at(done).place);
            }
            return fail(added.error());
        }
    }
    QStringList both;
    for (const Change &change : std::as_const(changes)) {
        for (const int place : change.before) {
            if (const Status removed = QemuImg::removePassword(program, change.image, next, place); !removed) {
                both.append(change.image + u": "_s + removed.error().fullText());
            }
        }
    }
    return both;
}

Error oldStillOpens(const QStringList &images)
{
    return Error{ErrorCode::Failure, i18n("The new password opens all disks, but the old one still opens some of them. Set the new password again."), images};
}

qint64 usedBytes(const QString &absolutePath)
{
    struct stat file = {};
    constexpr qint64 BlockBytes = 512;
    return ::stat(QFile::encodeName(absolutePath).constData(), &file) == 0 ? static_cast<qint64>(file.st_blocks) * BlockBytes : 0;
}

} // namespace PlasmaVm::EncryptedDisks
