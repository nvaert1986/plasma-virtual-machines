// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/imageuse.h"

#include "config/vmstore.h"
#include "manage/sharedimages.h"
#include "qemu/qemuimg.h"
#include "snapshot/snapshots.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::ImageUse
{

namespace
{

constexpr qint64 HeadBytes = 512;
constexpr qint64 MaxMarksBytes = 4096;

QString marksFile()
{
    return QDir(Paths::configDir()).filePath(u"marks.json"_s);
}

/// A number of the header at @p offset, or 0 when the file ends before it.
template<typename T>
T bigEndian(const QByteArray &head, qsizetype offset)
{
    return head.size() < offset + static_cast<qsizetype>(sizeof(T)) ? T{} : qFromBigEndian<T>(head.constData() + offset);
}
template<typename T>
T littleEndian(const QByteArray &head, qsizetype offset)
{
    return head.size() < offset + static_cast<qsizetype>(sizeof(T)) ? T{} : qFromLittleEndian<T>(head.constData() + offset);
}

std::unexpected<Error> inOtherFiles()
{
    return fail(ErrorCode::Usage, i18n("The content of this image is in other files. Those are not opened to show its properties."));
}

/// The snapshots have a name of the application inside the images, and the name of the user in the folder of the VM.
QHash<QString, QString> namesOfSnapshots(const QList<User> &users)
{
    QHash<QString, QString> names;
    for (const User &user : users) {
        if (user.asBase) {
            continue;
        }
        if (const Result<SnapshotIndex> index = Snapshots::list(user.folder)) {
            for (const Snapshot &snapshot : index->snapshots) {
                names.insert(Snapshots::tagOf(snapshot.id), snapshot.name);
            }
        }
    }
    return names;
}

} // namespace

QList<Image> all(const QList<KnownVm> &vms)
{
    QList<Image> images;
    QHash<QString, qsizetype> places;
    for (const KnownVm &vm : vms) {
        if (!vm.config) {
            continue;
        }
        const VmConfig &config = *vm.config;
        QStringList disks;
        QHash<QString, QString> paths;
        for (const DiskConfig &disk : config.disks) {
            if (!disk.physical) {
                const QString path = QDir::cleanPath(VmStore::resolvePath(vm.folder, disk.file));
                disks.append(QFileInfo(path).canonicalFilePath());
                paths.insert(disks.constLast(), path);
            }
        }
        const QStringList files = SharedImages::neededFiles(vm.folder, config);
        for (const QString &file : files) {
            const qsizetype place = places.value(file, images.size());
            if (place == images.size()) {
                places.insert(file, place);
                images.append({.file = file, .users = {}});
            }
            if (const QString path = paths.value(file, file); path != file && !images.at(place).otherPaths.contains(path)) {
                images[place].otherPaths.append(path);
            }
            images[place].users.append({config.uuid, config.name, vm.folder, !disks.contains(file)});
        }
    }
    return images;
}

QList<User> usersOf(const QString &file, const QList<KnownVm> &vms)
{
    const QString real = QFileInfo(file).canonicalFilePath();
    const QList<Image> images = all(vms);
    const auto found = std::ranges::find(images, real, &Image::file);
    return real.isEmpty() || found == images.cend() ? QList<User>() : found->users;
}

Result<QString> formatOf(const QByteArray &head, const QByteArray &tail)
{
    if (head.startsWith("QFI\xfb")) {
        constexpr quint64 HasDataFile = 4;
        if (bigEndian<quint32>(head, 4) >= 3 && (bigEndian<quint64>(head, 72) & HasDataFile) != 0) {
            return inOtherFiles();
        }
        return u"qcow2"_s;
    }
    if (head.startsWith("# Disk Desc") || (head.startsWith("KDMV") && littleEndian<quint64>(head, 12) == 0)) {
        return inOtherFiles();
    }
    if (head.startsWith("KDMV")) {
        return u"vmdk"_s;
    }
    if (head.startsWith("vhdxfile")) {
        return u"vhdx"_s;
    }
    if (littleEndian<quint32>(head, 64) == 0xbeda107fU) {
        return u"vdi"_s;
    }
    if (head.startsWith("LUKS\xba\xbe")) {
        return u"luks"_s;
    }
    if (head.startsWith("conectix") || tail.startsWith("conectix")) {
        return u"vpc"_s;
    }
    return u"raw"_s;
}

Result<Properties> properties(const QString &file, const QList<User> &users)
{
    const QFileInfo entry(file);
    // Opening a pipe would wait for ever.
    if (!isAbsolutePath(file) || !entry.isFile()) {
        return fail(ErrorCode::NotFound, i18n("The file does not exist or cannot be read."));
    }
    QFile image(file);
    if (!image.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("The file does not exist or cannot be read."));
    }
    const QByteArray head = image.read(HeadBytes);
    const QByteArray tail = image.seek(std::max<qint64>(0, image.size() - HeadBytes)) ? image.read(HeadBytes) : QByteArray();
    image.close();
    const Result<QString> format = formatOf(head, tail);
    if (!format) {
        return fail(format.error());
    }

    // With the name of the format QEMU does not try others.
    const Result<ImageInfo> info = QemuImg::info(Paths::qemuImgBinary(), file, *format);
    if (!info) {
        return fail(info.error());
    }
    Properties properties;
    properties.format = info->format;
    properties.actualSizeBytes = info->actualSizeBytes;
    properties.encrypted = info->encrypted;
    if (*format == "luks"_L1) {
        // The size in the header is that of the image inside.
        properties.encrypted = true;
    } else {
        properties.virtualSizeBytes = info->virtualSizeBytes;
    }
    properties.backingFile = info->backingFile;
    const QHash<QString, QString> names = namesOfSnapshots(users);
    for (const ImageInfo::Snapshot &snapshot : info->snapshots) {
        properties.snapshots.append({names.value(snapshot.tag, snapshot.tag), snapshot.created});
    }
    return properties;
}

bool marksAreShown()
{
    const Result<QByteArray> data = readFileLimited(marksFile(), MaxMarksBytes);
    return !data || QJsonDocument::fromJson(*data).object().value("shown"_L1).toBool(true);
}

Status showMarks(bool shown)
{
    if (!QDir().mkpath(Paths::configDir())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1. Check that the location exists and is writable.", Paths::configDir()));
    }
    return writeFileAtomic(marksFile(), QJsonDocument(QJsonObject{{u"version"_s, 1}, {u"shown"_s, shown}}).toJson());
}

} // namespace PlasmaVm::ImageUse
