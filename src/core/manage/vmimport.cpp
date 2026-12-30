// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/vmimport.h"

#include "config/hardware.h"
#include "config/vmstore.h"
#include "firmware/uefiimages.h"
#include "host/qemuprobe.h"
#include "manage/copytools.h"
#include "manage/groupexport.h"
#include "manage/hypervtree.h"
#include "manage/inventory.h"
#include "manage/vmcopy.h"
#include "manage/vmexport.h"
#include "profile/profile.h"
#include "storage/diskimport.h"
#include "storage/tararchive.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace PlasmaVm::VmImport
{

namespace
{

constexpr int MaxCdDrives = 4;

enum class Kind {
    Own,
    VirtualBox,
    Ovf,
    Ova,
    VMware,
    HyperV,
    /// Several of our own in one file.
    Group
};

struct Opened {
    Kind kind = Kind::Own;
    ForeignVm vm;
    /// The description, also when the user chose its folder.
    QString file;
};

/// The description in a folder that the user chose, such as that of an export of Hyper-V.
Result<QString> describedIn(const QString &folder)
{
    QStringList found;
    for (const QString &place : {folder, QDir(folder).filePath(u"Virtual Machines"_s)}) {
        const QFileInfoList files = QDir(place).entryInfoList({u"*.vmcx"_s, u"*.vmx"_s, u"*.vbox"_s, u"*.ovf"_s, u"*.xml"_s}, QDir::Files);
        for (const QFileInfo &file : files) {
            found.append(file.absoluteFilePath());
        }
    }
    if (found.size() != 1) {
        return fail(ErrorCode::Usage,
                    found.isEmpty() ? i18n("There is no description of a virtual machine in %1.", folder)
                                    : i18n("There is more than one virtual machine in %1. Choose the file of one of them.", folder));
    }
    return found.constFirst();
}

/// The name of the first element, or nothing when it is no XML.
QString rootOf(const QByteArray &data)
{
    QXmlStreamReader xml(data);
    return xml.readNextStartElement() ? xml.name().toString() : QString();
}

/// Reads the text or binary description of another program.
Result<Opened> openDescription(const QString &path, const QByteArray &data)
{
    const auto opened = [&path](Kind kind, const Result<ForeignVm> &vm) {
        return vm ? Result<Opened>(Opened{kind, *vm, path}) : fail(vm.error());
    };
    const auto hyperV = [&opened](const Result<HyperVTree> &tree) {
        return opened(Kind::HyperV, tree ? ForeignVm::fromHyperV(*tree) : fail(tree.error()));
    };
    if (HyperVTree::isBinary(data)) {
        return hyperV(HyperVTree::fromVmcx(data));
    }
    const QString root = rootOf(data);
    if (root == "configuration"_L1) {
        return hyperV(HyperVTree::fromXml(data));
    }
    if (root == "Envelope"_L1) {
        return opened(Kind::Ovf, ForeignVm::fromOvf(data));
    }
    if (root.isEmpty() && (path.endsWith(".vmx"_L1, Qt::CaseInsensitive) || data.contains("virtualHW.version"))) {
        return opened(Kind::VMware, ForeignVm::fromVmx(data));
    }
    return opened(Kind::VirtualBox, ForeignVm::fromVirtualBox(data));
}

Result<QByteArray> readDescription(TarReader &tar, const TarEntry &entry)
{
    if (!entry.name.endsWith(".ovf"_L1, Qt::CaseInsensitive) || entry.size > ForeignVm::MaxBytes) {
        return fail(ErrorCode::InvalidConfig, i18n("The archive does not begin with the description of a virtual machine."));
    }
    QByteArray text;
    while (true) {
        const Result<QByteArray> part = tar.read(1024LL * 1024);
        if (!part) {
            return fail(part.error());
        }
        if (part->isEmpty()) {
            return text;
        }
        text += *part;
    }
}

/// Finds out by the content what kind of file it is, and reads the description.
Result<Opened> open(const QString &chosen)
{
    QString path = chosen;
    if (QFileInfo(chosen).isDir()) {
        const Result<QString> found = describedIn(chosen);
        if (!found) {
            return fail(found.error());
        }
        path = *found;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", path, file.errorString()));
    }
    const QByteArray start = file.peek(TarReader::BlockBytes);
    if (start.startsWith("\x28\xb5\x2f\xfd")) {
        return Opened{};
    }
    if (start.size() == TarReader::BlockBytes && start.sliced(257, 5) == "ustar") {
        TarReader tar(file);
        const Result<std::optional<TarEntry>> entry = tar.next();
        if (!entry) {
            return fail(entry.error());
        }
        if (entry->has_value() && (*entry)->name == GroupExport::DescriptionName) {
            return Opened{Kind::Group, {}, path};
        }
        const Result<QByteArray> text = readDescription(tar, entry->value_or(TarEntry{}));
        const Result<ForeignVm> vm = text ? ForeignVm::fromOvf(*text) : fail(text.error());
        return vm ? Result<Opened>(Opened{Kind::Ova, *vm, path}) : fail(vm.error());
    }
    file.close();
    const Result<QByteArray> text = readFileLimited(path, ForeignVm::MaxBytes);
    if (!text) {
        return fail(ErrorCode::Usage,
                    i18n("%1 is not a virtual machine that can be imported. Possible are files that this application exported, .vbox, .ovf, .ova, .vmx, .vmcx "
                         "and .xml of Hyper-V.",
                         path));
    }
    return openDescription(path, *text);
}

/// How many disks and CD drives the controller of the chipset has room for.
qsizetype controllerPorts(DiskBus bus)
{
    return bus == DiskBus::Ide ? 4 : 6;
}

/// Before anything is copied, because the last disk may be the one that does not fit.
Status checkPlaces(const QList<DiskBus> &disks)
{
    for (const DiskBus bus : disks) {
        const bool onController = bus == DiskBus::Sata || bus == DiskBus::Ide;
        const bool onCard = bus == DiskBus::LsiSas || bus == DiskBus::Lsi53c895a || bus == DiskBus::MegaSas || bus == DiskBus::Pvscsi;
        const qsizetype room = onController ? controllerPorts(bus)
            : onCard                        ? Hardware::scsiCardUnits(bus)
            : bus == DiskBus::VirtioScsi    ? Limits::MaxScsiDisks
                                            : Limits::MaxDisks;
        if (disks.count(bus) > room || disks.size() > Limits::MaxDisks) {
            return fail(
                ErrorCode::Usage,
                i18n("The virtual machine has more disks than fit here: %1 on %2. Remove some of them there first.", disks.count(bus), Hardware::label(bus)));
        }
    }
    return {};
}

/// Other programs have line breaks of Microsoft Windows in a description, and more characters than fit here.
QString usableDescription(QString text)
{
    text.replace("\r\n"_L1, "\n"_L1).replace(u'\r', u'\n');
    text.removeIf([](QChar c) {
        return (c.unicode() < 0x20 && c != u'\n' && c != u'\t') || c.unicode() == 0x7f;
    });
    text.truncate(Limits::MaxDescription);
    if (!text.isEmpty() && text.back().isHighSurrogate()) {
        text.chop(1);
    }
    return text.isValidUtf16() ? text : QString();
}

/// The connection in QEMU for one of another program, and whether the guest finds the same card.
struct Connection {
    DiskBus bus = DiskBus::Sata;
    bool same = true;
};
Connection connectionFor(const QString &controller)
{
    static const QHash<QString, Connection> known{
        {u"AHCI"_s, {DiskBus::Sata, true}},
        {u"PIIX3"_s, {DiskBus::Ide, true}},
        {u"PIIX4"_s, {DiskBus::Ide, true}},
        {u"ICH6"_s, {DiskBus::Ide, true}},
        {u"LsiLogicSas"_s, {DiskBus::LsiSas, true}},
        {u"LsiLogic"_s, {DiskBus::LsiSas, false}},
        {u"BusLogic"_s, {DiskBus::Lsi53c895a, false}},
        {u"PVSCSI"_s, {DiskBus::Pvscsi, true}},
        {u"VirtioSCSI"_s, {DiskBus::VirtioScsi, true}},
        {u"NVMe"_s, {DiskBus::Nvme, true}},
        {u"USB"_s, {DiskBus::Usb, true}},
        {u"Hyper-V IDE"_s, {DiskBus::Ide, true}},
        {u"Hyper-V SCSI"_s, {DiskBus::Sata, false}},
    };
    return known.value(controller, Connection{DiskBus::Sata, false});
}

struct Card {
    NicModel model = NicModel::E1000;
    bool same = true;
};
Card cardFor(const QString &type)
{
    if (type.startsWith("Am79C9"_L1) || type.contains("pcnet"_L1, Qt::CaseInsensitive) || type.compare("vlance"_L1, Qt::CaseInsensitive) == 0) {
        return {NicModel::Pcnet, true};
    }
    if (type == "82540EM"_L1 || type.compare("E1000"_L1, Qt::CaseInsensitive) == 0) {
        return {NicModel::E1000, true};
    }
    if (type.compare("E1000e"_L1, Qt::CaseInsensitive) == 0) {
        return {NicModel::E1000e, true};
    }
    if (type.contains("virtio"_L1, Qt::CaseInsensitive)) {
        return {NicModel::VirtioNet, true};
    }
    if (type.contains("vmxnet3"_L1, Qt::CaseInsensitive)) {
        return {NicModel::Vmxnet3, true};
    }
    return {NicModel::E1000, false};
}

SoundModel soundFor(const QString &controller)
{
    return controller.isEmpty() ? SoundModel::None : controller == "HDA"_L1 ? SoundModel::Hda : controller == "SB16"_L1 ? SoundModel::Sb16 : SoundModel::Ac97;
}

/// `080027A1B2C3` as `08:00:27:a1:b2:c3`; empty when it is no address of one card.
QString macFor(const QString &digits)
{
    static const QRegularExpression expression(u"\\A[0-9A-Fa-f]{12}\\z"_s);
    if (!expression.match(digits).hasMatch() || digits.first(2).toUInt(nullptr, 16) % 2 != 0 || digits.count(u'0') == digits.size()) {
        return {};
    }
    QStringList parts;
    for (qsizetype i = 0; i < digits.size(); i += 2) {
        parts.append(digits.sliced(i, 2).toLower());
    }
    return parts.join(u':');
}

QString networkNameFor(const QString &name)
{
    QString usable;
    for (const QChar &c : name) {
        const bool plain = c.unicode() < 128 && (c.isLetterOrNumber() || c == u'-' || c == u'_');
        usable.append(plain ? c : u'-');
    }
    usable.truncate(32);
    return isNetworkName(usable) ? usable : u"imported"_s;
}

QString programName(ForeignVm::Program program)
{
    switch (program) {
    case ForeignVm::Program::VirtualBox:
        break;
    case ForeignVm::Program::VMware:
        return u"VMware"_s;
    case ForeignVm::Program::HyperV:
        return u"Hyper-V"_s;
    }
    return u"VirtualBox"_s;
}

void translateNic(const ForeignVm::Nic &nic, qsizetype index, Chipset chipset, const QString &program, Translation &result)
{
    const QString name = i18nc("network card, counted from 1", "Network card %1", index + 1);
    const Card card = cardFor(nic.type);
    Translation::Nic made;
    made.model = Hardware::nearest(chipset, card.model);
    made.mac = macFor(nic.mac);
    made.cable = nic.cable;
    if (!card.same || made.model != card.model) {
        result.preview.changed.append(i18n("%1: a card of the kind %2 instead of %3",
                                           name,
                                           Hardware::label(made.model),
                                           nic.type.isEmpty() ? i18nc("kind of a network card", "unknown") : nic.type));
    }
    if (nic.hasVlan) {
        result.preview.leftOut.append(i18n("%1: the VLAN of its switch port", name));
    }
    switch (nic.link) {
    case ForeignVm::Link::Nat:
        for (const PortForward &forward : nic.forwards) {
            if (forward.hostPort > 0 && forward.hostPort < 65536 && forward.guestPort > 0 && forward.guestPort < 65536) {
                made.forwards.append(forward);
            }
        }
        result.preview.taken.append(made.forwards.isEmpty()
                                        ? i18n("%1: NAT", name)
                                        : i18np("%2: NAT with one forwarded port", "%2: NAT with %1 forwarded ports", made.forwards.size(), name));
        break;
    case ForeignVm::Link::Internal:
        made.link.backend = NicBackend::Internal;
        made.link.network = networkNameFor(nic.network);
        result.preview.taken.append(i18n("%1: the internal network %2", name, made.link.network));
        break;
    case ForeignVm::Link::Bridged:
        result.preview.changed.append(i18n("%1: NAT instead of a bridge to %2. Choose a bridge in the settings afterwards.", name, nic.network));
        break;
    case ForeignVm::Link::HostOnly:
    case ForeignVm::Link::NatNetwork:
        result.preview.changed.append(
            i18n("%1: NAT instead of the network %2 of %3. Choose an internal network in the settings to connect virtual machines with each other.",
                 name,
                 nic.network,
                 program));
        break;
    case ForeignVm::Link::None:
    case ForeignVm::Link::Other:
        made.link.backend = NicBackend::None;
        result.preview.changed.append(i18n("%1: not connected", name));
        break;
    }
    result.nics.append(made);
}

Status addNics(VmConfig &config, const Translation &wanted, QSet<QString> macs)
{
    for (const Translation::Nic &nic : wanted.nics) {
        const Result<QString> id = VmManager::addNic(config, nic.link, nic.model, macs);
        if (!id) {
            return fail(id.error());
        }
        NicConfig &added = config.nics.last();
        // The guest knows its card by the address. One that another VM here has cannot be used twice.
        if (!nic.mac.isEmpty() && !macs.contains(nic.mac)) {
            added.mac = nic.mac;
        }
        macs.insert(added.mac);
        added.cable = nic.cable;
        added.forwards = nic.forwards;
        if (const Status valid = config.check(); !valid) {
            added.forwards.clear();
        }
    }
    return config.check();
}

/// Unpacks the disks of an OVA file into @p folder.
Status unpackDisks(const QString &file, const ForeignVm &vm, const QString &folder, const TaskControl &control)
{
    QFile source(file);
    if (!source.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", file, source.errorString()));
    }
    if (const std::optional<qint64> available = DiskImport::freeSpace(folder); available && *available / 2 < source.size()) {
        const KFormat format;
        return fail(ErrorCode::Io,
                    i18n("There is not enough free space. The import needs about %1 and %2 are free.",
                         format.formatByteSize(static_cast<double>(source.size()) * 2),
                         format.formatByteSize(static_cast<double>(*available))));
    }
    QStringList wanted;
    for (const ForeignVm::Disk &disk : vm.disks) {
        wanted.append(disk.file);
    }
    TarReader tar(source);
    while (true) {
        const Result<std::optional<TarEntry>> entry = tar.next();
        if (!entry) {
            return fail(entry.error());
        }
        if (!entry->has_value()) {
            break;
        }
        // Only names that the description has, and those are plain.
        const qsizetype index = wanted.indexOf((*entry)->name);
        if (index < 0) {
            continue;
        }
        QFile target(QDir(folder).filePath(QString::number(index)));
        if (!target.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            return fail(ErrorCode::Io, i18n("Cannot create %1: %2", target.fileName(), target.errorString()));
        }
        while (true) {
            if (control.isCancelled()) {
                return fail(cancelledError());
            }
            const Result<QByteArray> part = tar.read(4LL * 1024 * 1024);
            if (!part) {
                return fail(part.error());
            }
            if (part->isEmpty()) {
                break;
            }
            if (target.write(*part) != part->size()) {
                return fail(ErrorCode::Io, i18n("Cannot write %1: %2", target.fileName(), target.errorString()));
            }
            control.report(static_cast<int>(static_cast<double>(source.pos()) / static_cast<double>(source.size()) * 100.0));
        }
        if (!target.flush()) {
            return fail(ErrorCode::Io, i18n("Cannot write %1: %2", target.fileName(), target.errorString()));
        }
    }
    for (qsizetype i = 0; i < wanted.size(); ++i) {
        if (!QFileInfo::exists(QDir(folder).filePath(QString::number(i)))) {
            return fail(ErrorCode::InvalidConfig, i18n("The disk %1 is not in the file.", wanted.at(i)));
        }
    }
    return {};
}

/// The file of a disk, as an absolute path.
QString diskPath(const Opened &opened, const QString &name)
{
    const QDir folder(QFileInfo(opened.file).canonicalPath());
    if (opened.kind == Kind::HyperV) {
        QStringList places{QString(), u"Virtual Hard Disks/"_s};
        // An export has a folder for the disks next to the one with the settings.
        if (folder.dirName().compare("Virtual Machines"_L1, Qt::CaseInsensitive) == 0) {
            places += {u"../Virtual Hard Disks/"_s, u"../"_s};
        }
        for (const QString &place : std::as_const(places)) {
            const QString path = QDir::cleanPath(folder.absoluteFilePath(place + name));
            if (QFileInfo::exists(path)) {
                return path;
            }
        }
    }
    return QDir::cleanPath(folder.absoluteFilePath(name));
}

/// VMware keeps a folder with a lock next to what it uses.
bool isLocked(const QString &path)
{
    return !QDir(path + u".lck"_s).entryList(QDir::Files).isEmpty();
}

/// Whether VMware marked the image as not closed.
bool isUnclean(const QString &path)
{
    constexpr qint64 MarkPlace = 72;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.read(4) != "KDMV" || !file.seek(MarkPlace)) {
        return false;
    }
    char mark = 0;
    return file.getChar(&mark) && mark != 0;
}

/// Looks at the disks before anything is copied (COPY-15). Adds what the user should know to @p notes.
Status checkDisks(const Opened &opened, QStringList &notes)
{
    if (opened.kind == Kind::VMware && isLocked(opened.file)) {
        return fail(ErrorCode::WrongState,
                    i18n("VMware still has this virtual machine open. Shut it down and close it there. When it is not open, remove the folder %1.",
                         opened.file + u".lck"_s));
    }
    for (const ForeignVm::Disk &disk : opened.vm.disks) {
        const QString path = diskPath(opened, disk.file);
        if (disk.file.isEmpty() || !QFileInfo::exists(path)) {
            return fail(ErrorCode::NotFound, i18n("The disk %1 of the virtual machine does not exist.", path));
        }
        // Whoever made the folder could let a link point to any file of the user. A whole path is shown as it is.
        const QFileInfo found(path);
        if (!found.isFile() || found.isSymLink() || (!isAbsolutePath(disk.file) && found.canonicalFilePath() != path)) {
            return fail(ErrorCode::Usage, i18n("The disk %1 is a link to a file elsewhere, or no file. Put the file itself in its place.", path));
        }
        if (opened.kind != Kind::VMware && opened.kind != Kind::HyperV) {
            continue;
        }
        if (isLocked(path)) {
            return fail(
                ErrorCode::WrongState,
                i18n("VMware still uses the disk %1. Shut the virtual machine down there. When it is off, remove the folder %2.", path, path + u".lck"_s));
        }
        const Result<ImageInfo> info = DiskImport::inspect(Paths::qemuImgBinary(), path);
        if (!info) {
            if (info.error().fullText().contains("log that needs to be replayed"_L1)) {
                return fail(ErrorCode::WrongState,
                            i18n("The disk %1 was not closed properly. Start and shut down the virtual machine in Hyper-V, and export it again.", path));
            }
            return fail(info.error());
        }
        QStringList parts{path};
        for (const QString &other : info->otherFiles) {
            parts.append(QFileInfo(path).absoluteDir().absoluteFilePath(other));
        }
        if (std::ranges::any_of(parts, isUnclean)) {
            notes.append(i18n("The disk %1 was not closed properly, as after a power failure. The system repairs its files at the first start.", disk.file));
        }
    }
    return {};
}

Result<QString> importForeign(const Request &request, const Opened &opened, const TaskControl &control)
{
    Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    if (opened.kind != Kind::Ova) {
        QStringList notes;
        if (const Status usable = checkDisks(opened, notes); !usable) {
            return fail(usable.error());
        }
    }
    Translation wanted = translate(opened.vm, OsList::all());
    if (const Status fits = checkPlaces(wanted.disks); !fits) {
        return fail(fits.error());
    }
    wanted.options.name = request.name.isEmpty() ? wanted.preview.name : request.name;
    wanted.options.accel = request.accel;
    if (request.accel == Accel::Tcg) {
        wanted.options.hardware.cpu = CpuModel::Max;
        wanted.options.hardware.hyperv = false;
    }
    if (const Status name = VmManager::checkName(wanted.options.name, *inventory); !name) {
        return fail(name.error());
    }
    const QString location = QDir::cleanPath(request.location.isEmpty() ? inventory->defaultLocation() : QDir(request.location).absolutePath());
    QString folder = QDir(location).filePath(wanted.options.name);
    if (QFileInfo::exists(folder)) {
        return fail(ErrorCode::WrongState, i18n("The folder %1 already exists.", folder));
    }
    const Result<QemuInfo> qemu = QemuProbe::cached(Paths::qemuBinary());
    if (!qemu) {
        return fail(qemu.error());
    }
    wanted.options.machineVersion = qemu->newestMachine(wanted.options.hardware.chipset);
    Result<VmConfig> config = makeNewVm(wanted.options, QUuid::createUuid(), QDateTime::currentDateTimeUtc());
    if (!config) {
        return fail(config.error());
    }
    if (wanted.screens > 1 && config->video.model == VideoModel::Virtio) {
        config->video.screens = wanted.screens;
    }
    if (const Status added = addNics(*config, wanted, inventory->macs()); !added) {
        return fail(added.error());
    }
    if (!QDir().mkpath(location)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1. Check that the location exists and is writable.", location));
    }
    QTemporaryDir work(QDir(location).filePath(u".%1-XXXXXX"_s.arg(config->name)));
    const QTemporaryDir unpacked(QDir(location).filePath(u".%1-XXXXXX"_s.arg(config->name)));
    if (!work.isValid() || !unpacked.isValid()) {
        return fail(ErrorCode::Io, i18n("Cannot create a folder in %1. Check that the location exists and is writable.", location));
    }
    if (config->uefi) {
        if (const Result<QString> made = UefiImages::makeVariables(*config, work.path(), UefiImages::available()); !made) {
            return fail(made.error());
        }
    }

    // Unpacking an archive is about a third of the work.
    Parts parts(control, 100);
    if (opened.kind == Kind::Ova) {
        if (const Status done = unpackDisks(request.file, opened.vm, unpacked.path(), parts.next(30)); !done) {
            return fail(done.error());
        }
    }
    const auto count = std::max<qint64>(opened.vm.disks.size(), 1);
    const qint64 share = (opened.kind == Kind::Ova ? 70 : 100) / count;
    QStringList bootOrder;
    for (qsizetype i = 0; i < opened.vm.disks.size(); ++i) {
        const QString file = opened.kind == Kind::Ova ? QDir(unpacked.path()).filePath(QString::number(i)) : diskPath(opened, opened.vm.disks.at(i).file);
        const VmManager::DiskSource source{VmManager::DiskSource::Kind::Import, 0, file, {}, {}};
        const Result<VmManager::AddedDisk> disk = VmManager::addDisk(*config, work.path(), source, wanted.disks.at(i), false, parts.next(share));
        if (!disk) {
            return fail(disk.error());
        }
        bootOrder.append(disk->id);
        if (opened.kind == Kind::Ova) {
            QFile::remove(file);
        }
    }
    for (int i = 0; i < wanted.cdDrives; ++i) {
        const Result<CdromConfig> cdrom = Allocator::newCdrom(*config);
        if (!cdrom) {
            // More drives than the controller has free ports.
            break;
        }
        config->cdroms.append(*cdrom);
        bootOrder.append(cdrom->id);
    }
    if (const Status ordered = Allocator::setBootOrder(*config, bootOrder); !ordered) {
        return fail(ordered.error());
    }
    if (const Status created = VmStore::create(work.path(), *config); !created) {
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

/// The name with a number, when another VM has it.
} // namespace

QString usableName(const QString &text)
{
    QString name;
    const QString trimmed = text.trimmed();
    for (const QChar &c : trimmed) {
        const bool plain = c.unicode() < 128 && (c.isLetterOrNumber() || c == u'.' || c == u'_' || c == u'-');
        if (plain) {
            name.append(c);
        } else if (!name.endsWith(u'-')) {
            name.append(u'-');
        }
    }
    while (!name.isEmpty() && !name.front().isLetterOrNumber()) {
        name.removeFirst();
    }
    name.truncate(64);
    while (name.endsWith(u'-')) {
        name.chop(1);
    }
    return isValidVmName(name) ? name : u"imported"_s;
}

QString systemFor(const QString &osType, const QList<OsEntry> &systems)
{
    QString type = osType;
    for (const QLatin1StringView suffix : {"_64"_L1, "_arm64"_L1}) {
        if (type.endsWith(suffix)) {
            type.chop(suffix.size());
        }
    }
    static const QHash<QString, QString> special{
        {u"Windows81"_s, u"win8.1"_s},
        {u"WindowsVista"_s, u"winvista"_s},
        {u"WindowsXP"_s, u"winxp"_s},
        {u"Windows2000"_s, u"win2k"_s},
        {u"WindowsMe"_s, u"winme"_s},
        {u"WindowsNT4"_s, u"winnt4.0"_s},
        {u"WindowsNT3x"_s, u"winnt3.51"_s},
        {u"Windows31"_s, u"win3.1"_s},
        {u"DOS"_s, u"msdos6.22"_s},
        {u"OpenSUSE_Tumbleweed"_s, u"opensusetumbleweed"_s},
    };
    static const QRegularExpression server(u"\\AWindows20(\\d\\d)\\z"_s);
    static const QRegularExpression client(u"\\AWindows(7|8|10|11|95|98)\\z"_s);
    static const QRegularExpression ubuntu(u"\\AUbuntu(\\d\\d)_LTS\\z"_s);
    QString id = special.value(type);
    if (const auto match = server.match(type); id.isEmpty() && match.hasMatch()) {
        id = u"win2k"_s + (match.captured(1).startsWith(u'0') ? match.captured(1).sliced(1) : match.captured(1));
    }
    if (const auto match = client.match(type); id.isEmpty() && match.hasMatch()) {
        id = u"win"_s + match.captured(1);
    }
    if (const auto match = ubuntu.match(type); match.hasMatch()) {
        id = u"ubuntu"_s + match.captured(1) + u".04"_s;
    }
    if (id.isEmpty()) {
        // Debian12, Fedora, ArchLinux, Gentoo and more have nearly the same name in our list.
        id = type.toLower();
    }
    if (std::ranges::contains(systems, id, &OsEntry::id)) {
        return id;
    }
    if (type.contains("windows"_L1, Qt::CaseInsensitive) || type.startsWith("win2k"_L1)) {
        return u"windows"_s;
    }
    if (type.contains("bsd"_L1, Qt::CaseInsensitive)) {
        return u"bsd"_s;
    }
    static constexpr std::array Linuxes{"linux"_L1,
                                        "debian"_L1,
                                        "ubuntu"_L1,
                                        "fedora"_L1,
                                        "redhat"_L1,
                                        "rhel"_L1,
                                        "centos"_L1,
                                        "suse"_L1,
                                        "arch"_L1,
                                        "gentoo"_L1,
                                        "mandriva"_L1,
                                        "oracle"_L1,
                                        "turbo"_L1,
                                        "xandros"_L1};
    return std::ranges::any_of(Linuxes,
                               [&type](QLatin1StringView name) {
                                   return type.contains(name, Qt::CaseInsensitive);
                               })
        ? u"linux"_s
        : u"other"_s;
}

Translation translate(const ForeignVm &vm, const QList<OsEntry> &systems)
{
    Translation result;
    Preview &preview = result.preview;
    NewVmOptions &options = result.options;
    preview.name = usableName(vm.name);
    options.name = preview.name;
    options.description = usableDescription(vm.description);
    options.os = systemFor(vm.osType, systems);
    const auto system = std::ranges::find(systems, options.os, &OsEntry::id);
    options.hardware = Profiles::hardware(options.os);
    const QString systemName = system != systems.end() ? system->name : vm.osType;
    if (vm.isSystemGuessed) {
        preview.changed.append(
            i18n("System: %1. %2 does not say what is installed, so choose the right one in the settings afterwards.", systemName, programName(vm.program)));
    } else {
        preview.taken.append(i18n("System: %1", systemName));
    }

    options.sockets = 1;
    options.cores = std::clamp(vm.cpus, 1, Limits::MaxCpus);
    options.memoryMiB = std::clamp(vm.memoryMiB, Limits::MinMemoryMiB, Limits::MaxMemoryMiB);
    preview.taken.append(i18np("One processor and %2 of memory",
                               "%1 processors and %2 of memory",
                               options.cores,
                               KFormat().formatByteSize(static_cast<double>(options.memoryMiB) * 1024 * 1024)));

    // The guest starts from the disk only when it finds the card that it knows. IDE is only on the older
    // chipset, and SATA only on the newer one.
    // Microsoft Windows has a driver for what its own profile uses, and that is no VirtIO (COPY-16).
    const bool isWindows = system != systems.end() && system->family == OsFamily::Windows;
    const auto connectionOf = [isWindows, known = options.hardware.disk](const ForeignVm::Disk &disk) {
        Connection connection = connectionFor(disk.controller);
        if (isWindows && !connection.same) {
            connection.bus = known;
        }
        return connection;
    };
    const auto uses = [&vm, &connectionOf](DiskBus bus) {
        return std::ranges::any_of(vm.disks, [bus, &connectionOf](const ForeignVm::Disk &disk) {
            return connectionOf(disk).bus == bus;
        });
    };
    const Chipset own = vm.ich9 ? Chipset::Q35 : Chipset::I440fx;
    const Chipset chipset = uses(DiskBus::Ide) ? Chipset::I440fx : uses(DiskBus::Sata) || uses(DiskBus::Nvme) ? Chipset::Q35 : own;
    HardwareProfile &hardware = options.hardware;
    Hardware::fitTo(hardware, chipset);
    hardware.firmware = vm.efi ? Firmware::Uefi : Firmware::Bios;
    hardware.secureBoot = vm.secureBoot && chipset == Chipset::Q35;
    hardware.tpm = vm.tpm && chipset == Chipset::Q35;
    hardware.clock = vm.localTime ? ClockBase::LocalTime : ClockBase::Utc;
    hardware.sound = Hardware::nearest(chipset, soundFor(vm.sound));
    if (hardware.sound == SoundModel::None || soundFor(vm.sound) == SoundModel::None) {
        hardware.sound = SoundModel::None;
        hardware.soundOutput = SoundOutput::Off;
    }
    hardware.floppies = 0;
    hardware.removableFirst = false;
    preview.taken.append(i18n("Firmware: %1", Hardware::label(hardware.firmware)));
    if (chipset != own) {
        preview.changed.append(i18n("The chipset is %1, because the disks need it", Hardware::label(chipset)));
    }
    if (vm.efi) {
        preview.changed.append(i18n(
            "The UEFI firmware starts with empty settings. When the system does not start, choose its disk or its boot file in the menu of the firmware."));
    }
    if (vm.tpm) {
        preview.changed.append(VmCopy::tpmText());
    }

    // A CD drive needs a port as well.
    const qsizetype ports = controllerPorts(Hardware::cdromBus(chipset)) - (vm.cdDrives > 0 ? 1 : 0);
    for (const ForeignVm::Disk &disk : vm.disks) {
        const Connection connection = connectionOf(disk);
        DiskBus bus = Hardware::nearest(chipset, connection.bus);
        if (bus == Hardware::cdromBus(chipset) && result.disks.count(bus) >= ports) {
            const DiskBus full = bus;
            bus = DiskBus::LsiSas;
            result.disks.append(bus);
            preview.changed.append(i18nc("%1 is a file, %2 and %3 are connections such as SATA",
                                         "Disk %1 on %2, because %3 has no free port. The guest can need a driver for it.",
                                         disk.file,
                                         Hardware::label(bus),
                                         Hardware::label(full)));
            continue;
        }
        result.disks.append(bus);
        const QString text = i18nc("%1 is a file, %2 a connection such as SATA", "Disk %1 on %2", disk.file, Hardware::label(bus));
        if (connection.same && bus == connection.bus) {
            preview.taken.append(text);
        } else if (isWindows) {
            preview.changed.append(i18n("%1 instead of %2, because Microsoft Windows has a driver for it", text, disk.controller));
        } else {
            preview.changed.append(i18n("%1 instead of %2. A system without a driver for it does not start.", text, disk.controller));
        }
    }
    for (qsizetype i = 0; i < vm.nics.size() && i < Limits::MaxNics; ++i) {
        translateNic(vm.nics.at(i), i, chipset, programName(vm.program), result);
    }
    if (isWindows && vm.program != ForeignVm::Program::VirtualBox && !vm.disks.isEmpty()) {
        preview.changed.append(
            i18n("The disks are not connected with VirtIO, which is faster. To change that later: install the VirtIO drivers in the guest, add a "
                 "small second disk with VirtIO, start it once, and then change the connection of the first disk."));
    }
    if (vm.isTpmUnknown) {
        preview.leftOut.append(i18n("A TPM, if it had one. Have the recovery key at hand when the disk is encrypted with BitLocker."));
    }
    result.cdDrives = std::min(vm.cdDrives, MaxCdDrives);
    if (vm.cdDrives > 0) {
        preview.changed.append(i18n("CD drives are empty"));
    }
    result.screens = std::clamp(vm.screens, 1, Limits::MaxScreens);
    if (vm.screens > 1 && hardware.video != VideoModel::Virtio) {
        preview.leftOut.append(i18n("More than one screen"));
    }
    if (vm.floppy) {
        preview.leftOut.append(i18n("The floppy drive"));
    }
    if (vm.serialPorts > 0) {
        preview.leftOut.append(i18n("The settings of the serial ports"));
    }
    for (const QString &folder : vm.sharedFolders) {
        preview.leftOut.append(i18n("The shared folder %1. Add it in the settings: it works in another way in the guest.", folder));
    }
    if (vm.hasSnapshots) {
        preview.leftOut.append(i18n("The snapshots"));
    }
    return result;
}

QString freeName(const QString &name)
{
    const Result<Inventory> inventory = Inventory::load();
    QString proposal = name;
    for (int number = 2; inventory && inventory->nameTaken(proposal); ++number) {
        proposal = u"%1-%2"_s.arg(name.left(58)).arg(number);
    }
    return proposal;
}

namespace
{

/// The description of a group. Each VM in it is checked when it is made.
Result<Preview> inspectGroup(const QString &file)
{
    const Result<GroupExport::Description> group = GroupExport::inspect(file);
    if (!group) {
        return fail(group.error());
    }
    Preview preview;
    preview.isGroup = true;
    preview.name = GroupExport::freeGroupName(group->name);
    for (const GroupExport::Description::Member &member : group->members) {
        preview.taken.append(member.name);
        if (const QString name = freeName(member.name); name != member.name) {
            preview.changed.append(i18n("The name %1 becomes %2", member.name, name));
        }
    }
    const QHash<QString, QString> networks = GroupExport::newNetworks(*group);
    for (const QString &network : group->networks) {
        if (const QString name = networks.value(network); name != network) {
            preview.changed.append(i18n("The network %1 becomes %2, because there is one with that name already", network, name));
        } else {
            preview.taken.append(i18n("The network %1", network));
        }
    }
    return preview;
}

} // namespace

Result<Preview> inspect(const QString &file)
{
    const Result<Opened> opened = open(file);
    if (!opened) {
        return fail(opened.error());
    }
    if (opened->kind == Kind::Own) {
        const Result<VmExport::Contents> contents = VmExport::inspect(file);
        if (!contents) {
            return fail(contents.error());
        }
        const VmConfig &config = contents->config;
        Preview preview;
        preview.name = freeName(config.name);
        preview.taken = {i18n("All settings of %1", config.name),
                         i18np("One disk", "%1 disks", config.disks.size()),
                         i18n("%1 in all", KFormat().formatByteSize(static_cast<double>(contents->totalBytes)))};
        return preview;
    }
    if (opened->kind == Kind::Group) {
        return inspectGroup(file);
    }
    const Translation wanted = translate(opened->vm, OsList::all());
    if (const Status fits = checkPlaces(wanted.disks); !fits) {
        return fail(fits.error());
    }
    Preview preview = wanted.preview;
    preview.name = freeName(preview.name);
    if (opened->kind != Kind::Ova) {
        if (const Status usable = checkDisks(*opened, preview.changed); !usable) {
            return fail(usable.error());
        }
    }
    return preview;
}

Result<QString> run(const Request &request, const TaskControl &control)
{
    const Result<Opened> opened = open(request.file);
    if (!opened) {
        return fail(opened.error());
    }
    if (opened->kind == Kind::Own) {
        return VmExport::importFrom({request.file, request.name, request.location}, control);
    }
    if (opened->kind == Kind::Group) {
        const Result<QStringList> folders =
            GroupExport::importFrom({.file = request.file, .name = request.name, .location = request.location, .keepAddresses = request.keepAddresses},
                                    control);
        return folders ? Result<QString>(folders->constFirst()) : fail(folders.error());
    }
    return importForeign(request, *opened, control);
}

} // namespace PlasmaVm::VmImport
