// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qemu/qemuimg.h"

#include "storage/diskkey.h"
#include "util/fileio.h"
#include "util/process.h"
#include "util/secretfile.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>

#include <cmath>

using namespace Qt::StringLiterals;

namespace PlasmaVm::QemuImg
{

namespace
{

QString lastLine(const QByteArray &text)
{
    const QList<QByteArray> lines = text.trimmed().split('\n');
    return lines.isEmpty() ? QString() : QString::fromLocal8Bit(lines.constLast()).trimmed();
}

/// How long a guess of the password takes on this computer, and opening the image as well.
constexpr int PasswordWorkMs = 1000;
constexpr int PasswordTimeoutMs = 120000;

QString escaped(QString path)
{
    return path.replace(u',', u",,"_s);
}

/// Every option that names a secret names this one.
QStringList secretObject(const QString &id, const SecretFile &file)
{
    return {u"--object"_s, u"secret,id=%1,file=%2"_s.arg(id, file.path())};
}

/// Changes the places for passwords in the header of a LUKS container.
Status amend(const QString &program, const QString &absolutePath, const QByteArray &present, const QByteArray &other, const QString &change)
{
    const Result<std::shared_ptr<SecretFile>> key = SecretFile::create(present);
    const Result<std::shared_ptr<SecretFile>> second = SecretFile::create(other);
    if (!key || !second) {
        return fail(key ? second.error() : key.error());
    }
    const QStringList arguments = QStringList{u"amend"_s} + secretObject(u"key0"_s, **key) + secretObject(u"key1"_s, **second)
        + QStringList{u"-o"_s, change, u"--image-opts"_s, u"driver=luks,key-secret=key0,file.driver=file,file.filename="_s + escaped(absolutePath)};
    const Result<ProcessOutput> output = runProcess(program, arguments, PasswordTimeoutMs, 1024LL * 1024, {(*key)->descriptor(), (*second)->descriptor()});
    if (!output) {
        return fail(output.error());
    }
    if (output->exitCode != 0) {
        return fail(errorOf(i18n("Cannot change the password of %1.", absolutePath), output->standardError));
    }
    return {};
}

/// Runs one command of qemu-img on one image.
Result<ProcessOutput> runOn(const QString &program,
                            const QStringList &command,
                            const QString &absolutePath,
                            const QString &format,
                            const QStringList &after = {},
                            int timeoutMs = 30000)
{
    if (!isAbsolutePath(absolutePath)) {
        return fail(ErrorCode::Failure, i18n("Internal error: image path is not absolute."));
    }
    const Result<ImageArguments> image = argumentsFor(absolutePath, format);
    if (!image) {
        return fail(image.error());
    }
    return runProcess(program, command + image->options + QStringList{image->image} + after, timeoutMs, 1024LL * 1024, image->descriptors());
}

} // namespace

QString formatOf(const DiskConfig &disk)
{
    return disk.encrypted ? QString(EncryptedFormat) : toString(disk.format);
}

QList<int> ImageArguments::descriptors() const
{
    return key ? QList<int>{key->descriptor()} : QList<int>();
}

Result<ImageArguments> argumentsFor(const QString &absolutePath, const QString &format)
{
    if (format != EncryptedFormat) {
        return ImageArguments{format.isEmpty() ? QStringList() : QStringList{u"-f"_s, format}, absolutePath, nullptr};
    }
    const Result<QByteArray> password = DiskKey::needed();
    if (!password) {
        return fail(password.error());
    }
    Result<std::shared_ptr<SecretFile>> key = SecretFile::create(*password);
    if (!key) {
        return fail(key.error());
    }
    return ImageArguments{
        secretObject(u"key0"_s, **key) + QStringList{u"--image-opts"_s},
        u"driver=qcow2,file.driver=luks,file.key-secret=key0,file.file.driver=file,file.file.filename="_s + escaped(absolutePath),
        *key,
    };
}

Error errorOf(const QString &message, const QByteArray &standardError)
{
    if (standardError.contains("Invalid password")) {
        return DiskKey::wrong();
    }
    return Error{ErrorCode::Failure, message, {lastLine(standardError)}};
}

bool isLuks(const QString &program, const QString &absolutePath)
{
    return info(program, absolutePath, u"luks"_s).has_value();
}

Result<PasswordPlaces> passwordPlaces(const QString &program, const QString &absolutePath)
{
    // The header tells this without a password.
    const Result<ProcessOutput> output = runOn(program, {u"info"_s, u"-U"_s, u"--output=json"_s}, absolutePath, u"luks"_s);
    if (!output) {
        return fail(output.error());
    }
    const QJsonObject image = QJsonDocument::fromJson(output->standardOutput).object();
    const QJsonArray entries = image.value("format-specific"_L1).toObject().value("data"_L1).toObject().value("slots"_L1).toArray();
    PasswordPlaces places;
    for (int i = 0; i < entries.size(); ++i) {
        (entries.at(i).toObject().value("active"_L1).toBool() ? places.used : places.unused).append(i);
    }
    if (output->exitCode != 0 || places.used.isEmpty()) {
        return fail(errorOf(i18n("Cannot read which passwords %1 has.", absolutePath), output->standardError));
    }
    return places;
}

Status addPassword(const QString &program, const QString &absolutePath, const QByteArray &present, const QByteArray &added, int place)
{
    return amend(program, absolutePath, present, added, u"state=active,new-secret=key1,keyslot=%1,iter-time=%2"_s.arg(place).arg(PasswordWorkMs));
}

Status removePassword(const QString &program, const QString &absolutePath, const QByteArray &present, int place)
{
    // QEMU refuses to remove the last one, which would make the content unreadable for ever.
    return amend(program, absolutePath, present, present, u"state=inactive,keyslot=%1"_s.arg(place));
}

Status createEncrypted(const QString &program, const QString &absolutePath, qint64 sizeBytes)
{
    if (QFileInfo::exists(absolutePath)) {
        return fail(ErrorCode::WrongState, i18n("%1 already exists.", absolutePath));
    }
    const Result<QByteArray> password = DiskKey::needed();
    if (!password) {
        return fail(password.error());
    }
    // An empty image, which still holds nothing of the guest, becomes the content of the container.
    const QString plain = absolutePath + u".empty"_s;
    QFile::remove(plain);
    const auto removePlain = qScopeGuard([&plain] {
        QFile::remove(plain);
    });
    if (const Status made = createQcow2(program, plain, sizeBytes); !made) {
        return made;
    }
    const Result<std::shared_ptr<SecretFile>> key = SecretFile::create(*password);
    if (!key) {
        return fail(key.error());
    }
    const QStringList arguments = QStringList{u"convert"_s, u"-q"_s, u"-f"_s, u"raw"_s, u"-O"_s, u"luks"_s} + secretObject(u"key0"_s, **key)
        + QStringList{u"-o"_s, u"key-secret=key0,iter-time=%1"_s.arg(PasswordWorkMs), plain, absolutePath};
    const Result<ProcessOutput> output = runProcess(program, arguments, PasswordTimeoutMs, 1024LL * 1024, {(*key)->descriptor()});
    if (!output || output->exitCode != 0) {
        QFile::remove(absolutePath);
        return output ? Status(fail(errorOf(i18n("Cannot create the image %1.", absolutePath), output->standardError))) : Status(fail(output.error()));
    }
    // qemu-img follows the umask, which can let others read.
    QFile::setPermissions(absolutePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return {};
}

Result<ImageInfo> parseInfo(const QByteArray &json)
{
    if (json.size() > MaxInfoBytes) {
        return fail(ErrorCode::Protocol, i18n("qemu-img printed more than expected."));
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(ErrorCode::Protocol, i18n("The output of qemu-img could not be understood."));
    }
    const QJsonObject object = document.object();
    const QJsonValue format = object.value("format"_L1);
    const QJsonValue size = object.value("virtual-size"_L1);
    if (!format.isString() || !size.isDouble()) {
        return fail(ErrorCode::Protocol, i18n("The output of qemu-img could not be understood."));
    }
    const double sizeNumber = size.toDouble();
    constexpr double ExactLimit = 9007199254740992.0;
    if (!std::isfinite(sizeNumber) || sizeNumber < 0 || sizeNumber > ExactLimit || std::floor(sizeNumber) != sizeNumber) {
        return fail(ErrorCode::Protocol, i18n("The output of qemu-img could not be understood."));
    }
    ImageInfo info;
    info.format = format.toString();
    info.virtualSizeBytes = size.toInteger();
    if (info.format.isEmpty() || info.format.size() > 64) {
        return fail(ErrorCode::Protocol, i18n("The output of qemu-img could not be understood."));
    }
    const double actualSize = object.value("actual-size"_L1).toDouble();
    if (std::isfinite(actualSize) && actualSize > 0 && actualSize < ExactLimit) {
        info.actualSizeBytes = static_cast<qint64>(actualSize);
    }
    info.encrypted = object.value("encrypted"_L1).toBool();
    const QJsonArray snapshots = object.value("snapshots"_L1).toArray();
    info.hasSnapshots = !snapshots.isEmpty();
    for (const auto &entry : snapshots) {
        const QJsonObject snapshot = entry.toObject();
        info.snapshots.append({snapshot.value("name"_L1).toString(), QDateTime::fromSecsSinceEpoch(snapshot.value("date-sec"_L1).toInteger())});
    }
    const QString backing = object.value("backing-filename"_L1).toString();
    if (!backing.isEmpty()) {
        info.hasBackingFile = true;
        info.otherFiles.append(backing);
        info.backingFile = object.value("full-backing-filename"_L1).toString(backing);
        info.backingFormat = object.value("backing-filename-format"_L1).toString();
    }
    const QString dataFile = object.value("format-specific"_L1).toObject().value("data"_L1).toObject().value("data-file"_L1).toString();
    if (!dataFile.isEmpty()) {
        info.otherFiles.append(dataFile);
    }
    // Every other file QEMU opened for this image is a child; "file" is the image itself.
    const QJsonArray children = object.value("children"_L1).toArray();
    for (const auto &entry : children) {
        const QJsonObject child = entry.toObject();
        const QString fileName = child.value("info"_L1).toObject().value("filename"_L1).toString();
        if (child.value("name"_L1).toString() != u"file"_s && !info.otherFiles.contains(fileName)) {
            info.otherFiles.append(fileName);
        }
    }
    return info;
}

Result<ImageInfo> info(const QString &program, const QString &absolutePath, const QString &format)
{
    if (!isAbsolutePath(absolutePath)) {
        return fail(ErrorCode::Failure, i18n("Internal error: image path is not absolute."));
    }
    if (!QFileInfo::exists(absolutePath)) {
        return fail(ErrorCode::NotFound, i18n("Image file not found: %1", absolutePath));
    }
    // -U reads the image even while a running VM holds its lock.
    const Result<ProcessOutput> output = runOn(program, {u"info"_s, u"--output=json"_s, u"-U"_s}, absolutePath, format);
    if (!output) {
        return fail(output.error());
    }
    if (output->exitCode != 0) {
        return fail(errorOf(i18n("Cannot read the image %1.", absolutePath), output->standardError));
    }
    return parseInfo(output->standardOutput);
}

Status createQcow2(const QString &program, const QString &absolutePath, qint64 sizeBytes)
{
    if (!isAbsolutePath(absolutePath)) {
        return fail(ErrorCode::Failure, i18n("Internal error: image path is not absolute."));
    }
    if (QFileInfo::exists(absolutePath)) {
        return fail(ErrorCode::WrongState, i18n("%1 already exists.", absolutePath));
    }
    if (sizeBytes < 1024LL * 1024) {
        return fail(ErrorCode::Usage, i18n("A disk must be at least 1M in size."));
    }
    const Result<ProcessOutput> output = runProcess(program, {u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, absolutePath, QString::number(sizeBytes)});
    if (!output) {
        return fail(output.error());
    }
    if (output->exitCode != 0) {
        return fail(ErrorCode::Failure, i18n("Cannot create the image %1.", absolutePath), {lastLine(output->standardError)});
    }
    return {};
}

Status grow(const QString &program, const QString &absolutePath, const QString &format, qint64 sizeBytes)
{
    if (!isAbsolutePath(absolutePath)) {
        return fail(ErrorCode::Failure, i18n("Internal error: image path is not absolute."));
    }
    // Without --shrink qemu-img never makes an image smaller.
    const Result<ProcessOutput> output = runOn(program, {u"resize"_s, u"-q"_s}, absolutePath, format, {QString::number(sizeBytes)}, 120000);
    if (!output) {
        return fail(output.error());
    }
    if (output->exitCode != 0) {
        return fail(errorOf(i18n("Cannot make the image %1 larger.", absolutePath), output->standardError));
    }
    return {};
}

Status createOverlay(const QString &program, const QString &absolutePath, const QString &backing, const QString &backingFormat, qint64 sizeBytes)
{
    if (!isAbsolutePath(absolutePath)) {
        return fail(ErrorCode::Failure, i18n("Internal error: image path is not absolute."));
    }
    if (QFileInfo::exists(absolutePath)) {
        return fail(ErrorCode::WrongState, i18n("%1 already exists.", absolutePath));
    }
    const Result<ProcessOutput> output =
        runProcess(program, {u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, u"-b"_s, backing, u"-F"_s, backingFormat, absolutePath, QString::number(sizeBytes)});
    if (!output) {
        return fail(output.error());
    }
    if (output->exitCode != 0) {
        return fail(ErrorCode::Failure, i18n("Cannot create the image %1.", absolutePath), {lastLine(output->standardError)});
    }
    return {};
}

bool isUntouched(const QString &program, const QString &absolutePath)
{
    const Result<ProcessOutput> output = runProcess(program, {u"check"_s, u"--output=json"_s, u"-f"_s, u"qcow2"_s, absolutePath}, 120000);
    if (!output || output->exitCode != 0) {
        return false;
    }
    const QJsonObject object = QJsonDocument::fromJson(output->standardOutput).object();
    // The number is left out when it is 0, but only for an image that could be read.
    if (object.value("format"_L1).toString() != "qcow2"_L1 || !object.value("total-clusters"_L1).isDouble()
        || object.value("allocated-clusters"_L1).toInteger() != 0) {
        return false;
    }
    // What was only emptied does not count there, but hides what is below.
    const Result<ProcessOutput> map = runProcess(program, {u"map"_s, u"--output=json"_s, u"-f"_s, u"qcow2"_s, absolutePath}, 120000);
    const QJsonDocument extents = map && map->exitCode == 0 ? QJsonDocument::fromJson(map->standardOutput) : QJsonDocument();
    if (!extents.isArray()) {
        return false;
    }
    const QJsonArray list = extents.array();
    return std::ranges::none_of(list, [](const auto &extent) {
        const QJsonObject part = extent.toObject();
        return part.value("depth"_L1).toInteger() == 0 && part.value("present"_L1).toBool(true);
    });
}

Result<qint64> neededBytes(const QString &program, const QString &absolutePath, const QString &format)
{
    if (!isAbsolutePath(absolutePath)) {
        return fail(ErrorCode::Failure, i18n("Internal error: image path is not absolute."));
    }
    const Result<ProcessOutput> output = runOn(program, {u"measure"_s, u"--output=json"_s, u"-O"_s, u"qcow2"_s}, absolutePath, format, {}, 600000);
    if (!output) {
        return fail(output.error());
    }
    const QJsonValue required = QJsonDocument::fromJson(output->standardOutput).object().value("required"_L1);
    if (output->exitCode != 0 || !required.isDouble() || required.toInteger() < 0) {
        return fail(errorOf(i18n("Cannot read the image %1.", absolutePath), output->standardError));
    }
    // The header of the container, with its places for passwords.
    constexpr qint64 HeaderBytes = 4LL * 1024 * 1024;
    return required.toInteger() + (format == EncryptedFormat ? HeaderBytes : 0);
}

} // namespace PlasmaVm::QemuImg
