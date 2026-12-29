// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "browse/browsing.h"

#include "browse/udisks.h"
#include "config/jsonreader.h"
#include "config/vmstore.h"
#include "host/hostsetup.h"
#include "host/hostuse.h"
#include "lifecycle/systemd.h"
#include "manage/encrypteddisks.h"
#include "manage/imageuse.h"
#include "manage/sharedimages.h"
#include "manage/vmmanager.h"
#include "qemu/qemuimg.h"
#include "snapshot/snapshots.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"
#include "util/secretfile.h"

#include <KLocalizedString>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Browsing
{

namespace
{

constexpr qint64 MaxStateBytes = 256LL * 1024;
constexpr int UnitTimeoutMs = 60000;
/// How long the first program gets to open the image. An encrypted one takes a second, by design.
constexpr int ImageTimeoutMs = 20000;

// ---------------------------------------------------------------------------------------
// Places
// ---------------------------------------------------------------------------------------

bool isId(const QString &id)
{
    static const QRegularExpression pattern(u"\\A[a-z0-9]+(?:-[a-z0-9]+)*\\z"_s);
    return id.size() <= 60 && pattern.match(id).hasMatch();
}

QString idFor(const QString &title, const QString &image, const QString &snapshot)
{
    static const QRegularExpression other(u"[^a-z0-9]+"_s);
    constexpr qsizetype LongestTitle = 40;
    constexpr qsizetype Digits = 8;
    QString id = title.toLower().replace(other, u"-"_s).left(LongestTitle);
    const QByteArray hash = QCryptographicHash::hash(QString(image + QChar(0) + snapshot).toUtf8(), QCryptographicHash::Sha256).toHex().first(Digits);
    id += u'-' + QString::fromLatin1(hash);
    while (id.startsWith(u'-')) {
        id.remove(0, 1);
    }
    return id.replace(u"--"_s, u"-"_s);
}

QString choiceFile(const QString &id)
{
    return QDir(Paths::stateDir()).filePath(u"browse/%1.json"_s.arg(id));
}

QString layerFolder()
{
    return QDir(Paths::cacheDir()).filePath(u"browse"_s);
}

QString layerFile(const QString &id)
{
    return QDir(layerFolder()).filePath(id + u".qcow2"_s);
}

QString unitOf(const QString &id)
{
    return Paths::unitPrefix() + u"browse-%1.service"_s.arg(id);
}

QString imageUnitOf(const QString &id)
{
    return Paths::unitPrefix() + u"browse-%1-image.service"_s.arg(id);
}

/// The folder in the runtime directory for one disk that is open.
struct Room {
    QDir dir;

    [[nodiscard]] static Result<Room> of(const QString &id)
    {
        if (!isId(id)) {
            return fail(ErrorCode::NotFound, i18n("No disk was chosen with the name \"%1\".", id));
        }
        const Result<QString> base = Paths::runtimeBaseDir();
        if (!base) {
            return fail(base.error());
        }
        return Room{QDir(QDir(*base).filePath(u"browse/"_s + id))};
    }

    /// The file that is the whole disk.
    [[nodiscard]] QString disk() const
    {
        return dir.filePath(u"disk"_s);
    }
    [[nodiscard]] QString socketFolder() const
    {
        return dir.filePath(u"image"_s);
    }
    [[nodiscard]] QString socket() const
    {
        return dir.filePath(u"image/nbd"_s);
    }
    [[nodiscard]] QString inUse() const
    {
        return dir.filePath(u"in-use"_s);
    }
    [[nodiscard]] QString session() const
    {
        return dir.filePath(u"session.json"_s);
    }
};

bool isActive(const QString &id)
{
    const Result<UnitState> state = Systemd::state(unitOf(id));
    return state && (*state == UnitState::Active || *state == UnitState::Activating || *state == UnitState::Deactivating);
}

// ---------------------------------------------------------------------------------------
// What UDisks has of us, for the clean-up. Written before the next step.
// ---------------------------------------------------------------------------------------

struct Opened {
    int part = 0;
    QString loop;
    QString clear;
    QString mountPoint;
};

QList<Opened> readSession(const Room &room)
{
    QList<Opened> list;
    const Result<QByteArray> data = readFileLimited(room.session(), MaxStateBytes);
    const QJsonArray parts = data ? QJsonDocument::fromJson(*data).array() : QJsonArray();
    for (const auto &value : parts) {
        const QJsonObject part = value.toObject();
        list.append(
            Opened{part.value("part"_L1).toInt(), part.value("loop"_L1).toString(), part.value("clear"_L1).toString(), part.value("mount"_L1).toString()});
    }
    return list;
}

Status writeSession(const Room &room, const QList<Opened> &list)
{
    QJsonArray parts;
    for (const Opened &part : list) {
        parts.append(QJsonObject{{u"part"_s, part.part}, {u"loop"_s, part.loop}, {u"clear"_s, part.clear}, {u"mount"_s, part.mountPoint}});
    }
    return writeFileAtomic(room.session(), QJsonDocument(parts).toJson());
}

// ---------------------------------------------------------------------------------------
// Checks
// ---------------------------------------------------------------------------------------

/// The image and all it builds on. An image from elsewhere cannot make this read another file of the user (BRW-17).
Result<QStringList> filesOf(const QString &image, const QString &format, const QList<KnownVm> &vms)
{
    const QList<SharedImages::Part> parts = SharedImages::parts(image, format);
    if (const QString missing = SharedImages::missingPart(image, format); !missing.isEmpty() || parts.isEmpty()) {
        return fail(ErrorCode::NotFound, i18n("A file that the disk needs is not there: %1", missing.isEmpty() ? image : missing));
    }
    if (parts.size() > 1 && ImageUse::usersOf(image, vms).isEmpty()) {
        return fail(ErrorCode::Failure,
                    i18n("This image builds on another file, and it does not belong to a virtual machine here. So its files are not shown."),
                    {i18n("It names: %1", parts.at(1).file), i18n("Import it first. That asks about the other file.")});
    }
    QStringList files;
    for (const SharedImages::Part &part : parts) {
        files.append(part.file);
    }
    return files;
}

Status checkIsOff(const QString &image, const QList<KnownVm> &vms)
{
    const QList<ImageUse::User> users = ImageUse::usersOf(image, vms);
    for (const ImageUse::User &user : users) {
        const auto vm = std::ranges::find(vms, user.folder, &KnownVm::folder);
        if (!user.asBase && vm != vms.cend() && VmManager::isRunningFromFolder(*vm)) {
            return fail(ErrorCode::WrongState,
                        i18n("%1 is running. A part of its files is only in its memory now, so the disk would show a wrong picture.", user.name),
                        {i18n("Shut it down first.")});
        }
    }
    return {};
}

Result<Choice> remember(Choice choice)
{
    if (const Result<Choice> known = find(choice.id); known && known->image == choice.image) {
        choice.agreed = known->agreed;
    }
    const QString file = choiceFile(choice.id);
    if (!QDir().mkpath(QFileInfo(file).path())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", QFileInfo(file).path()));
    }
    if (const Status written = writeFileAtomic(file, toJson(choice)); !written) {
        return fail(written.error());
    }
    return choice;
}

PartitionTable::ReadAt readerOf(QFile &disk)
{
    return [&disk](qint64 offset, qint64 size) {
        return disk.seek(offset) ? disk.read(size) : QByteArray();
    };
}

Result<QList<View>> viewsOf(const Room &room)
{
    QFile disk(room.disk());
    if (!disk.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) {
        return fail(ErrorCode::Io, i18n("The disk cannot be read: %1", disk.errorString()));
    }
    const QList<Opened> opened = readSession(room);
    QList<View> views;
    const QList<PartitionTable::Part> parts = PartitionTable::read(readerOf(disk), disk.size());
    for (const PartitionTable::Part &part : parts) {
        const auto known = std::ranges::find(opened, part.number, &Opened::part);
        views.append(View{part, known == opened.cend() ? QString() : known->mountPoint});
    }
    return views;
}

/// The unit that reads the format of the image, which somebody else may have made (BRW-15).
Result<UnitSpec> imageUnit(const Choice &choice, const Room &room, const QStringList &files, std::shared_ptr<SecretFile> *key)
{
    Result<QemuImg::ImageArguments> image = QemuImg::argumentsFor(choice.image, choice.format);
    if (!image) {
        return fail(image.error());
    }
    UnitSpec spec;
    spec.name = imageUnitOf(choice.id);
    spec.description = i18n("Disk image of %1", choice.title);
    spec.execStart =
        QStringList{Paths::nbdBinary(), u"--read-only"_s, u"--persistent"_s, u"--shared=4"_s, u"--export-name=disk"_s, u"--socket="_s + room.socket()};
    if (!choice.snapshot.isEmpty()) {
        spec.execStart.append(u"--load-snapshot=snapshot.name="_s + choice.snapshot);
    }
    spec.shared = true;
    spec.closedOff = ClosedOff{.readable = files, .writable = room.socketFolder()};
    if (image->key) {
        // It reads the password from its standard input, which is a pipe (STO-12).
        for (QString &option : image->options) {
            option.replace(image->key->path(), u"/proc/self/fd/0"_s);
        }
        spec.standardInput = image->key->descriptor();
        *key = image->key;
    }
    spec.execStart += image->options + QStringList{image->image};
    return spec;
}

QString jsonText(const QJsonObject &object)
{
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

/// The second program: it gets only blocks, puts the temporary layer over them, and shows it as a file.
QStringList diskArguments(const Room &room, const QString &layer)
{
    return {
        u"--blockdev"_s,
        jsonText({{u"driver"_s, u"nbd"_s},
                  {u"node-name"_s, u"image"_s},
                  {u"read-only"_s, true},
                  {u"export"_s, u"disk"_s},
                  {u"server"_s, QJsonObject{{u"type"_s, u"unix"_s}, {u"path"_s, room.socket()}}}}),
        u"--blockdev"_s,
        jsonText({{u"driver"_s, u"raw"_s}, {u"node-name"_s, u"blocks"_s}, {u"read-only"_s, true}, {u"file"_s, u"image"_s}}),
        u"--blockdev"_s,
        jsonText({{u"driver"_s, u"file"_s}, {u"node-name"_s, u"layer-file"_s}, {u"filename"_s, layer}}),
        u"--blockdev"_s,
        jsonText({{u"driver"_s, u"qcow2"_s}, {u"node-name"_s, u"disk"_s}, {u"file"_s, u"layer-file"_s}, {u"backing"_s, u"blocks"_s}}),
        u"--export"_s,
        jsonText({{u"type"_s, u"fuse"_s},
                  {u"id"_s, u"file"_s},
                  {u"node-name"_s, u"disk"_s},
                  {u"mountpoint"_s, room.disk()},
                  {u"writable"_s, true},
                  // UDisks is another user.
                  {u"allow-other"_s, u"on"_s}}),
    };
}

void logLine(const QString &text)
{
    (void)std::fputs(qPrintable(text + u'\n'), stderr);
}

qint64 idleSeconds()
{
    constexpr qint64 TenMinutes = 600;
    bool ok = false;
    const int seconds = qEnvironmentVariableIntValue("PLASMA_VM_BROWSE_IDLE_SEC", &ok);
    return ok ? seconds : TenMinutes;
}

bool waitFor(int timeoutMs, const std::function<bool()> &isThere, const std::function<bool()> &isLost)
{
    const QDeadlineTimer deadline(timeoutMs);
    while (!isThere()) {
        if (deadline.hasExpired() || isLost()) {
            return isThere();
        }
        QThread::msleep(20);
    }
    return true;
}

/// Layers of a computer that went off while something was open.
void removeOldLayers()
{
    const QStringList files = QDir(layerFolder()).entryList({u"*.qcow2"_s}, QDir::Files);
    for (const QString &file : files) {
        if (!isActive(file.chopped(6))) {
            QFile::remove(QDir(layerFolder()).filePath(file));
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------------------
// The disks that the user chose
// ---------------------------------------------------------------------------------------

QByteArray toJson(const Choice &choice)
{
    return QJsonDocument(QJsonObject{{u"title"_s, choice.title},
                                     {u"image"_s, choice.image},
                                     {u"format"_s, choice.format},
                                     {u"snapshot"_s, choice.snapshot},
                                     {u"agreed"_s, choice.agreed}})
        .toJson();
}

Result<Choice> fromJson(const QByteArray &data, const QString &id)
{
    QList<ConfigIssue> issues;
    JsonObjectReader root(QJsonDocument::fromJson(data).object(), {}, &issues);
    Choice choice;
    choice.id = id;
    choice.title = root.readString("title"_L1).value_or(QString());
    choice.image = root.readString("image"_L1).value_or(QString());
    choice.format = root.readString("format"_L1).value_or(QString());
    choice.snapshot = root.readString("snapshot"_L1).value_or(QString());
    choice.agreed = root.readBool("agreed"_L1).value_or(false);
    root.finish();
    if (!issues.isEmpty() || !isId(id) || !isAbsolutePath(choice.image) || choice.format.isEmpty()) {
        return fail(ErrorCode::NotFound, i18n("No disk was chosen with the name \"%1\".", id));
    }
    return choice;
}

Result<Choice> find(const QString &id)
{
    if (!isId(id)) {
        return fail(ErrorCode::NotFound, i18n("No disk was chosen with the name \"%1\".", id));
    }
    const Result<QByteArray> data = readFileLimited(choiceFile(id), MaxStateBytes);
    if (!data) {
        return fail(ErrorCode::NotFound,
                    i18n("No disk was chosen with the name \"%1\".", id),
                    {i18n("Choose \"Browse Files\" on the disk image or in the menu of the virtual machine.")});
    }
    return fromJson(*data, id);
}

Status agree(const QString &id)
{
    Result<Choice> choice = find(id);
    if (!choice) {
        return fail(choice.error());
    }
    choice->agreed = true;
    return writeFileAtomic(choiceFile(id), toJson(*choice));
}

Result<Choice> choose(const QString &image, const QString &snapshot, const QString &title, const QList<KnownVm> &vms)
{
    const QString real = QFileInfo(image).canonicalFilePath();
    const Result<ImageUse::Properties> properties = ImageUse::properties(real, {});
    if (!properties) {
        return fail(properties.error());
    }
    // The format of an image that a VM has is what its settings say, never what a guest wrote.
    QString format = properties->format;
    for (const KnownVm &vm : vms) {
        for (const DiskConfig &disk : vm.config ? vm.config->disks : QList<DiskConfig>()) {
            if (!disk.physical && QFileInfo(VmStore::resolvePath(vm.folder, disk.file)).canonicalFilePath() == real) {
                format = QemuImg::formatOf(disk);
            }
        }
    }
    if (format == "luks"_L1) {
        return fail(ErrorCode::Failure, i18n("This image is encrypted and does not belong to a virtual machine here. Import it first."));
    }
    if (const Result<QStringList> files = filesOf(real, format, vms); !files) {
        return fail(files.error());
    }
    if (const Status off = checkIsOff(real, vms); !off) {
        return fail(off.error());
    }
    return remember(Choice{.id = idFor(title, real, snapshot), .title = title, .image = real, .format = format, .snapshot = snapshot, .agreed = false});
}

Result<Choice> chooseDisk(const KnownVm &vm, const QString &diskId, const QString &snapshotId, const QList<KnownVm> &vms)
{
    const VmConfig &config = vm.validConfig();
    const auto disk = std::ranges::find(config.disks, diskId, &DiskConfig::id);
    if (disk == config.disks.cend()) {
        return fail(ErrorCode::NotFound, i18n("%1 has no disk %2.", config.name, diskId));
    }
    if (disk->physical) {
        return fail(ErrorCode::Failure, i18n("%1 is a whole disk of this computer. Dolphin shows its files itself, when the virtual machine is off.", diskId));
    }
    QString title = u"%1 %2"_s.arg(config.name, diskId);
    QString tag;
    if (!snapshotId.isEmpty()) {
        const Result<SnapshotIndex> index = Snapshots::list(vm.folder);
        const Result<Snapshot> snapshot = index ? index->lookUp(snapshotId) : fail(index.error());
        if (!snapshot) {
            return fail(snapshot.error());
        }
        title += u' ' + snapshot->name;
        tag = Snapshots::tagOf(snapshot->id);
    }
    return choose(VmStore::resolvePath(vm.folder, disk->file), tag, title, vms);
}

QString warning(const Choice &choice)
{
    return i18n(
        "The kernel of this computer reads the files in %1. An image that somebody prepared for it could attack this computer that way, so only "
        "go on when you trust where it comes from.\n\nNothing on the disk is changed. While the files are open, other programs of yours can see them too.",
        choice.title);
}

QString address(const Choice &choice)
{
    return u"vmfiles:/%1/"_s.arg(choice.id);
}

// ---------------------------------------------------------------------------------------
// While it is used
// ---------------------------------------------------------------------------------------

QString inUseFile(const QString &id)
{
    const Result<Room> room = Room::of(id);
    return room ? room->inUse() : QString();
}

QString sessionFile(const QString &id)
{
    const Result<Room> room = Room::of(id);
    return room ? room->session() : QString();
}

Status checkComputer()
{
    QStringList missing;
    if (Paths::nbdBinary().isEmpty() || Paths::storageDaemonBinary().isEmpty()) {
        missing.append(i18n("qemu-nbd and qemu-storage-daemon, which belong to QEMU"));
    }
    if (QStandardPaths::findExecutable(u"fusermount3"_s).isEmpty()) {
        missing.append(i18n("fusermount3, from FUSE 3"));
    }
    if (!missing.isEmpty()) {
        return fail(ErrorCode::Preflight, i18n("Something is missing to look at the files of a disk."), missing);
    }
    if (!HostSetup::isFuseShared()) {
        return fail(ErrorCode::Preflight,
                    i18n("UDisks may not use the disk yet. An administrator has to allow it once."),
                    {i18n("This does it: plasma-vm files allow"), i18n("Or, as root: %1", HostSetup::shareFuseCommand())});
    }
    return {};
}

Result<QList<View>> open(const QString &id, const QList<KnownVm> &vms)
{
    const Result<Choice> choice = find(id);
    const Result<Room> room = Room::of(id);
    if (!choice || !room) {
        return fail(choice ? room.error() : choice.error());
    }
    if (!choice->agreed) {
        return fail(ErrorCode::WrongState, i18n("Nobody agreed yet to open %1.", choice->title), {warning(*choice)});
    }
    if (!QDir().mkpath(room->socketFolder())
        || !QFile::setPermissions(room->dir.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", room->socketFolder()));
    }
    const Result<FolderLock> lock = FolderLock::acquire(room->dir.path(), UnitTimeoutMs);
    if (!lock) {
        return fail(lock.error());
    }
    if (isActive(id)) {
        if (const Result<UnitState> image = Systemd::state(imageUnitOf(id)); image && *image == UnitState::Active) {
            return viewsOf(*room);
        }
        if (const Status ended = end(id); !ended) {
            return fail(ended.error());
        }
    }

    if (const Status ready = checkComputer(); !ready) {
        return fail(ready.error());
    }
    if (const Status off = checkIsOff(choice->image, vms); !off) {
        return fail(off.error());
    }
    const Result<QStringList> files = filesOf(choice->image, choice->format, vms);
    if (!files) {
        return fail(files.error());
    }
    // Asks for the password of an encrypted one.
    const QList<ImageUse::User> users = ImageUse::usersOf(choice->image, vms);
    for (const ImageUse::User &user : users) {
        const auto vm = std::ranges::find(vms, user.folder, &KnownVm::folder);
        if (choice->format == QemuImg::EncryptedFormat && vm != vms.cend()) {
            if (const Status opens = EncryptedDisks::checkImage(choice->image, vm->validConfig()); !opens) {
                return fail(opens.error());
            }
            break;
        }
    }
    (void)cleanUp(id, true);
    removeOldLayers();

    std::shared_ptr<SecretFile> key;
    const Result<UnitSpec> image = imageUnit(*choice, *room, *files, &key);
    if (!image) {
        return fail(image.error());
    }
    UnitSpec spec;
    spec.name = unitOf(id);
    spec.description = i18n("Files of %1", choice->title);
    spec.execStart = {Paths::cliBinary(), u"internal"_s, u"browse"_s, id};
    spec.execStop = {Paths::cliBinary(), u"internal"_s, u"browse-end"_s, id};
    spec.execStopPost = spec.execStop;
    spec.notifies = true;
    spec.companions = {*image};
    spec.environment = HostUse::unitEnvironment();
    spec.slice = u"app-plasmavm.slice"_s;
    const QDateTime startTime = QDateTime::currentDateTime().addSecs(-1);
    if (const Status started = Systemd::startTransient(spec, UnitTimeoutMs); !started) {
        QStringList details = Systemd::journalTail(imageUnitOf(id), startTime, 5) + Systemd::journalTail(unitOf(id), startTime, 5);
        if (details.isEmpty()) {
            details = QStringList{started.error().fullText()};
        }
        return fail(ErrorCode::Failure, i18n("The disk %1 could not be opened.", choice->title), details);
    }
    return viewsOf(*room);
}

Result<QString> reach(const QString &id, int number, const std::optional<Key> &key)
{
    const Result<Room> room = Room::of(id);
    if (!room) {
        return fail(room.error());
    }
    if (!isActive(id)) {
        return fail(ErrorCode::WrongState, i18n("The disk is not open any more."));
    }
    const Result<FolderLock> lock = FolderLock::acquire(room->dir.path(), UnitTimeoutMs);
    if (!lock) {
        return fail(lock.error());
    }
    const Result<QList<View>> views = viewsOf(*room);
    if (!views) {
        return fail(views.error());
    }
    const auto view = std::ranges::find_if(*views, [number](const View &candidate) {
        return candidate.part.number == number;
    });
    if (view == views->cend()) {
        return fail(ErrorCode::NotFound, i18n("The disk has no partition %1.", number));
    }
    if (!view->mountPoint.isEmpty()) {
        return view->mountPoint;
    }
    const bool encrypted = PartitionTable::isEncrypted(view->part.content);
    if (!encrypted && !PartitionTable::isMountable(view->part.content)) {
        return fail(ErrorCode::Failure, i18n("The files in partition %1 cannot be shown: %2.", number, PartitionTable::nameOf(view->part.content)));
    }
    if (encrypted && !key) {
        return fail(ErrorCode::Password, i18n("Partition %1 is encrypted with %2.", number, PartitionTable::nameOf(view->part.content)));
    }

    QList<Opened> session = readSession(*room);
    auto opened = std::ranges::find(session, number, &Opened::part);
    if (opened == session.end()) {
        session.append(Opened{.part = number, .loop = {}, .clear = {}, .mountPoint = {}});
        opened = std::prev(session.end());
    }
    const auto save = [&room, &session] {
        return writeSession(*room, session);
    };
    if (opened->loop.isEmpty()) {
        QFile disk(room->disk());
        if (!disk.open(QIODevice::ReadWrite | QIODevice::Unbuffered)) {
            return fail(ErrorCode::Io, i18n("The disk cannot be read: %1", disk.errorString()));
        }
        const Result<QString> loop = Udisks::setUpLoop(disk.handle(), view->part.offset, view->part.size);
        if (!loop) {
            return fail(loop.error());
        }
        opened->loop = *loop;
        if (const Status saved = save(); !saved) {
            (void)Udisks::removeLoop(*loop);
            return fail(saved.error());
        }
        // Its functions are there after UDisks has looked at it.
        (void)Udisks::contentOf(*loop);
    }
    QString device = opened->loop;
    if (encrypted) {
        if (opened->clear.isEmpty()) {
            const Result<QString> clear = Udisks::unlock(opened->loop, key->secret, key->isFile);
            if (!clear) {
                return fail(clear.error());
            }
            opened->clear = *clear;
            if (const Status saved = save(); !saved) {
                (void)Udisks::lock(opened->loop);
                return fail(saved.error());
            }
        }
        device = opened->clear;
        // What was hidden until now can be something that this computer would start by itself (BRW-27).
        const QString content = Udisks::contentOf(device);
        if (content.isEmpty() || content.endsWith("_member"_L1) || content == "swap"_L1 || content.startsWith("crypto_"_L1)) {
            (void)Udisks::lock(opened->loop);
            opened->clear.clear();
            (void)save();
            return fail(ErrorCode::Failure,
                        content.isEmpty() ? i18n("There is no file system in partition %1 that this computer knows.", number)
                                          : i18n("The files in partition %1 cannot be shown: %2.", number, content));
        }
    }
    const QString content = Udisks::contentOf(device);
    if ((content == "btrfs"_L1 || content == "xfs"_L1) && Udisks::isTwin(device)) {
        return fail(ErrorCode::Busy,
                    i18n("A copy of the file system in partition %1 is open already, and the kernel would mix up the two. Close that one first.", number));
    }
    const Result<QString> folder = Udisks::mount(device);
    if (!folder) {
        return fail(folder.error());
    }
    opened->mountPoint = *folder;
    if (const Status saved = save(); !saved) {
        (void)Udisks::unmount(device, true);
        return fail(saved.error());
    }
    return folder;
}

Status end(const QString &id)
{
    const Result<Room> room = Room::of(id);
    return room ? Systemd::stop(unitOf(id), UnitTimeoutMs) : fail(room.error());
}

QList<Choice> active()
{
    QList<Choice> choices;
    const Result<QString> base = Paths::runtimeBaseDir();
    const QStringList ids = base ? QDir(*base + u"/browse"_s).entryList(QDir::Dirs | QDir::NoDotAndDotDot) : QStringList();
    for (const QString &id : ids) {
        if (const Result<Choice> choice = find(id); choice && isActive(id)) {
            choices.append(*choice);
        }
    }
    return choices;
}

QList<Choice> activeFor(const KnownVm &vm)
{
    QList<Choice> choices = active();
    choices.removeIf([&vm](const Choice &choice) {
        return std::ranges::none_of(vm.validConfig().disks, [&](const DiskConfig &disk) {
            return !disk.physical && QFileInfo(VmStore::resolvePath(vm.folder, disk.file)).canonicalFilePath() == choice.image;
        });
    });
    return choices;
}

Status makeRoom(const KnownVm &vm)
{
    const QList<Choice> choices = activeFor(vm);
    for (const Choice &choice : choices) {
        const Error open{ErrorCode::FilesOpen,
                         i18n("The files of %1 are open, in Dolphin or another program.", choice.title),
                         {i18n("Close them there first, or with: %1", u"plasma-vm files end"_s)}};
        const int inUse = ::open(QFile::encodeName(inUseFile(choice.id)).constData(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        // The unit looks for a moment whether it is free.
        constexpr int Patience = 500;
        const bool isFree = waitFor(
            Patience,
            [inUse] {
                return ::flock(inUse, LOCK_EX | LOCK_NB) == 0;
            },
            [] {
                return false;
            });
        const Status given = isFree ? cleanUp(choice.id, false) : fail(open);
        const Status ended = given ? end(choice.id) : fail(open);
        ::close(inUse);
        if (!ended) {
            return ended;
        }
    }
    return {};
}

Status endFor(const KnownVm &vm)
{
    const QList<Choice> choices = activeFor(vm);
    for (const Choice &choice : choices) {
        if (const Status ended = end(choice.id); !ended) {
            return ended;
        }
    }
    return {};
}

// ---------------------------------------------------------------------------------------
// The unit
// ---------------------------------------------------------------------------------------

int serve(const QString &id)
{
    const Result<Room> room = Room::of(id);
    if (!room) {
        logLine(room.error().fullText());
        return 1;
    }
    const auto imageIsLost = [&id] {
        const Result<UnitState> state = Systemd::state(imageUnitOf(id));
        return !state || *state == UnitState::Absent || *state == UnitState::Failed || *state == UnitState::Inactive;
    };
    const auto socketIsThere = [&room] {
        return QFileInfo::exists(room->socket());
    };
    if (!waitFor(ImageTimeoutMs, socketIsThere, imageIsLost)) {
        logLine(i18n("QEMU could not open the image."));
        return 1;
    }
    const QString layer = layerFile(id);
    QFile::remove(layer);
    // The size comes from the image. What is in the layer goes when browsing ends (BRW-7).
    const Result<ProcessOutput> made = QDir().mkpath(layerFolder())
        ? runProcess(Paths::qemuImgBinary(),
                     {u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, u"-F"_s, u"raw"_s, u"-b"_s, u"nbd+unix:///disk?socket="_s + room->socket(), layer})
        : fail(ErrorCode::Io, i18n("Cannot create the folder %1.", layerFolder()));
    if (!made || made->exitCode != 0) {
        logLine(made ? QString::fromLocal8Bit(made->standardError) : made.error().fullText());
        return 1;
    }
    if (QFile disk(room->disk()); !disk.open(QIODevice::WriteOnly)) {
        logLine(disk.errorString());
        return 1;
    }
    QProcess daemon;
    daemon.setProcessChannelMode(QProcess::ForwardedChannels);
    daemon.start(Paths::storageDaemonBinary(), diskArguments(*room, layer));
    const auto diskIsThere = [&room] {
        return QFileInfo(room->disk()).size() > 0;
    };
    const auto daemonIsLost = [&daemon] {
        return daemon.waitForFinished(1) || daemon.state() == QProcess::NotRunning;
    };
    if (!daemon.waitForStarted() || !waitFor(ImageTimeoutMs, diskIsThere, daemonIsLost)) {
        logLine(i18n("QEMU could not show the disk."));
        return 1;
    }
    Systemd::notifyReady();

    const int inUse = ::open(QFile::encodeName(room->inUse()).constData(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    qint64 last = QDateTime::currentSecsSinceEpoch();
    const qint64 most = idleSeconds();
    while (!daemon.waitForFinished(static_cast<int>(std::clamp<qint64>(most * 1000 / 4, 200, 15000)))) {
        if (imageIsLost()) {
            logLine(i18n("QEMU does not read the image any more."));
            break;
        }
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        if (::flock(inUse, LOCK_EX | LOCK_NB) != 0) {
            last = now;
            continue;
        }
        struct stat data{};
        if (::fstat(inUse, &data) == 0) {
            last = std::max(last, std::min<qint64>(data.st_mtim.tv_sec, now));
        }
        // It stays locked while things are given back, so that nobody begins in between.
        if (now - last >= most) {
            if (cleanUp(id, false)) {
                break;
            }
            // Another program has a folder of it open.
            last = now;
        }
        (void)::flock(inUse, LOCK_UN);
    }
    ::close(inUse);
    return 0;
}

Status cleanUp(const QString &id, bool force)
{
    const Result<Room> room = Room::of(id);
    if (!room) {
        return fail(room.error());
    }
    QList<Opened> session = readSession(*room);
    std::optional<Error> problem;
    for (Opened &part : session) {
        const QString device = part.clear.isEmpty() ? part.loop : part.clear;
        const Status unmounted = part.mountPoint.isEmpty() ? Status() : Udisks::unmount(device, force);
        if (!unmounted) {
            problem = unmounted.error();
            continue;
        }
        part.mountPoint.clear();
        if (const Status locked = part.clear.isEmpty() ? Status() : Udisks::lock(part.loop); !locked) {
            problem = locked.error();
            continue;
        }
        part.clear.clear();
        if (const Status removed = part.loop.isEmpty() ? Status() : Udisks::removeLoop(part.loop); !removed) {
            problem = removed.error();
            continue;
        }
        part.loop.clear();
    }
    session.removeIf([](const Opened &part) {
        return part.loop.isEmpty();
    });
    if (QFileInfo::exists(room->session())) {
        (void)writeSession(*room, session);
    }
    if (problem) {
        return fail(*problem);
    }
    if (force) {
        // Only there after a crash; otherwise QEMU does it.
        (void)runProcess(QStandardPaths::findExecutable(u"fusermount3"_s), {u"-u"_s, u"-z"_s, u"-q"_s, room->disk()});
        for (const QString &file : {room->disk(), room->socket(), room->session(), layerFile(id)}) {
            QFile::remove(file);
        }
    }
    return {};
}

} // namespace PlasmaVm::Browsing
