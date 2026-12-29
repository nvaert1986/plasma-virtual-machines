// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/sharedimages.h"

#include "config/jsonreader.h"
#include "config/vmstore.h"
#include "manage/vmmanager.h"
#include "qemu/qemuimg.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStorageInfo>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::SharedImages
{

namespace
{

constexpr int MaxDepth = 64;
constexpr qint64 MaxListBytes = 1024LL * 1024;

struct Walk {
    QList<Part> parts;
    QString missing;
    /// It goes on, but it is not known where.
    bool failed = false;

    [[nodiscard]] QStringList files() const
    {
        QStringList files;
        for (const Part &part : parts) {
            files.append(part.file);
        }
        return files;
    }
};

Walk walk(QString image, QString format)
{
    Walk result;
    for (int depth = 0; depth < MaxDepth; ++depth) {
        const QString file = QFileInfo(image).canonicalFilePath();
        if (file.isEmpty()) {
            result.missing = std::move(image);
            break;
        }
        if (std::ranges::contains(result.parts, file, &Part::file)) {
            break;
        }
        result.parts.append({file, format});
        if (format == "raw"_L1 || format == QemuImg::EncryptedFormat) {
            // An encrypted image never builds on another one.
            break;
        }
        if (format.isEmpty()) {
            // Images of this application always name the format of what they build on.
            result.failed = true;
            break;
        }
        const Result<ImageInfo> info = QemuImg::info(Paths::qemuImgBinary(), image, format);
        if (!info) {
            result.failed = true;
            break;
        }
        if (!info->hasBackingFile || !isAbsolutePath(info->backingFile)) {
            break;
        }
        image = info->backingFile;
        format = info->backingFormat;
    }
    return result;
}

/// Without the disks themselves: those that another VM merely refers to can be moved to it.
struct Bases {
    QStringList files;
    /// There are more that cannot be read now, or that are not there.
    bool unknown = false;
};
Bases builtOn(const QString &vmFolder, const VmConfig &config)
{
    Bases bases;
    for (const DiskConfig &disk : config.disks) {
        if (!disk.physical) {
            const Walk found = walk(VmStore::resolvePath(vmFolder, disk.file), QemuImg::formatOf(disk));
            bases.files += found.files().mid(1);
            bases.unknown = bases.unknown || found.failed || (!found.missing.isEmpty() && !found.parts.isEmpty());
        }
    }
    return bases;
}

QList<Clone> load(const QString &vmFolder)
{
    const Result<QByteArray> data = readFileLimited(listFile(vmFolder), MaxListBytes);
    return data ? fromJson(*data).value_or(QList<Clone>()) : QList<Clone>();
}

/// Its folder is gone from a drive that is there.
bool isDeleted(const Clone &clone)
{
    const QString parent = QFileInfo(clone.folder).path();
    return !QFileInfo::exists(clone.folder) && QFileInfo::exists(parent) && !clone.volume.isEmpty() && volumeOf(parent) == clone.volume;
}

/// The folders of the VMs that have the images a clone builds on, as far as they have a list.
QStringList originalsOf(const QString &cloneFolder, const QStringList &bases)
{
    // Images are in the folder of a VM or in one of its folders.
    constexpr int Levels = 3;
    const QString own = QFileInfo(cloneFolder).canonicalFilePath();
    QStringList originals;
    for (const QString &file : bases) {
        QString folder = QFileInfo(file).path();
        for (int level = 0; level < Levels; ++level) {
            if (folder != own && !originals.contains(folder) && QFileInfo::exists(listFile(folder))) {
                originals.append(folder);
            }
            folder = QFileInfo(folder).path();
        }
    }
    return originals;
}

} // namespace

QString volumeOf(const QString &folder)
{
    const QStorageInfo storage(folder);
    const QString device = QString::fromLocal8Bit(storage.device());
    const QString subvolume = QString::fromLocal8Bit(storage.subvolume());
    if (device.startsWith("/dev/"_L1)) {
        // The name of a drive can be another one the next time.
        const QString real = QFileInfo(device).canonicalFilePath();
        const QFileInfoList links = QDir(u"/dev/disk/by-uuid"_s).entryInfoList(QDir::Files | QDir::System);
        for (const QFileInfo &link : links) {
            if (link.canonicalFilePath() == real) {
                return u"uuid:"_s + link.fileName() + subvolume;
            }
        }
    }
    return device + subvolume;
}

QString listFile(const QString &vmFolder)
{
    return QDir(vmFolder).filePath(u"clones.json"_s);
}

QByteArray toJson(const QList<Clone> &clones)
{
    QJsonArray entries;
    for (const Clone &clone : clones) {
        entries.append(QJsonObject{{u"uuid"_s, clone.uuid.toString(QUuid::WithoutBraces)},
                                   {u"name"_s, clone.name},
                                   {u"folder"_s, clone.folder},
                                   {u"volume"_s, clone.volume}});
    }
    return QJsonDocument(QJsonObject{{u"version"_s, 1}, {u"clones"_s, entries}}).toJson();
}

Result<QList<Clone>> fromJson(const QByteArray &data)
{
    const QJsonDocument document = QJsonDocument::fromJson(data);
    QList<ConfigIssue> issues;
    JsonObjectReader root(document.object(), u"$"_s, &issues);
    (void)root.readInteger("version"_L1, 1, 1);
    const QJsonArray entries = root.readArray("clones"_L1, MaxClones).value_or(QJsonArray());
    root.finish();
    QList<Clone> clones;
    for (qsizetype i = 0; i < entries.size(); ++i) {
        JsonObjectReader reader(entries.at(i).toObject(), u"$.clones[%1]"_s.arg(i), &issues);
        Clone clone;
        clone.uuid = QUuid::fromString(reader.readString("uuid"_L1).value_or(QString()));
        clone.name = reader.readString("name"_L1).value_or(QString());
        clone.folder = reader.readString("folder"_L1).value_or(QString());
        clone.volume = reader.readString("volume"_L1).value_or(QString());
        reader.finish();
        if (clone.uuid.isNull() || !isValidVmName(clone.name) || !isAbsolutePath(clone.folder)) {
            issues.append({u"$.clones[%1]"_s.arg(i), i18n("is not a virtual machine")});
        }
        clones.append(clone);
    }
    if (!issues.isEmpty()) {
        return fail(ErrorCode::InvalidConfig, i18n("The list of clones is not valid."), issueTexts(issues));
    }
    return clones;
}

QList<Part> parts(const QString &image, const QString &format)
{
    return walk(image, format).parts;
}

QStringList chain(const QString &image, const QString &format)
{
    return walk(image, format).files();
}

QString missingPart(const QString &image, const QString &format)
{
    return walk(image, format).missing;
}

QStringList neededFiles(const QString &vmFolder, const VmConfig &config)
{
    QStringList files;
    for (const DiskConfig &disk : config.disks) {
        if (!disk.physical) {
            files += chain(VmStore::resolvePath(vmFolder, disk.file), QemuImg::formatOf(disk));
        }
    }
    files.removeDuplicates();
    return files;
}

QStringList users(const QString &vmFolder, const QStringList &images, const QList<KnownVm> &all)
{
    if (std::ranges::none_of(images, [&vmFolder](const QString &image) {
            return VmStore::mayDelete(vmFolder, image);
        })) {
        return {};
    }
    const QList<Clone> clones = load(vmFolder);
    const auto needs = [&](const QString &folder, const VmConfig &config) {
        const Bases bases = builtOn(folder, config);
        return std::ranges::any_of(bases.files,
                                   [&](const QString &file) {
                                       return images.contains(file) && VmStore::mayDelete(vmFolder, file);
                                   })
            // A clone whose drive does not answer now still needs what it was made from.
            || (bases.unknown && std::ranges::contains(clones, config.uuid, &Clone::uuid));
    };
    QStringList names;
    for (const KnownVm &other : all) {
        if (other.config && QDir::cleanPath(other.folder) != QDir::cleanPath(vmFolder) && needs(other.folder, *other.config)) {
            names.append(other.config->name);
        }
    }
    for (const Clone &clone : clones) {
        const bool known = std::ranges::any_of(all, [&clone](const KnownVm &vm) {
            return vm.config && vm.config->uuid == clone.uuid;
        });
        if (known) {
            continue;
        }
        if (const Result<VmConfig> config = VmStore::load(clone.folder)) {
            // A folder that the application does not look in any more.
            if (config->uuid == clone.uuid && needs(clone.folder, *config)) {
                names.append(config->name);
            }
        } else if (!isDeleted(clone)) {
            // It cannot be read now, or its drive is not connected.
            names.append(clone.name);
        }
    }
    names.removeDuplicates();
    return names;
}

Status checkUnused(const QString &vmFolder, const QStringList &images, const QList<KnownVm> &all)
{
    const QStringList names = users(vmFolder, images, all);
    if (names.isEmpty()) {
        return {};
    }
    return fail(ErrorCode::WrongState,
                i18np("A linked clone needs the disks of this virtual machine: %2",
                      "Linked clones need the disks of this virtual machine: %2",
                      names.size(),
                      names.join(u", "_s)),
                {i18n("Delete the clones first, or make them independent: plasma-vm disk compact <clone>")});
}

Status remember(const QString &vmFolder, const Clone &clone)
{
    QList<Clone> clones = load(vmFolder);
    // Those that were deleted make place.
    clones.removeIf(&isDeleted);
    if (clones.size() >= MaxClones) {
        return fail(ErrorCode::WrongState, i18n("This virtual machine has %1 clones already, which is the most.", MaxClones));
    }
    Clone added = clone;
    added.volume = volumeOf(QFileInfo(clone.folder).path());
    clones.append(std::move(added));
    return writeFileAtomic(listFile(vmFolder), toJson(clones));
}

Status announce(const QString &cloneFolder, const VmConfig &config, const QUuid &knownAs, const Clone &as)
{
    const Bases bases = builtOn(cloneFolder, config);
    if (bases.unknown) {
        return fail(ErrorCode::WrongState,
                    i18n("%1 is a linked clone, and the disks of the original cannot be read now. Connect the drive of the original first.", config.name));
    }
    const QStringList originals = originalsOf(cloneFolder, bases.files);
    for (const QString &original : originals) {
        const Result<FolderLock> lock = FolderLock::acquire(original, 10000);
        if (!lock) {
            return fail(lock.error());
        }
        if (std::ranges::contains(load(original), knownAs, &Clone::uuid)) {
            if (const Status added = remember(original, as); !added) {
                return added;
            }
        }
    }
    return {};
}

QStringList originals(const QString &cloneFolder, const VmConfig &config)
{
    return originalsOf(cloneFolder, builtOn(cloneFolder, config).files);
}

void withdraw(const QStringList &originals, const QUuid &uuid, const QString &oldFolder)
{
    for (const QString &original : originals) {
        const Result<FolderLock> lock = FolderLock::acquire(original, 10000);
        if (!lock) {
            continue;
        }
        QList<Clone> clones = load(original);
        const qsizetype gone = clones.removeIf([&](const Clone &clone) {
            return clone.uuid == uuid && clone.folder == oldFolder;
        });
        if (gone > 0) {
            (void)writeFileAtomic(listFile(original), toJson(clones));
        }
    }
}

void removeImage(const QString &vmFolder, const QString &image, const QString &format, const VmConfig &remaining, const QList<KnownVm> &all)
{
    QStringList needed = neededFiles(vmFolder, remaining);
    needed += VmManager::imagesOfOthers(vmFolder, all);
    // From the top: when one has to stay, so does all that it builds on.
    const QStringList files = chain(image, format);
    for (const QString &file : files) {
        if (needed.contains(file) || !VmStore::mayDelete(vmFolder, file) || !users(vmFolder, {file}, all).isEmpty()) {
            return;
        }
        QFile::remove(file);
    }
}

} // namespace PlasmaVm::SharedImages
