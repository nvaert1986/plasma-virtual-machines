// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/vmexport.h"

#include "manage/encrypteddisks.h"

#include "config/allocator.h"
#include "config/jsonreader.h"
#include "config/vmstore.h"
#include "manage/copytools.h"
#include "host/hostcards.h"
#include "manage/inventory.h"
#include "manage/vmmanager.h"
#include "qemu/commandline.h"
#include "qemu/qemuimg.h"
#include "registry/localaccess.h"
#include "snapshot/snapshots.h"
#include "storage/diskimport.h"
#include "storage/tararchive.h"
#include "unattended/firststart.h"
#include "unattended/unattendedinstall.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KCompressionDevice>
#include <KFormat>
#include <KLocalizedString>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>

#include <algorithm>
#include <memory>

using namespace Qt::StringLiterals;

namespace PlasmaVm::VmExport
{

namespace
{

constexpr int Version = 1;
constexpr int MaxFiles = 1000;
constexpr qint64 MaxTextBytes = 4LL * 1024 * 1024;
constexpr qint64 PartBytes = 1024LL * 1024;
constexpr QLatin1StringView Kind("plasma-virtual-machines export");
constexpr QLatin1StringView ListName("files.json");
constexpr QLatin1StringView SumsName("checksums.json");
constexpr QLatin1StringView ConfigName("vm.json");

/// Nothing else is ever written to disk, so no name can lead out of the folder.
bool isFileName(const QString &name)
{
    static const QRegularExpression expression(
        u"\\A(?:vm\\.json|disks/[a-z0-9][a-z0-9-]{0,40}\\.qcow2|uefi/variables\\.fd|media/[a-z0-9][a-z0-9-]{0,40}\\.(?:iso|img)|tpm/[A-Za-z0-9][A-Za-z0-9._-]{0,60})\\z"_s);
    return expression.match(name).hasMatch();
}

Error damaged(const QString &reason)
{
    return Error{ErrorCode::InvalidConfig, i18n("This is no exported virtual machine, or the file is damaged."), {reason}};
}

/// The device that compresses or unpacks what goes to @p file.
Result<std::unique_ptr<KCompressionDevice>> openCompressed(QIODevice &file, QIODevice::OpenMode mode)
{
    auto device = std::make_unique<KCompressionDevice>(&file, false, KCompressionDevice::Zstd);
    if (!device->open(mode)) {
        return fail(ErrorCode::Preflight, i18n("Zstandard compression is not available. KDE's KArchive was built without it."));
    }
    return device;
}

/// A file for the archive, and where it is now.
struct Source {
    Contents::File file;
    QString path;
};

/// The settings for the archive, with names in it instead of those on this computer.
struct Package {
    VmConfig config;
    QList<Source> sources;
};

/// Whether an image can go into the archive as it is.
bool isPlain(const QString &path, const QString &format)
{
    const Result<ImageInfo> info = QemuImg::info(Paths::qemuImgBinary(), path, format);
    return info && info->otherFiles.isEmpty() && !info->hasSnapshots;
}

Status addDisks(const KnownVm &vm, Package &package, const QString &work, const TaskControl &control)
{
    VmConfig &config = package.config;
    config.cards.clear();
    config.disks.removeIf([](const DiskConfig &disk) {
        return disk.physical.has_value();
    });
    Allocator::dropUnusedController(config);
    struct Todo {
        QString path;
        QString format;
        QString name;
        qint64 bytes = 0;
    };
    QList<Todo> todo;
    qint64 total = 0;
    const auto add = [&](const QString &stored, const QString &format, const QString &name) -> Status {
        const QString path = VmStore::resolvePath(vm.folder, stored);
        if (format != "raw"_L1 && isPlain(path, format)) {
            package.sources.append({{name, QFileInfo(path).size()}, path});
            return {};
        }
        const Result<qint64> bytes = QemuImg::neededBytes(Paths::qemuImgBinary(), path, format);
        if (!bytes) {
            return fail(bytes.error());
        }
        todo.append({path, format, name, *bytes});
        total += *bytes;
        return {};
    };
    for (DiskConfig &disk : config.disks) {
        const QString name = u"disks/%1.qcow2"_s.arg(disk.id);
        if (const Status added = add(disk.file, QemuImg::formatOf(disk), name); !added) {
            return added;
        }
        disk.file = name;
        disk.format = DiskFormat::Qcow2;
    }
    if (config.uefi) {
        const QString path = VmStore::resolvePath(vm.folder, config.uefi->variables);
        const QString name = u"uefi/variables.fd"_s;
        if (config.uefi->format != DiskFormat::Qcow2) {
            package.sources.append({{name, QFileInfo(path).size()}, path});
        } else if (const Status added = add(config.uefi->variables, u"qcow2"_s, name); !added) {
            return added;
        }
        config.uefi->variables = name;
    }
    if (const std::optional<qint64> available = DiskImport::freeSpace(work); available && *available < total) {
        const KFormat format;
        return fail(ErrorCode::Io,
                    i18n("There is not enough free space. The disks have to be copied once, which needs about %1, and %2 are free.",
                         format.formatByteSize(static_cast<double>(total)),
                         format.formatByteSize(static_cast<double>(*available))));
    }
    // The compression comes after this, and takes about as long.
    Parts parts(control, total * 2);
    for (qsizetype i = 0; i < todo.size(); ++i) {
        const Todo &image = todo.at(i);
        const QString copy = QDir(work).filePath(u"image%1.qcow2"_s.arg(i));
        if (const Status copied = DiskImport::flatten(Paths::qemuImgBinary(),
                                                      image.path,
                                                      image.format,
                                                      copy,
                                                      parts.next(image.bytes),
                                                      image.format == QemuImg::EncryptedFormat ? image.format : u"qcow2"_s);
            !copied) {
            return copied;
        }
        package.sources.append({{image.name, QFileInfo(copy).size()}, copy});
    }
    return {};
}

/// A medium that is in the folder of the VM goes along. The drive is empty otherwise.
template<typename Drive>
void addMedium(const KnownVm &vm, Package &package, Drive &drive, const QString &suffix, bool always)
{
    if (drive.file.isEmpty()) {
        return;
    }
    const QFileInfo info(VmStore::resolvePath(vm.folder, drive.file));
    if (!info.isFile() || (!always && !VmStore::mayDelete(vm.folder, info.filePath()))) {
        drive.file.clear();
        return;
    }
    drive.file = u"media/"_s + drive.id + suffix;
    package.sources.append({{drive.file, info.size()}, info.filePath()});
}

Result<Package> collect(const KnownVm &vm, const VmConfig &config, const QString &work, const TaskControl &control)
{
    Package package{config, {}};
    if (const Status added = addDisks(vm, package, work, control); !added) {
        return fail(added.error());
    }
    for (CdromConfig &cdrom : package.config.cdroms) {
        addMedium(vm, package, cdrom, u".iso"_s, false);
    }
    for (FloppyConfig &floppy : package.config.floppies) {
        addMedium(vm, package, floppy, u".img"_s, !floppy.readOnly);
    }
    if (config.tpm.enabled) {
        const QFileInfoList files = QDir(CommandLine::tpmStateDir(vm.folder)).entryInfoList(QDir::Files | QDir::NoSymLinks);
        for (const QFileInfo &file : files) {
            if (const QString name = u"tpm/"_s + file.fileName(); isFileName(name)) {
                package.sources.append({{name, file.size()}, file.filePath()});
            }
        }
    }
    return package;
}

/// Writes one file and returns its checksum.
Result<QString> store(TarWriter &tar, const TarEntry &entry, QIODevice &from, const TaskControl &control)
{
    if (const Status begun = tar.begin(entry); !begun) {
        return fail(begun.error());
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 done = 0;
    while (true) {
        if (control.isCancelled()) {
            return fail(cancelledError());
        }
        const QByteArray data = from.read(PartBytes);
        if (data.isEmpty()) {
            break;
        }
        hash.addData(data);
        if (const Status written = tar.write(data); !written) {
            return fail(written.error());
        }
        done += data.size();
        control.report(static_cast<int>(static_cast<double>(done) / static_cast<double>(entry.size) * 100.0));
    }
    if (const Status ended = tar.end(); !ended) {
        return fail(ended.error());
    }
    return QString::fromLatin1(hash.result().toHex());
}

Result<QString> storeText(TarWriter &tar, QLatin1StringView name, const QByteArray &text)
{
    const TarEntry entry{QString(name), text.size()};
    if (const Status begun = tar.begin(entry); !begun) {
        return fail(begun.error());
    }
    if (const Status written = tar.write(text); !written) {
        return fail(written.error());
    }
    if (const Status ended = tar.end(); !ended) {
        return fail(ended.error());
    }
    return QString::fromLatin1(QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex());
}

Status writeArchive(QIODevice &file, const Package &package, const TaskControl &control)
{
    const Result<std::unique_ptr<KCompressionDevice>> device = openCompressed(file, QIODevice::WriteOnly);
    if (!device) {
        return fail(device.error());
    }
    const QByteArray config = package.config.toJson();
    QList<Contents::File> files{{QString(ConfigName), config.size()}};
    qint64 total = 0;
    for (const Source &source : package.sources) {
        files.append(source.file);
        total += source.file.size;
    }
    TarWriter tar(**device);
    if (const Result<QString> list = storeText(tar, ListName, listToJson(files)); !list) {
        return fail(list.error());
    }
    QJsonObject sums;
    const Result<QString> configSum = storeText(tar, ConfigName, config);
    if (!configSum) {
        return fail(configSum.error());
    }
    sums.insert(QString(ConfigName), *configSum);
    Parts parts(control, total);
    for (const Source &source : package.sources) {
        QFile from(source.path);
        if (!from.open(QIODevice::ReadOnly)) {
            return fail(ErrorCode::Io, i18n("Cannot read %1: %2", source.path, from.errorString()));
        }
        const Result<QString> sum = store(tar, {source.file.name, source.file.size}, from, parts.next(source.file.size));
        if (!sum) {
            return fail(sum.error());
        }
        if (from.error() != QFileDevice::NoError) {
            return fail(ErrorCode::Io, i18n("Cannot read %1: %2", source.path, from.errorString()));
        }
        sums.insert(source.file.name, *sum);
    }
    if (const Result<QString> end = storeText(tar, SumsName, QJsonDocument(sums).toJson()); !end) {
        return fail(end.error());
    }
    if (const Status finished = tar.finish(); !finished) {
        return finished;
    }
    // Writes what is still in the memory of the compression.
    (*device)->close();
    if ((*device)->error() != QFileDevice::NoError) {
        return fail(ErrorCode::Io, i18n("The file could not be written: %1", file.errorString()));
    }
    return {};
}

/// Reads a whole file of the archive that is small.
Result<QByteArray> readText(TarReader &tar, const TarEntry &entry)
{
    if (entry.size > MaxTextBytes) {
        return fail(damaged(i18n("\"%1\" is too large.", entry.name)));
    }
    QByteArray text;
    while (true) {
        const Result<QByteArray> part = tar.read(PartBytes);
        if (!part) {
            return fail(part.error());
        }
        if (part->isEmpty()) {
            return text;
        }
        text += *part;
    }
}

/// The next file of the archive, which has to be @p name.
Result<TarEntry> expect(TarReader &tar, const QString &name)
{
    const Result<std::optional<TarEntry>> entry = tar.next();
    if (!entry) {
        return fail(entry.error());
    }
    if (!entry->has_value() || (*entry)->name != name) {
        return fail(damaged(i18n("The file \"%1\" is not in its place.", name)));
    }
    return **entry;
}

/// Reads the list and the settings, and checks that they belong together.
Result<Contents> readStart(TarReader &tar, QByteArray *configText = nullptr)
{
    const Result<TarEntry> list = expect(tar, QString(ListName));
    const Result<QByteArray> listText = list ? readText(tar, *list) : fail(list.error());
    if (!listText) {
        return fail(listText.error());
    }
    Result<QList<Contents::File>> files = listFromJson(*listText);
    if (!files) {
        return fail(files.error());
    }
    const Result<TarEntry> entry = expect(tar, QString(ConfigName));
    if (!entry) {
        return fail(entry.error());
    }
    if (entry->size != files->constFirst().size) {
        return fail(damaged(i18n("The size of \"%1\" is not right.", QString(ConfigName))));
    }
    const Result<QByteArray> text = readText(tar, *entry);
    if (!text) {
        return fail(text.error());
    }
    Result<VmConfig> config = VmConfig::fromJson(*text);
    if (!config) {
        return fail(config.error());
    }
    Contents contents{std::move(*config), std::move(*files), 0};
    for (const Contents::File &file : std::as_const(contents.files)) {
        contents.totalBytes += file.size;
    }
    // Everything that the VM needs must come with it, and nothing of it may be a file of this computer.
    QStringList needed;
    for (const DiskConfig &disk : std::as_const(contents.config.disks)) {
        if (disk.physical || disk.format != DiskFormat::Qcow2) {
            return fail(damaged(i18n("The disk %1 is not in the file.", disk.id)));
        }
        needed.append(disk.file);
    }
    if (contents.config.uefi) {
        needed.append(contents.config.uefi->variables);
    }
    for (const CdromConfig &cdrom : std::as_const(contents.config.cdroms)) {
        needed.append(cdrom.file);
    }
    for (const FloppyConfig &floppy : std::as_const(contents.config.floppies)) {
        needed.append(floppy.file);
    }
    needed.removeAll(QString());
    for (const QString &name : std::as_const(needed)) {
        if (needed.count(name) != 1 || !std::ranges::contains(contents.files, name, &Contents::File::name)) {
            return fail(damaged(i18n("The settings name the file \"%1\", which is not there.", name)));
        }
    }
    if (configText != nullptr) {
        *configText = *text;
    }
    return contents;
}

Result<QString> unpackFile(TarReader &tar, const Contents::File &file, const QString &folder, const TaskControl &control)
{
    const Result<TarEntry> entry = expect(tar, file.name);
    if (!entry) {
        return fail(entry.error());
    }
    if (entry->size != file.size) {
        return fail(damaged(i18n("The size of \"%1\" is not right.", file.name)));
    }
    const QString path = QDir(folder).filePath(file.name);
    if (!QDir().mkpath(QFileInfo(path).path())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", QFileInfo(path).path()));
    }
    QFile target(path);
    if (!target.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFile::ReadOwner | QFile::WriteOwner)) {
        return fail(ErrorCode::Io, i18n("Cannot create %1: %2", path, target.errorString()));
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 done = 0;
    while (done < file.size) {
        if (control.isCancelled()) {
            return fail(cancelledError());
        }
        const Result<QByteArray> data = tar.read(PartBytes);
        if (!data) {
            return fail(data.error());
        }
        hash.addData(*data);
        if (target.write(*data) != data->size()) {
            return fail(ErrorCode::Io, i18n("Cannot write %1: %2", path, target.errorString()));
        }
        done += data->size();
        control.report(static_cast<int>(static_cast<double>(done) / static_cast<double>(file.size) * 100.0));
    }
    if (!target.flush()) {
        return fail(ErrorCode::Io, i18n("Cannot write %1: %2", path, target.errorString()));
    }
    return QString::fromLatin1(hash.result().toHex());
}

/// Unpacks everything after the settings, and checks all of it.
Status unpack(TarReader &tar, const Contents &contents, const QByteArray &configText, const QString &folder, const TaskControl &control)
{
    QJsonObject sums{{QString(ConfigName), QString::fromLatin1(QCryptographicHash::hash(configText, QCryptographicHash::Sha256).toHex())}};
    Parts parts(control, contents.totalBytes);
    const QList<Contents::File> files = contents.files.sliced(1);
    for (const Contents::File &file : files) {
        const Result<QString> sum = unpackFile(tar, file, folder, parts.next(file.size));
        if (!sum) {
            return fail(sum.error());
        }
        sums.insert(file.name, *sum);
    }
    const Result<TarEntry> entry = expect(tar, QString(SumsName));
    const Result<QByteArray> text = entry ? readText(tar, *entry) : fail(entry.error());
    if (!text) {
        return fail(text.error());
    }
    if (QJsonDocument::fromJson(*text).object() != sums) {
        return fail(damaged(i18n("The checksums are not right.")));
    }
    // An image could still say that its content is in a file of this computer.
    QList<std::pair<QString, bool>> images;
    for (const DiskConfig &disk : contents.config.disks) {
        if (disk.encrypted && !QemuImg::isLuks(Paths::qemuImgBinary(), QDir(folder).filePath(disk.file))) {
            return fail(damaged(i18n("The disk image \"%1\" is not encrypted.", disk.file)));
        }
        // The inside of an encrypted one is checked at each start, with its password.
        images.append({disk.file, !disk.encrypted});
    }
    if (contents.config.uefi) {
        images.append({contents.config.uefi->variables, contents.config.uefi->format == DiskFormat::Qcow2});
    }
    for (const auto &[name, isQcow2] : std::as_const(images)) {
        if (!isQcow2) {
            continue;
        }
        const Result<ImageInfo> info = QemuImg::info(Paths::qemuImgBinary(), QDir(folder).filePath(name), u"qcow2"_s);
        if (!info) {
            return fail(info.error());
        }
        if (!info->otherFiles.isEmpty()) {
            return fail(damaged(i18n("The disk image \"%1\" refers to another file.", name)));
        }
    }
    return {};
}

} // namespace

QByteArray listToJson(const QList<Contents::File> &files)
{
    QJsonArray entries;
    for (const Contents::File &file : files) {
        entries.append(QJsonObject{{u"name"_s, file.name}, {u"size"_s, file.size}});
    }
    return QJsonDocument(QJsonObject{{u"kind"_s, QString(Kind)}, {u"version"_s, Version}, {u"files"_s, entries}}).toJson();
}

Result<QList<Contents::File>> listFromJson(const QByteArray &data)
{
    QList<ConfigIssue> issues;
    JsonObjectReader root(QJsonDocument::fromJson(data).object(), u"$"_s, &issues);
    const QString kind = root.readString("kind"_L1).value_or(QString());
    const qint64 version = root.readInteger("version"_L1, 1, std::numeric_limits<int>::max()).value_or(0);
    if (kind == Kind && version > Version) {
        return fail(ErrorCode::InvalidConfig, i18n("The file was made by a newer version of this application."));
    }
    const QJsonArray entries = root.readArray("files"_L1, MaxFiles).value_or(QJsonArray());
    root.finish();
    QList<Contents::File> files;
    qint64 total = 0;
    for (qsizetype i = 0; i < entries.size(); ++i) {
        JsonObjectReader reader(entries.at(i).toObject(), u"$.files[%1]"_s.arg(i), &issues);
        const Contents::File file{reader.readString("name"_L1).value_or(QString()), reader.readInteger("size"_L1, 0, VmManager::MaxDiskBytes * 2).value_or(0)};
        reader.finish();
        if (!isFileName(file.name) || std::ranges::contains(files, file.name, &Contents::File::name)
            || total > std::numeric_limits<qint64>::max() - file.size) {
            return fail(damaged(i18n("The list of files is not right.")));
        }
        total += file.size;
        files.append(file);
    }
    if (kind != Kind || !issues.isEmpty() || files.isEmpty() || files.constFirst().name != ConfigName) {
        return fail(damaged(i18n("The list of files is not right.")));
    }
    return files;
}

QStringList leftOut(const KnownVm &vm)
{
    QStringList things;
    if (!vm.config) {
        return things;
    }
    if (const Result<SnapshotIndex> snapshots = Snapshots::list(vm.folder); snapshots && !snapshots->snapshots.isEmpty()) {
        things.append(i18np("One snapshot. The disks are in the file as they are now.",
                            "%1 snapshots. The disks are in the file as they are now.",
                            snapshots->snapshots.size()));
    }
    for (const DiskConfig &disk : vm.config->disks) {
        if (disk.physical) {
            things.append(i18n("The physical disk %1", disk.file));
        }
    }
    for (const CardConfig &card : vm.config->cards) {
        things.append(i18n("The card %1", HostCards::title(card)));
    }
    for (const CdromConfig &cdrom : vm.config->cdroms) {
        if (!cdrom.file.isEmpty() && !VmStore::mayDelete(vm.folder, VmStore::resolvePath(vm.folder, cdrom.file))) {
            things.append(i18n("The disc %1", cdrom.file));
        }
    }
    return things;
}

Status exportTo(const KnownVm &vm, const QString &file, const TaskControl &control)
{
    const Result<FolderLock> lock = FolderLock::acquire(vm.folder, 10000);
    if (!lock) {
        return fail(lock.error());
    }
    const Result<VmConfig> config = VmStore::load(vm.folder);
    if (!config) {
        return fail(config.error());
    }
    if (VmManager::isRunningFromFolder(KnownVm{vm.folder, *config, {}})) {
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", config->name));
    }
    if (const Status whole = Snapshots::checkFinished(vm.folder); !whole) {
        return whole;
    }
    if (const Status installed = UnattendedInstall::checkReady(vm.folder, config->name); !installed) {
        return installed;
    }
    if (const Status taken = FirstStart::checkTaken(vm.folder, config->name); !taken) {
        return taken;
    }
    if (const QStringList things = LocalAccess::open(vm.folder, *config); !things.isEmpty()) {
        return fail(ErrorCode::WrongState, i18n("The settings of %1 name things of this computer that nobody agreed to here.", config->name), things);
    }
    if (const Status opens = EncryptedDisks::check(vm.folder, *config); !opens) {
        return opens;
    }
    const QFileInfo info(file);
    const QTemporaryDir work(QDir(info.absolutePath()).filePath(u".%1-XXXXXX"_s.arg(config->name)));
    QSaveFile target(info.absoluteFilePath());
    if (!work.isValid() || !target.open(QIODevice::WriteOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot write to the folder %1.", info.absolutePath()));
    }
    // It has the disks and the secrets of the TPM.
    target.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    const Result<Package> package = collect(vm, *config, work.path(), control);
    if (!package) {
        return fail(package.error());
    }
    const bool copied = std::ranges::any_of(package->sources, [&work](const Source &source) {
        return source.path.startsWith(work.path());
    });
    TaskControl rest = control;
    rest.progress = [&control, copied](int percent) {
        control.report(copied ? 50 + percent / 2 : percent);
    };
    if (const Status written = writeArchive(target, *package, rest); !written) {
        return written;
    }
    if (!target.commit()) {
        return fail(ErrorCode::Io, i18n("The file could not be written: %1", target.errorString()));
    }
    control.report(100);
    return {};
}

Result<Contents> inspect(const QString &file)
{
    QFile source(file);
    if (!source.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", file, source.errorString()));
    }
    const Result<std::unique_ptr<KCompressionDevice>> device = openCompressed(source, QIODevice::ReadOnly);
    if (!device) {
        return fail(device.error());
    }
    TarReader tar(**device);
    return readStart(tar);
}

Result<QString> importFrom(const ImportRequest &request, const TaskControl &control)
{
    QFile source(request.file);
    if (!source.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", request.file, source.errorString()));
    }
    return importFrom(source, request, control);
}

Result<QString> importFrom(QIODevice &source, const ImportRequest &request, const TaskControl &control)
{
    const Result<std::unique_ptr<KCompressionDevice>> device = openCompressed(source, QIODevice::ReadOnly);
    if (!device) {
        return fail(device.error());
    }
    TarReader tar(**device);
    QByteArray configText;
    const Result<Contents> contents = readStart(tar, &configText);
    if (!contents) {
        return fail(contents.error());
    }

    Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    VmConfig config = contents->config;
    if (!request.name.isEmpty()) {
        config.name = request.name;
    }
    if (request.adapt) {
        if (const Status adapted = request.adapt(config); !adapted) {
            return fail(adapted.error());
        }
    }
    if (const Status name = VmManager::checkName(config.name, *inventory); !name) {
        return fail(name.error());
    }
    const QString location = QDir::cleanPath(request.location.isEmpty() ? inventory->defaultLocation() : QDir(request.location).absolutePath());
    QString folder = QDir(location).filePath(config.name);
    if (QFileInfo::exists(folder)) {
        return fail(ErrorCode::WrongState, i18n("The folder %1 already exists.", folder));
    }
    if (!QDir().mkpath(location)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1. Check that the location exists and is writable.", location));
    }
    if (const std::optional<qint64> available = DiskImport::freeSpace(location); available && *available < contents->totalBytes) {
        const KFormat format;
        return fail(ErrorCode::Io,
                    i18n("There is not enough free space. The virtual machine needs %1 and %2 are free.",
                         format.formatByteSize(static_cast<double>(contents->totalBytes)),
                         format.formatByteSize(static_cast<double>(*available))));
    }
    QTemporaryDir work(QDir(location).filePath(u".%1-XXXXXX"_s.arg(config.name)));
    if (!work.isValid()) {
        return fail(ErrorCode::Io, i18n("Cannot create a folder in %1. Check that the location exists and is writable.", location));
    }
    if (const Status unpacked = unpack(tar, *contents, configText, work.path(), control); !unpacked) {
        return fail(unpacked.error());
    }

    const auto isKnown = [&inventory](const QUuid &uuid) {
        return std::ranges::any_of(inventory->discovery.vms, [&uuid](const KnownVm &vm) {
            return vm.config && vm.config->uuid == uuid;
        });
    };
    if (!request.adapt && isKnown(config.uuid)) {
        VmManager::makeAnother(config, *inventory);
    }
    if (config.vsock.number != 0 && inventory->vsockNumbers().contains(config.vsock.number)) {
        config.vsock.number = Allocator::freeVsockNumber(inventory->vsockNumbers());
    }
    config.formatVersion = CurrentFormatVersion;
    config.revision = 0;
    // What comes from elsewhere starts only when the user wants it.
    config.lifecycle.autostart = false;
    if (const Status created = VmStore::create(work.path(), config); !created) {
        return fail(created.error());
    }
    if (control.isCancelled()) {
        return fail(cancelledError());
    }
    QFile::remove(QDir(work.path()).filePath(u".plasma-vm.lock"_s));
    if (!QDir().rename(work.path(), folder)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1. Check that the location exists and is writable.", folder));
    }
    work.setAutoRemove(false);
    if (const Status known = VmManager::makeLocationKnown(location); !known) {
        return fail(known.error().code,
                    i18n("The virtual machine is ready in %1, but this location could not be added to the list.", folder),
                    {known.error().fullText()});
    }
    control.report(100);
    return folder;
}

} // namespace PlasmaVm::VmExport
