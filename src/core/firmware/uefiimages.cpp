// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "firmware/uefiimages.h"

#include "config/vmstore.h"
#include "util/fileio.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QStandardPaths>
#include <QtEndian>

using namespace Qt::StringLiterals;

namespace PlasmaVm::UefiImages
{

namespace
{

/// Far more than any distribution has.
constexpr qsizetype MaxDescriptions = 500;
constexpr qsizetype MaxPatternLength = 64;

std::optional<DiskFormat> formatOf(const QJsonObject &file)
{
    const QString format = file.value("format"_L1).toString();
    if (format == u"raw"_s) {
        return DiskFormat::Raw;
    }
    if (format == u"qcow2"_s) {
        return DiskFormat::Qcow2;
    }
    return std::nullopt;
}

QStringList strings(const QJsonValue &value)
{
    QStringList list;
    const QJsonArray array = value.toArray();
    for (const auto &entry : array) {
        list.append(entry.toString());
    }
    return list;
}

bool isUsablePath(const QString &path)
{
    return isAbsolutePath(path) && path.size() <= 4096 && !containsControlCharacters(path);
}

bool fits(const UefiImage &image, const QString &machineVersion)
{
    return std::ranges::any_of(image.machines, [&machineVersion](const QString &pattern) {
        return QDir::match(pattern, machineVersion);
    });
}

} // namespace

Result<std::optional<UefiImage>> parseDescription(const QByteArray &json)
{
    if (json.size() > MaxDescriptionBytes) {
        return fail(ErrorCode::InvalidConfig, i18n("The firmware description is too large."));
    }
    const QJsonDocument document = QJsonDocument::fromJson(json);
    if (!document.isObject()) {
        return fail(ErrorCode::InvalidConfig, i18n("The firmware description is not a JSON object."));
    }
    const QJsonObject root = document.object();
    const QJsonObject mapping = root.value("mapping"_L1).toObject();
    // Files from before there was a mode are all split.
    if (!strings(root.value("interface-types"_L1)).contains(u"uefi"_s) || mapping.value("device"_L1).toString() != u"flash"_s
        || mapping.value("mode"_L1).toString(u"split"_s) != u"split"_s) {
        return std::nullopt;
    }

    UefiImage image;
    const QJsonArray targets = root.value("targets"_L1).toArray();
    for (const auto &entry : targets) {
        const QJsonObject target = entry.toObject();
        if (target.value("architecture"_L1).toString() == u"x86_64"_s) {
            const QStringList machines = strings(target.value("machines"_L1));
            for (const QString &pattern : machines) {
                if (!pattern.isEmpty() && pattern.size() <= MaxPatternLength) {
                    image.machines.append(pattern);
                }
            }
        }
    }
    if (image.machines.isEmpty()) {
        return std::nullopt;
    }

    const QStringList features = strings(root.value("features"_L1));
    image.secureBoot = features.contains(u"secure-boot"_s);
    // Secure Boot without keys lets the guest set up its own; that is neither of the two
    // choices a VM has here.
    if (image.secureBoot != features.contains(u"enrolled-keys"_s)) {
        return std::nullopt;
    }

    const QJsonObject code = mapping.value("executable"_L1).toObject();
    const QJsonObject variables = mapping.value("nvram-template"_L1).toObject();
    const std::optional<DiskFormat> codeFormat = formatOf(code);
    const std::optional<DiskFormat> variablesFormat = formatOf(variables);
    image.codeFile = code.value("filename"_L1).toString();
    image.variablesTemplate = variables.value("filename"_L1).toString();
    if (!codeFormat || !variablesFormat || !isUsablePath(image.codeFile) || !isUsablePath(image.variablesTemplate)) {
        return fail(ErrorCode::InvalidConfig, i18n("The firmware description names no usable files."));
    }
    image.codeFormat = *codeFormat;
    image.variablesFormat = *variablesFormat;
    return image;
}

QStringList descriptionFolders()
{
    if (qEnvironmentVariableIsSet("PLASMA_VM_FIRMWARE_DIRS")) {
        return qEnvironmentVariable("PLASMA_VM_FIRMWARE_DIRS").split(u':', Qt::SkipEmptyParts);
    }
    return {
        QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/qemu/firmware"_s,
        u"/etc/qemu/firmware"_s,
        u"/usr/share/qemu/firmware"_s,
    };
}

QList<UefiImage> available(const QStringList &folders)
{
    // As QEMU documents it: the names decide the order over all folders, and a file hides
    // those with the same name in less important folders, also when it is empty.
    QMap<QString, QString> files;
    for (const QString &folder : folders) {
        const QStringList names = QDir(folder).entryList({u"*.json"_s}, QDir::Files, QDir::Name);
        for (const QString &name : names) {
            if (!files.contains(name) && files.size() < MaxDescriptions) {
                files.insert(name, QDir(folder).filePath(name));
            }
        }
    }
    QList<UefiImage> images;
    for (const QString &file : std::as_const(files)) {
        const Result<QByteArray> json = readFileLimited(file, MaxDescriptionBytes);
        if (!json) {
            continue;
        }
        // One damaged file must not hide the others.
        const std::optional<UefiImage> image = parseDescription(*json).value_or(std::nullopt);
        if (image && QFileInfo(image->codeFile).isReadable() && QFileInfo(image->variablesTemplate).isReadable()) {
            images.append(*image);
        }
    }
    return images;
}

Result<qint64> variablesSize(const QString &file, DiskFormat format)
{
    QFile image(file);
    if (!image.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", file, image.errorString()));
    }
    if (format == DiskFormat::Raw) {
        return image.size();
    }
    // The header of a qcow2 image: "QFI\xfb", and the size at byte 24.
    const QByteArray header = image.read(32);
    if (header.size() < 32 || !header.startsWith("QFI\xfb")) {
        return fail(ErrorCode::InvalidConfig, i18n("%1 is not a qcow2 image.", file));
    }
    const auto size = qFromBigEndian<quint64>(header.constData() + 24);
    if (size > static_cast<quint64>(Limits::MaxVariablesBytes)) {
        return fail(ErrorCode::InvalidConfig, i18n("%1 is too large for a UEFI variable store.", file));
    }
    return static_cast<qint64>(size);
}

std::optional<UefiImage> choose(const QList<UefiImage> &images, const QString &machineVersion, bool secureBoot)
{
    for (const UefiImage &image : images) {
        if (image.secureBoot == secureBoot && fits(image, machineVersion)) {
            return image;
        }
    }
    return std::nullopt;
}

Result<UefiImage> forVm(const VmConfig &config, const QList<UefiImage> &images)
{
    if (!config.uefi) {
        return fail(ErrorCode::WrongState, i18n("%1 has no UEFI firmware.", config.name));
    }
    for (const UefiImage &image : images) {
        if (image.secureBoot != config.uefi->secureBoot || !fits(image, config.machine.version)) {
            continue;
        }
        // The size decides whether the code can use the store; its format does not matter.
        const Result<qint64> size = variablesSize(image.variablesTemplate, image.variablesFormat);
        if (size && *size == config.uefi->sizeBytes) {
            return image;
        }
    }
    return fail(ErrorCode::NotFound,
                config.uefi->secureBoot ? i18n("No UEFI image with Secure Boot that fits this virtual machine is installed.")
                                        : i18n("No UEFI image that fits this virtual machine is installed."));
}

Result<QString> makeVariables(VmConfig &config, const QString &folder, const QList<UefiImage> &images)
{
    if (!config.uefi) {
        return fail(ErrorCode::WrongState, i18n("%1 has no UEFI firmware.", config.name));
    }
    const std::optional<UefiImage> image = choose(images, config.machine.version, config.uefi->secureBoot);
    if (!image) {
        return fail(ErrorCode::NotFound,
                    config.uefi->secureBoot ? i18n("No UEFI image with Secure Boot is installed.") : i18n("No UEFI image is installed."),
                    {i18n("Install the UEFI firmware for virtual machines (OVMF, edk2).")});
    }
    const Result<qint64> size = variablesSize(image->variablesTemplate, image->variablesFormat);
    if (!size) {
        return fail(size.error());
    }
    const Result<QByteArray> content = readFileLimited(image->variablesTemplate, 2 * Limits::MaxVariablesBytes);
    if (!content) {
        return fail(content.error());
    }

    const QString path = VmStore::resolvePath(folder, config.uefi->variables);
    if (!QDir().mkpath(QFileInfo(path).path())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", QFileInfo(path).path()));
    }
    QString backup;
    if (QFileInfo::exists(path)) {
        for (int number = 1; backup.isEmpty() || QFileInfo::exists(backup); ++number) {
            backup = path + u".%1.bak"_s.arg(number);
        }
        if (!QFile::rename(path, backup)) {
            return fail(ErrorCode::Io, i18n("Cannot rename %1.", path));
        }
    }
    const Status written = writeFileAtomic(path, *content);
    if (!written || !QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        if (!backup.isEmpty()) {
            QFile::remove(path);
            QFile::rename(backup, path);
        }
        return written ? fail(ErrorCode::Io, i18n("Cannot write %1.", path)) : fail(written.error());
    }
    config.uefi->format = image->variablesFormat;
    config.uefi->sizeBytes = *size;
    return backup;
}

} // namespace PlasmaVm::UefiImages
