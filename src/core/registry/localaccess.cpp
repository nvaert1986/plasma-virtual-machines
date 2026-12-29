// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "registry/localaccess.h"

#include "config/jsonreader.h"
#include "config/vmstore.h"
#include "host/hostcards.h"
#include "host/usbdevices.h"
#include "qemu/qemuimg.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <functional>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::LocalAccess
{

namespace
{

constexpr int FileVersion = 1;
constexpr qint64 MaxFileBytes = 4LL * 1024 * 1024;
constexpr int MaxVms = 4096;
constexpr int MaxThings = 1024;
/// How far images that refer to each other are followed.
constexpr int MaxImageChain = 64;

struct Thing {
    /// What was agreed to, exactly. Another serial number or another folder is another thing.
    QString key;
    QString text;
};

/// Names come from the copied VM, so they must not be able to look like something else.
QString shown(const QString &name)
{
    QString text = name;
    for (QChar &c : text) {
        if (!c.isPrint() && !c.isSurrogate()) {
            c = QChar::ReplacementCharacter;
        }
    }
    return text;
}

QString folderKey(const QString &vmFolder)
{
    const QString canonical = QFileInfo(vmFolder).canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(vmFolder) : canonical;
}

/// The file outside the folder of the VM that @p path leads to, or nothing when it is inside.
QString outsideFile(const QString &vmFolder, const QString &path)
{
    const QString base = folderKey(vmFolder);
    const QString clean = QDir::cleanPath(path);
    const QString canonical = QFileInfo(path).canonicalFilePath();
    const bool namedInside = VmStore::isInsideFolder(vmFolder, clean) || VmStore::isInsideFolder(base, clean);
    if (canonical.isEmpty()) {
        return namedInside ? QString() : clean;
    }
    if (VmStore::isInsideFolder(base, canonical)) {
        return {};
    }
    // A link in the folder came with the VM, so its target counts. So it does when ".." after a link
    // leads elsewhere than the name says.
    return namedInside || QFileInfo(clean).canonicalFilePath() != canonical ? canonical : clean;
}

void addFile(QList<Thing> &things, const QString &vmFolder, const QString &stored, bool readOnly)
{
    if (stored.isEmpty()) {
        return;
    }
    const QString file = outsideFile(vmFolder, VmStore::resolvePath(vmFolder, stored));
    if (!file.isEmpty()) {
        things.append({(readOnly ? u"image r "_s : u"image rw "_s) + file,
                       readOnly ? i18n("Read the file %1", shown(file)) : i18n("Read and change the file %1", shown(file))});
    }
}

/// The files that the images of the VM take content from. QEMU opens them without a word.
QList<Thing> referencesOf(const QString &vmFolder, const VmConfig &config)
{
    QList<Thing> things;
    const auto add = [&things](const QString &file, const QString &image) {
        things.append({u"image r "_s + file, i18n("Read %1, because the disk image %2 refers to it", shown(file), shown(image))});
    };
    QList<std::pair<QString, DiskFormat>> images;
    for (const DiskConfig &disk : config.disks) {
        // What an encrypted one refers to cannot be seen now. It may not refer to anything, which the
        // start checks with the password.
        if (!disk.physical && !disk.encrypted) {
            images.append({disk.file, disk.format});
        }
    }
    if (config.uefi) {
        images.append({config.uefi->variables, config.uefi->format});
    }
    for (const auto &[stored, storedFormat] : std::as_const(images)) {
        QString image = VmStore::resolvePath(vmFolder, stored);
        QString format = toString(storedFormat);
        for (int depth = 0; format != "raw"_L1 && QFileInfo::exists(image); ++depth) {
            const Result<ImageInfo> info = QemuImg::info(Paths::qemuImgBinary(), image, format);
            if (!info || depth == MaxImageChain) {
                things.append({u"unknown "_s + image, i18n("Read files that are not known, because the disk image %1 cannot be examined", shown(image))});
                break;
            }
            for (const QString &other : info->otherFiles) {
                // A name that is not a plain path can be anything that QEMU can open.
                const bool isBacking = info->hasBackingFile && other == info->otherFiles.constFirst();
                const QString file = isBacking ? info->backingFile : other;
                if (!isAbsolutePath(file)) {
                    add(file, image);
                } else if (const QString outside = outsideFile(vmFolder, file); !outside.isEmpty()) {
                    add(outside, image);
                }
            }
            if (!info->hasBackingFile || !isAbsolutePath(info->backingFile)) {
                break;
            }
            image = info->backingFile;
            format = info->backingFormat;
        }
    }
    return things;
}

/// What the settings name.
QList<Thing> namedThings(const QString &vmFolder, const VmConfig &config)
{
    QList<Thing> things;
    for (const DiskConfig &disk : config.disks) {
        if (!disk.physical) {
            addFile(things, vmFolder, disk.file, disk.readOnly);
        }
    }
    for (const CdromConfig &cdrom : config.cdroms) {
        addFile(things, vmFolder, cdrom.file, true);
    }
    for (const FloppyConfig &floppy : config.floppies) {
        addFile(things, vmFolder, floppy.file, floppy.readOnly);
    }
    if (config.uefi) {
        addFile(things, vmFolder, config.uefi->variables, false);
    }
    for (const DiskConfig &disk : config.disks) {
        if (disk.physical) {
            const QString access = disk.readOnly ? u"r"_s : u"rw"_s;
            things.append({u"disk %1 %2 %3 %4"_s.arg(access, QString::number(disk.physical->sizeBytes), disk.file, disk.physical->serial),
                           disk.readOnly ? i18n("Read the whole physical disk %1", shown(disk.file))
                                         : i18n("Read and change the whole physical disk %1", shown(disk.file))});
        }
    }
    for (const SharedFolderConfig &folder : config.sharedFolders) {
        things.append({(folder.readOnly ? u"folder r "_s : u"folder rw "_s) + folder.path,
                       folder.readOnly ? i18n("Read the folder %1", shown(folder.path)) : i18n("Read and change the folder %1", shown(folder.path))});
    }
    for (const UsbDeviceConfig &device : config.usbDevices) {
        things.append({device.match == UsbMatch::Port ? u"usb port "_s + device.port : u"usb %1:%2 %3"_s.arg(device.vendorId, device.productId, device.serial),
                       i18n("Take the USB device %1", shown(UsbDevices::title(device)))});
    }
    for (const CardConfig &card : config.cards) {
        things.append({u"card %1 %2:%3"_s.arg(card.address, card.vendorId, card.productId) + (card.part ? u" part"_s : QString()),
                       card.part ? i18n("Take a part of the card %1", shown(HostCards::title(card))) : i18n("Take the card %1", shown(HostCards::title(card)))});
    }
    if (config.video.acceleration) {
        things.append({u"3d"_s, i18n("Draw with the graphics card of this computer (3D acceleration)")});
    }
    for (const SerialConfig &serial : config.serials) {
        if (serial.backend == SerialBackend::Host) {
            things.append({u"serial "_s + serial.device, i18n("Use the serial port %1", shown(serial.device))});
        }
    }
    if (config.vsock.number != 0) {
        things.append({u"vsock"_s, i18n("Reach programs of this computer that listen for virtual machines (vsock)")});
    }
    if (const MemoryBlockConfig &block = config.memoryBlock; !block.name.isEmpty()) {
        things.append({u"memory "_s + block.name, i18n("Read and change the memory \"%1\", which other virtual machines can share", shown(block.name))});
    }
    if (config.smartcard.source == CardSource::Reader) {
        things.append({u"smartcard"_s, i18n("Use the smartcard in the reader of this computer")});
    } else if (config.smartcard.source == CardSource::Certificates) {
        things.append(
            {u"certificates "_s + config.smartcard.folder, i18n("Use the certificates and their keys in the folder %1", shown(config.smartcard.folder))});
    }
    if (!config.extraArgs.isEmpty()) {
        // These can name every file and start every program.
        things.append({u"arguments "_s + QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(config.extraArgs)).toJson(QJsonDocument::Compact)),
                       i18n("Do everything that you can do on this computer, through these QEMU options: %1", shown(config.extraArgs.join(u' ')))});
    }
    return things;
}

QList<Thing> thingsOf(const QString &vmFolder, const VmConfig &config)
{
    return namedThings(vmFolder, config) + referencesOf(vmFolder, config);
}

QStringList keysOf(const QList<Thing> &things)
{
    QStringList keys;
    for (const Thing &thing : things) {
        keys.append(thing.key);
    }
    return keys;
}

struct Agreement {
    /// Another VM in the same folder starts with nothing.
    QString uuid;
    QStringList things;

    friend bool operator==(const Agreement &, const Agreement &) = default;
};
using Agreements = QHash<QString, Agreement>;

QString filePath()
{
    return QDir(Paths::configDir()).filePath(u"access.json"_s);
}

Result<Agreements> load()
{
    if (!QFileInfo::exists(filePath())) {
        return Agreements{};
    }
    const Result<QByteArray> data = readFileLimited(filePath(), MaxFileBytes);
    if (!data) {
        return fail(data.error());
    }
    QList<ConfigIssue> issues;
    JsonObjectReader root(QJsonDocument::fromJson(*data).object(), u"$"_s, &issues);
    (void)root.readInteger("version"_L1, FileVersion, FileVersion);
    const QJsonArray vms = root.readArray("vms"_L1, MaxVms).value_or(QJsonArray());
    root.finish();
    Agreements agreements;
    for (qsizetype i = 0; i < vms.size(); ++i) {
        JsonObjectReader reader(vms.at(i).toObject(), u"$.vms[%1]"_s.arg(i), &issues);
        const QString folder = reader.readString("folder"_L1).value_or(QString());
        Agreement agreement;
        agreement.uuid = reader.readString("uuid"_L1).value_or(QString());
        const QJsonArray things = reader.readArray("things"_L1, MaxThings).value_or(QJsonArray());
        reader.finish();
        for (const auto &thing : things) {
            agreement.things.append(thing.toString());
        }
        agreements.insert(folder, agreement);
    }
    if (!issues.isEmpty()) {
        return fail(ErrorCode::InvalidConfig, i18n("The file %1 is not valid.", filePath()), issueTexts(issues));
    }
    return agreements;
}

/// Changes the file, for one program at a time.
Status change(const std::function<void(Agreements &)> &edit)
{
    if (!QDir().mkpath(Paths::configDir())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", Paths::configDir()));
    }
    const Result<FolderLock> lock = FolderLock::acquire(Paths::configDir(), 10000);
    if (!lock) {
        return fail(lock.error());
    }
    Result<Agreements> agreements = load();
    if (!agreements) {
        return fail(agreements.error());
    }
    const Agreements before = *agreements;
    edit(*agreements);
    if (*agreements == before) {
        return {};
    }
    QJsonArray vms;
    QStringList folders = agreements->keys();
    folders.sort();
    for (const QString &folder : std::as_const(folders)) {
        // The oldest ones make place when there are very many.
        const Agreement agreement = agreements->value(folder);
        const QStringList &things = agreement.things;
        vms.append(QJsonObject{{u"folder"_s, folder},
                               {u"uuid"_s, agreement.uuid},
                               {u"things"_s, QJsonArray::fromStringList(things.last(std::min<qsizetype>(things.size(), MaxThings)))}});
    }
    return writeFileAtomic(filePath(), QJsonDocument(QJsonObject{{u"version"_s, FileVersion}, {u"vms"_s, vms}}).toJson(QJsonDocument::Indented));
}

Status add(const QString &vmFolder, const QUuid &uuid, const QList<Thing> &things)
{
    if (things.isEmpty()) {
        return {};
    }
    return change([&](Agreements &agreements) {
        Agreement &agreed = agreements[folderKey(vmFolder)];
        if (agreed.uuid != Paths::uuidText(uuid)) {
            agreed = Agreement{Paths::uuidText(uuid), {}};
        }
        for (const Thing &thing : things) {
            if (!agreed.things.contains(thing.key)) {
                agreed.things.append(thing.key);
            }
        }
    });
}

} // namespace

QStringList open(const QString &vmFolder, const VmConfig &config, const VmConfig *running)
{
    const QList<Thing> things = thingsOf(vmFolder, config);
    if (things.isEmpty()) {
        return {};
    }
    // A file that cannot be read agrees to nothing.
    const Agreement agreement = load().value_or(Agreements{}).value(folderKey(vmFolder));
    const QStringList agreed = agreement.uuid == Paths::uuidText(config.uuid) ? agreement.things : QStringList();
    QList<Thing> asked = things;
    const auto leaveOut = [&asked](const QStringList &keys) {
        asked.removeIf([&keys](const Thing &thing) {
            return keys.contains(thing.key);
        });
    };
    leaveOut(agreed);
    if (running != nullptr && !asked.isEmpty()) {
        leaveOut(keysOf(thingsOf(vmFolder, *running)));
    }
    QStringList texts;
    for (const Thing &thing : std::as_const(asked)) {
        // Two disks can refer to the same file.
        if (!texts.contains(thing.text)) {
            texts.append(thing.text);
        }
    }
    return texts;
}

QStringList things(const QString &vmFolder, const VmConfig &config)
{
    QStringList texts;
    const QList<Thing> named = namedThings(vmFolder, config);
    for (const Thing &thing : named) {
        if (!texts.contains(thing.text)) {
            texts.append(thing.text);
        }
    }
    return texts;
}

Status agree(const QString &vmFolder, const VmConfig &config)
{
    return add(vmFolder, config.uuid, thingsOf(vmFolder, config));
}

Status agreeToAdded(const QString &vmFolder, const VmConfig &before, const VmConfig &after)
{
    const QStringList old = keysOf(namedThings(vmFolder, before));
    QList<Thing> added = namedThings(vmFolder, after);
    added.removeIf([&old](const Thing &thing) {
        return old.contains(thing.key);
    });
    return add(vmFolder, after.uuid, added);
}

void moved(const QString &from, const QString &to)
{
    // The old folder is gone, so its name is as it was given.
    (void)change([&](Agreements &agreements) {
        const QString parent = QFileInfo(QFileInfo(from).absolutePath()).canonicalFilePath();
        const Agreement agreement = agreements.take(parent + u'/' + QFileInfo(from).fileName());
        if (!agreement.things.isEmpty()) {
            agreements.insert(folderKey(to), agreement);
        }
    });
}

void forget(const QString &vmFolder)
{
    (void)change([&](Agreements &agreements) {
        agreements.remove(folderKey(vmFolder));
        const QString parent = QFileInfo(QFileInfo(vmFolder).absolutePath()).canonicalFilePath();
        agreements.remove(parent + u'/' + QFileInfo(vmFolder).fileName());
    });
}

QString question(const QString &vmName, const QStringList &things)
{
    return i18n(
               "The settings of %1 name things of this computer that were not chosen here, for example because the virtual machine was copied from another "
               "computer. It could then:",
               vmName)
        + u'\n' + things.join(u'\n') + u"\n\n"_s + i18n("Only agree when you know where this virtual machine comes from.");
}

} // namespace PlasmaVm::LocalAccess
