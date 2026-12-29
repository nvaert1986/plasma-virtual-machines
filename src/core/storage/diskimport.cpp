// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "storage/diskimport.h"

#include "util/process.h"

#include "util/fileio.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStorageInfo>

using namespace Qt::StringLiterals;

namespace PlasmaVm::DiskImport
{

namespace
{

constexpr qint64 VhdFooterSize = 512;
constexpr qsizetype MaxProgressBuffer = 4096;

/// A fixed-size VHD is the plain disk content followed by a footer. QEMU looks for the
/// marker at the start of the file only and takes such an image for a raw one.
bool hasVhdFooter(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() < VhdFooterSize || !file.seek(file.size() - VhdFooterSize)) {
        return false;
    }
    return file.read(8) == QByteArrayView("conectix");
}

} // namespace

QStringList supportedFormats()
{
    return {u"vdi"_s, u"vmdk"_s, u"vpc"_s, u"vhdx"_s, u"qcow2"_s, u"raw"_s};
}

QString formatLabel(const QString &format)
{
    if (format == u"vdi"_s) {
        return i18nc("disk image format", "VDI (VirtualBox)");
    }
    if (format == u"vmdk"_s) {
        return i18nc("disk image format", "VMDK (VMware)");
    }
    if (format == u"vpc"_s) {
        return i18nc("disk image format", "VHD (Hyper-V, Virtual PC)");
    }
    if (format == u"vhdx"_s) {
        return i18nc("disk image format", "VHDX (Hyper-V)");
    }
    if (format == u"qcow2"_s) {
        return i18nc("disk image format", "qcow2 (QEMU)");
    }
    if (format == u"raw"_s) {
        return i18nc("disk image format", "raw disk content");
    }
    return format;
}

Status checkReferences(const ImageInfo &info, const QString &absolutePath)
{
    if (info.hasBackingFile) {
        return fail(
            ErrorCode::Usage,
            i18n("%1 holds only the differences to another image and cannot be imported on its own.", absolutePath),
            {i18n("It refers to: %1", info.otherFiles.join(u", "_s)), i18n("Merge its snapshots in the program that made it, then import the result.")});
    }
    const QString folder = QFileInfo(absolutePath).canonicalPath();
    for (const QString &other : info.otherFiles) {
        // Parts of a split image lie next to it. Anything else could be any file of the
        // user, placed there by whoever prepared the image.
        const QFileInfo part(QDir(folder).absoluteFilePath(other));
        if (!part.isFile() || part.isSymLink() || part.canonicalPath() != folder) {
            return fail(ErrorCode::Usage,
                        i18n("%1 takes content from a file outside its own folder and is not imported.", absolutePath),
                        {i18n("It refers to: %1", other)});
        }
    }
    return {};
}

Result<ImageInfo> inspect(const QString &qemuImg, const QString &absolutePath)
{
    Result<ImageInfo> info = QemuImg::info(qemuImg, absolutePath);
    if (info && info->format == u"raw"_s && hasVhdFooter(absolutePath)) {
        info = QemuImg::info(qemuImg, absolutePath, u"vpc"_s);
    }
    if (!info) {
        return info;
    }
    if (!supportedFormats().contains(info->format)) {
        return fail(ErrorCode::Usage, i18n("%1 is a %2 image, which cannot be imported.", absolutePath, info->format));
    }
    if (const Status references = checkReferences(*info, absolutePath); !references) {
        return fail(references.error());
    }
    return info;
}

std::optional<int> parseProgress(const QByteArray &output)
{
    static const QRegularExpression expression(u"\\(\\s*([0-9]{1,3})\\.[0-9]{2}/100%\\)"_s);
    std::optional<int> percent;
    auto matches = expression.globalMatch(QString::fromLatin1(output));
    while (matches.hasNext()) {
        percent = std::min(matches.next().captured(1).toInt(), 100);
    }
    return percent;
}

std::optional<qint64> freeSpace(const QString &folder)
{
    QString existing = QDir::cleanPath(folder);
    while (!QFileInfo::exists(existing) && existing != u"/"_s && !existing.isEmpty()) {
        existing = QFileInfo(existing).path();
    }
    const QStorageInfo storage(existing);
    if (!storage.isValid() || !storage.isReady()) {
        return std::nullopt;
    }
    return storage.bytesAvailable();
}

Status
convert(const QString &qemuImg, const QString &source, const QString &format, const QString &destination, const TaskControl &control, const QString &newFormat)
{
    if (!supportedFormats().contains(format)) {
        return fail(ErrorCode::Usage, i18n("Images of the format \"%1\" cannot be imported.", format));
    }
    if (!isAbsolutePath(source) || !isAbsolutePath(destination)) {
        return fail(ErrorCode::Failure, i18n("Internal error: image path is not absolute."));
    }
    if (QFileInfo::exists(destination)) {
        return fail(ErrorCode::WrongState, i18n("%1 already exists.", destination));
    }
    // The references are checked again here: the file may have changed since the user chose it.
    const Result<ImageInfo> info = QemuImg::info(qemuImg, source, format);
    if (!info) {
        return fail(info.error());
    }
    if (const Status references = checkReferences(*info, source); !references) {
        return references;
    }
    const std::optional<qint64> available = freeSpace(QFileInfo(destination).path());
    if (available && *available < info->actualSizeBytes) {
        return fail(ErrorCode::Io,
                    i18n("There is not enough free space to import %1. It needs about %2 MiB and %3 MiB are free.",
                         source,
                         info->actualSizeBytes / 1048576,
                         *available / 1048576));
    }
    return flatten(qemuImg, source, format, destination, control, newFormat);
}

namespace
{

struct Finished {
    int exitCode = 0;
    QStringList messages;
};

/// Runs qemu-img with `-p`, until it ends or the user cancels.
Result<Finished> runWithProgress(const QString &qemuImg, const QStringList &arguments, const TaskControl &control, const QList<int> &descriptors)
{
    QProcess process;
    passDescriptors(process, descriptors);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(u"LC_ALL"_s, u"C"_s);
    process.setProcessEnvironment(environment);
    process.setProgram(qemuImg);
    process.setArguments(arguments);
    process.setStandardInputFile(QProcess::nullDevice());
    process.start();
    if (!process.waitForStarted(10000)) {
        return fail(ErrorCode::Io, i18n("Cannot run %1: %2", qemuImg, process.errorString()));
    }
    QByteArray recent;
    int reported = -1;
    const auto readProgress = [&] {
        recent.append(process.readAllStandardOutput());
        recent = recent.right(MaxProgressBuffer);
        if (const std::optional<int> percent = parseProgress(recent); percent && *percent != reported) {
            reported = *percent;
            control.report(reported);
        }
    };
    while (process.state() != QProcess::NotRunning) {
        process.waitForFinished(200);
        readProgress();
        if (control.isCancelled()) {
            process.kill();
            process.waitForFinished(5000);
            return fail(ErrorCode::Cancelled, i18n("Copying the image was cancelled."));
        }
    }
    readProgress();
    const QString text = QString::fromLocal8Bit(process.readAllStandardError().right(MaxProgressBuffer)).trimmed();
    return Finished{process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1, text.isEmpty() ? QStringList{} : text.split(u'\n')};
}

} // namespace

Status
flatten(const QString &qemuImg, const QString &source, const QString &format, const QString &destination, const TaskControl &control, const QString &newFormat)
{
    if (!isAbsolutePath(source) || !isAbsolutePath(destination)) {
        return fail(ErrorCode::Failure, i18n("Internal error: image path is not absolute."));
    }
    if (QFileInfo::exists(destination)) {
        return fail(ErrorCode::WrongState, i18n("%1 already exists.", destination));
    }
    const QString partial = destination + u".part"_s;
    QFile::remove(partial);
    auto removePartial = qScopeGuard([&partial] {
        QFile::remove(partial);
    });
    if (format == QemuImg::EncryptedFormat && newFormat != format) {
        return fail(ErrorCode::Failure, i18n("Internal error: the content of an encrypted disk would be readable."));
    }
    const Result<QemuImg::ImageArguments> from = QemuImg::argumentsFor(source, format);
    if (!from) {
        return fail(from.error());
    }
    QStringList arguments = QStringList{u"convert"_s, u"-p"_s} + from->options;
    QList<int> descriptors = from->descriptors();
    QemuImg::ImageArguments into{{}, partial, nullptr};
    if (newFormat == QemuImg::EncryptedFormat) {
        // The container has to be there before something can be written in it.
        const Result<ImageInfo> info = QemuImg::info(qemuImg, source, format);
        if (!info) {
            return fail(info.error());
        }
        if (const Status made = QemuImg::createEncrypted(qemuImg, partial, info->virtualSizeBytes); !made) {
            return made;
        }
        Result<QemuImg::ImageArguments> encrypted = QemuImg::argumentsFor(partial, newFormat);
        if (!encrypted) {
            return fail(encrypted.error());
        }
        into = *encrypted;
        arguments << u"-n"_s << u"--target-is-zero"_s;
        if (from->key) {
            // Both have the same password, and one description of it is enough.
            arguments << u"--target-image-opts"_s;
        } else {
            arguments << into.options.first(2) << u"--target-image-opts"_s;
            descriptors += into.descriptors();
        }
    } else {
        arguments << u"-O"_s << newFormat;
    }
    const Result<Finished> done = runWithProgress(qemuImg, arguments + QStringList{from->image, into.image}, control, descriptors);
    if (!done) {
        return fail(done.error());
    }
    if (done->exitCode != 0) {
        return fail(QemuImg::errorOf(i18n("Cannot copy the image %1.", source), done->messages.join(u'\n').toLocal8Bit()));
    }
    if (!QFile::rename(partial, destination)) {
        return fail(ErrorCode::Io, i18n("Cannot create the image %1.", destination));
    }
    removePartial.dismiss();
    return {};
}

Status
compare(const QString &qemuImg, const QString &one, const QString &oneFormat, const QString &other, const QString &otherFormat, const TaskControl &control)
{
    if (!isAbsolutePath(one) || !isAbsolutePath(other)) {
        return fail(ErrorCode::Failure, i18n("Internal error: image path is not absolute."));
    }
    if ((oneFormat == QemuImg::EncryptedFormat) != (otherFormat == QemuImg::EncryptedFormat)) {
        return fail(ErrorCode::Failure, i18n("Internal error: an encrypted image can only be compared with another one."));
    }
    const Result<QemuImg::ImageArguments> first = QemuImg::argumentsFor(one, oneFormat);
    const Result<QemuImg::ImageArguments> second = QemuImg::argumentsFor(other, otherFormat);
    if (!first || !second) {
        return fail(first ? second.error() : first.error());
    }
    const QStringList secondFormat = first->key ? QStringList() : QStringList{u"-F"_s, otherFormat};
    const Result<Finished> done = runWithProgress(qemuImg,
                                                  QStringList{u"compare"_s, u"-p"_s} + first->options + secondFormat + QStringList{first->image, second->image},
                                                  control,
                                                  first->descriptors());
    if (!done) {
        return fail(done.error());
    }
    if (done->exitCode != 0) {
        return fail(ErrorCode::Failure, i18n("The copy is not the same as the image %1. The drive may be failing.", one), done->messages);
    }
    return {};
}

} // namespace PlasmaVm::DiskImport
