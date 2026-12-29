// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// The files in the disk of a VM that is off (CLI-30). The hidden commands are for the worker of Dolphin.

#include "common.h"

#include "browse/browsing.h"
#include "browse/guestfiles.h"
#include "host/hostsetup.h"
#include "password.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QLocale>

#include <algorithm>
#include <array>
#include <cstdio>
#include <expected>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

QString sizeText(qint64 bytes)
{
    return KFormat().formatByteSize(static_cast<double>(bytes));
}

/// A partition and what is in it.
struct Place {
    int part = -1;
    QByteArray path;
};

/// "2/etc/hosts", also with a slash in front. Nothing for the top.
Result<Place> placeFrom(const QString &text)
{
    QString rest = text;
    while (rest.startsWith(u'/')) {
        rest.remove(0, 1);
    }
    if (rest.isEmpty()) {
        return Place{};
    }
    bool ok = false;
    const int part = rest.section(u'/', 0, 0).toInt(&ok);
    if (!ok || part < 0) {
        return fail(ErrorCode::Usage, i18n("A path begins with the number of a partition, such as 2/etc. Without a path the partitions are listed."));
    }
    return Place{part, GuestFiles::nameFromShown(rest.section(u'/', 1))};
}

Result<Browsing::Choice> chooseFor(const Parsed &parsed, const World &world)
{
    const QString &reference = parsed.positional.at(0);
    const QList<KnownVm> &vms = world.discovery.vms;
    const Result<KnownVm> vm = findReadableVm(world, reference);
    if (!vm) {
        if (QFileInfo(reference).isFile()) {
            return Browsing::choose(QDir::cleanPath(QFileInfo(reference).absoluteFilePath()), {}, QFileInfo(reference).completeBaseName(), vms);
        }
        return fail(vm.error());
    }
    QStringList disks;
    for (const DiskConfig &disk : vm->validConfig().disks) {
        disks.append(disk.id);
    }
    QString disk = parsed.value(u"disk"_s);
    if (disk.isEmpty()) {
        if (disks.size() != 1) {
            return fail(ErrorCode::Usage,
                        disks.isEmpty() ? i18n("%1 has no disks.", vm->validConfig().name)
                                        : i18n("%1 has more than one disk. Choose one with --disk: %2", vm->validConfig().name, disks.join(u", "_s)));
        }
        disk = disks.constFirst();
    }
    return Browsing::chooseDisk(*vm, disk, parsed.value(u"snapshot"_s), vms);
}

struct OpenDisk {
    Browsing::Choice choice;
    QList<Browsing::View> views;
    std::unique_ptr<GuestFiles::Use> use;
};

/// Chooses, asks and opens; the start of each command that looks at files. An int is the code to end with.
std::expected<OpenDisk, int> openFor(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    const Result<Browsing::Choice> choice = world ? chooseFor(parsed, *world) : fail(world.error());
    if (!choice) {
        return std::unexpected(reportError(choice.error()));
    }
    if (!choice->agreed) {
        if (const int answer = confirm(parsed, Browsing::warning(*choice) + u"\n\n"_s + i18n("Open it?")); answer != Exit::Success) {
            return std::unexpected(answer);
        }
        if (const Status agreed = Browsing::agree(choice->id); !agreed) {
            return std::unexpected(reportError(agreed.error()));
        }
    }
    const Result<QList<Browsing::View>> views = Browsing::open(choice->id, world->discovery.vms);
    if (!views) {
        return std::unexpected(reportError(views.error()));
    }
    return OpenDisk{*choice, *views, std::make_unique<GuestFiles::Use>(Browsing::inUseFile(choice->id))};
}

/// Mounts a partition, and asks for its key when it needs one.
Result<QString> reachFor(const Parsed &parsed, const OpenDisk &disk, int part)
{
    std::optional<Browsing::Key> key;
    if (const QString file = parsed.value(u"key-file"_s); !file.isEmpty()) {
        constexpr qint64 LargestKey = 1024LL * 1024;
        QFile content(file);
        if (!content.open(QIODevice::ReadOnly) || content.size() > LargestKey) {
            return fail(ErrorCode::Io, i18n("The file with the key cannot be read: %1", file));
        }
        key = Browsing::Key{content.readAll(), true};
    }
    // BitLocker can have its key on the disk; then any answer opens it (BRW-22).
    const auto view = std::ranges::find_if(disk.views, [part](const Browsing::View &candidate) {
        return candidate.part.number == part;
    });
    const bool isBitLocker = view != disk.views.cend() && view->part.content == PartitionTable::Content::BitLocker;
    if (!key && isBitLocker) {
        if (Result<QString> open = Browsing::reach(disk.choice.id, part, Browsing::Key{"-", false}); open) {
            return open;
        }
    }
    Result<QString> folder = Browsing::reach(disk.choice.id, part, key);
    if (folder || folder.error().code != ErrorCode::Password || key) {
        return folder;
    }
    const Result<QString> typed = Password::askForKey(isBitLocker ? i18n("Recovery key or password of partition %1 (BitLocker):", part)
                                                                  : i18n("Passphrase of partition %1 (LUKS):", part));
    return typed ? Browsing::reach(disk.choice.id, part, Browsing::Key{typed->toUtf8(), false}) : fail(typed.error());
}

QString rightsText(const GuestFiles::Entry &entry)
{
    QString text = S_ISLNK(entry.mode) ? u"l"_s
        : S_ISDIR(entry.mode)          ? u"d"_s
        : S_ISREG(entry.mode)          ? u"-"_s
        : S_ISCHR(entry.mode)          ? u"c"_s
        : S_ISBLK(entry.mode)          ? u"b"_s
        : S_ISFIFO(entry.mode)         ? u"p"_s
        : S_ISSOCK(entry.mode)         ? u"s"_s
                                       : u"?"_s;
    constexpr QLatin1StringView Letters("rwxrwxrwx");
    for (int bit = 0; bit < 9; ++bit) {
        text += (entry.mode & (0400U >> static_cast<unsigned>(bit))) != 0 ? QChar(Letters.at(bit)) : u'-';
    }
    return text;
}

QJsonObject toJson(const Browsing::View &view)
{
    return QJsonObject{{u"number"_s, view.part.number},
                       {u"name"_s, view.part.name},
                       {u"sizeBytes"_s, view.part.size},
                       {u"content"_s, PartitionTable::nameOf(view.part.content)},
                       {u"encrypted"_s, PartitionTable::isEncrypted(view.part.content)},
                       {u"readable"_s, PartitionTable::isMountable(view.part.content) || PartitionTable::isEncrypted(view.part.content)}};
}

QJsonArray toJson(const QList<Browsing::View> &views)
{
    QJsonArray parts;
    for (const Browsing::View &view : views) {
        parts.append(toJson(view));
    }
    return parts;
}

int listParts(const Parsed &parsed, const OpenDisk &disk)
{
    if (parsed.json()) {
        printJson({{u"title"_s, disk.choice.title}, {u"partitions"_s, toJson(disk.views)}});
        return Exit::Success;
    }
    if (disk.views.isEmpty()) {
        out() << i18n("There is nothing on this disk that can be shown.") << u"\n"_s;
        return Exit::Success;
    }
    QList<QStringList> rows{{i18nc("column", "PARTITION"), i18nc("column", "SIZE"), i18nc("column", "CONTENT"), i18nc("column", "NAME")}};
    for (const Browsing::View &view : disk.views) {
        rows.append({QString::number(view.part.number), sizeText(view.part.size), PartitionTable::nameOf(view.part.content), view.part.name});
    }
    printTable(rows);
    return Exit::Success;
}

int runList(const Parsed &parsed)
{
    const Result<Place> place = placeFrom(parsed.positional.value(1));
    if (!place) {
        return reportError(place.error());
    }
    const std::expected<OpenDisk, int> disk = openFor(parsed);
    if (!disk) {
        return disk.error();
    }
    if (place->part < 0) {
        return listParts(parsed, *disk);
    }
    const Result<QString> folder = reachFor(parsed, *disk, place->part);
    const Result<GuestFiles::Root> root = folder ? GuestFiles::Root::open(*folder) : fail(folder.error());
    Result<QList<GuestFiles::Entry>> entries = root ? root->list(place->path) : fail(root.error());
    if (!entries) {
        return reportError(entries.error());
    }
    std::ranges::sort(*entries, {}, &GuestFiles::Entry::name);
    if (parsed.json()) {
        QJsonArray files;
        for (const GuestFiles::Entry &entry : std::as_const(*entries)) {
            files.append(QJsonObject{{u"name"_s, GuestFiles::shownName(entry.name)},
                                     {u"rights"_s, rightsText(entry)},
                                     {u"user"_s, static_cast<qint64>(entry.user)},
                                     {u"group"_s, static_cast<qint64>(entry.group)},
                                     {u"sizeBytes"_s, entry.size},
                                     {u"modified"_s, QDateTime::fromSecsSinceEpoch(entry.modified).toUTC().toString(Qt::ISODate)},
                                     {u"target"_s, GuestFiles::shownName(entry.target)}});
        }
        printJson({{u"files"_s, files}});
        return Exit::Success;
    }
    QList<QStringList> rows{{i18nc("column", "RIGHTS"),
                             i18nc("column, of a file", "OWNER"),
                             i18nc("column", "SIZE"),
                             i18nc("column, when a file was changed", "CHANGED"),
                             i18nc("column", "NAME")}};
    for (const GuestFiles::Entry &entry : std::as_const(*entries)) {
        rows.append({rightsText(entry),
                     u"%1:%2"_s.arg(entry.user).arg(entry.group),
                     entry.isFile() && !entry.isLink() ? sizeText(entry.size) : QString(),
                     QLocale().toString(QDateTime::fromSecsSinceEpoch(entry.modified), QLocale::ShortFormat),
                     GuestFiles::shownName(entry.name) + (entry.isLink() ? u" -> "_s + GuestFiles::shownName(entry.target) : QString())});
    }
    printTable(rows);
    return Exit::Success;
}

/// Copies out of a guest. What is not a file or a folder stays there: a link of a guest means something else here.
class Copier
{
public:
    explicit Copier(const GuestFiles::Root &root)
        : m_root(root)
    {
    }

    void copy(const QByteArray &path, const GuestFiles::Entry &entry, const QString &target)
    {
        if (S_ISDIR(entry.mode)) {
            copyFolder(path, entry, target);
        } else if (S_ISREG(entry.mode)) {
            copyFile(path, entry, target);
        } else {
            ++m_left;
        }
    }

    [[nodiscard]] int files() const
    {
        return m_files;
    }
    [[nodiscard]] int left() const
    {
        return m_left;
    }
    [[nodiscard]] const QList<Error> &errors() const
    {
        return m_errors;
    }

private:
    void copyFolder(const QByteArray &path, const GuestFiles::Entry &entry, const QString &target)
    {
        const Result<QList<GuestFiles::Entry>> inside = m_root.list(path);
        if (!inside) {
            m_errors.append(inside.error());
            return;
        }
        if (!QDir().mkdir(target)) {
            m_errors.append(Error{ErrorCode::Io, i18n("Cannot create the folder %1.", target), {}});
            return;
        }
        for (const GuestFiles::Entry &item : *inside) {
            copy(path + '/' + item.name, item, target + u'/' + GuestFiles::shownName(item.name));
        }
        setTimes(target, entry);
    }

    void copyFile(const QByteArray &path, const GuestFiles::Entry &entry, const QString &target)
    {
        const Result<GuestFiles::OpenFile> from = m_root.openFile(path);
        if (!from) {
            m_errors.append(from.error());
            return;
        }
        QFile to(target);
        if (!to.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Unbuffered)) {
            m_errors.append(Error{ErrorCode::Io, i18n("Cannot write %1: %2", target, to.errorString()), {}});
            return;
        }
        constexpr qint64 Piece = 1024LL * 1024;
        while (true) {
            const Result<QByteArray> piece = from->read(Piece);
            if (!piece || to.write(*piece) != piece->size()) {
                m_errors.append(piece ? Error{ErrorCode::Io, i18n("Cannot write %1: %2", target, to.errorString()), {}} : piece.error());
                // Half a file looks like a whole one.
                to.remove();
                return;
            }
            if (piece->isEmpty()) {
                break;
            }
        }
        to.close();
        ++m_files;
        setTimes(target, entry);
    }

    static void setTimes(const QString &target, const GuestFiles::Entry &entry)
    {
        const std::array<timespec, 2> times{timespec{entry.accessed, 0}, timespec{entry.modified, 0}};
        (void)::utimensat(AT_FDCWD, QFile::encodeName(target).constData(), times.data(), AT_SYMLINK_NOFOLLOW);
    }

    const GuestFiles::Root &m_root;
    QList<Error> m_errors;
    int m_files = 0;
    int m_left = 0;
};

int runCopy(const Parsed &parsed)
{
    const Result<Place> place = placeFrom(parsed.positional.at(1));
    if (!place || place->part < 0) {
        return reportError(place ? Error{ErrorCode::Usage, i18n("Say what to copy, such as 2/etc."), {}} : place.error());
    }
    const QFileInfo target(parsed.positional.at(2));
    if (!target.isDir()) {
        return reportError(Error{ErrorCode::NotFound, i18n("The folder %1 does not exist.", parsed.positional.at(2)), {}});
    }
    const std::expected<OpenDisk, int> disk = openFor(parsed);
    if (!disk) {
        return disk.error();
    }
    const Result<QString> folder = reachFor(parsed, *disk, place->part);
    const Result<GuestFiles::Root> root = folder ? GuestFiles::Root::open(*folder) : fail(folder.error());
    QByteArray path = place->path;
    while (path.endsWith('/')) {
        path.chop(1);
    }
    const Result<GuestFiles::Entry> entry = root ? root->look(path) : fail(root.error());
    if (!entry) {
        return reportError(entry.error());
    }
    const QString name = path.isEmpty() ? u"%1-%2"_s.arg(disk->choice.id).arg(place->part) : GuestFiles::shownName(entry->name);
    const QString to = QDir(target.absoluteFilePath()).filePath(name);
    if (QFileInfo::exists(to) || QFileInfo(to).isSymLink()) {
        return reportError(Error{ErrorCode::Failure, i18n("%1 exists already.", to), {}});
    }
    Copier copier(*root);
    copier.copy(path, *entry, to);
    for (const Error &error : copier.errors()) {
        (void)reportError(error);
    }
    out() << i18np("Copied 1 file to %2.", "Copied %1 files to %2.", copier.files(), to) << u"\n"_s;
    if (copier.left() > 0) {
        out() << i18np("One link or device was left out, because it only means something in the guest.",
                       "%1 links and devices were left out, because they only mean something in the guest.",
                       copier.left())
              << u"\n"_s;
    }
    return copier.errors().isEmpty() ? Exit::Success : Exit::Failure;
}

int runEnd(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    QList<Browsing::Choice> choices = Browsing::active();
    if (!parsed.positional.isEmpty()) {
        const QString image = QFileInfo(parsed.positional.at(0)).canonicalFilePath();
        const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
        if (!vm && image.isEmpty()) {
            return reportError(vm.error());
        }
        if (vm) {
            choices = Browsing::activeFor(*vm);
        } else {
            choices.removeIf([&image](const Browsing::Choice &choice) {
                return choice.image != image;
            });
        }
    }
    for (const Browsing::Choice &choice : std::as_const(choices)) {
        if (const Status ended = Browsing::end(choice.id); !ended) {
            return reportError(ended.error());
        }
        out() << i18n("The files of %1 are not open any more.", choice.title) << u"\n"_s;
    }
    if (choices.isEmpty()) {
        out() << i18n("No files are open.") << u"\n"_s;
    }
    return Exit::Success;
}

int runAllow(const Parsed & /*parsed*/)
{
    if (const Status shared = HostSetup::shareFuse(); !shared) {
        return reportError(shared.error());
    }
    out() << i18n("UDisks may use what programs of users show with FUSE.") << u"\n"_s;
    return Exit::Success;
}

// ---------------------------------------------------------------------------------------
// For the worker and the menu of Dolphin. They show the errors to the user, so those are in their language.
// ---------------------------------------------------------------------------------------

QJsonObject describe(const Browsing::Choice &choice)
{
    return QJsonObject{{u"id"_s, choice.id},
                       {u"title"_s, choice.title},
                       {u"address"_s, Browsing::address(choice)},
                       {u"agreed"_s, choice.agreed},
                       {u"warning"_s, Browsing::warning(choice)},
                       {u"needsAdministrator"_s, !HostSetup::isFuseShared()}};
}

/// The worker asks for a key or a password after this one.
int reportToWorker(const Error &error)
{
    constexpr int NeedsKey = 20;
    const int code = reportError(error);
    return error.code == ErrorCode::Password ? NeedsKey : code;
}

int runInternalChoose(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    const Result<Browsing::Choice> choice = world ? chooseFor(parsed, *world) : fail(world.error());
    if (!choice) {
        return reportError(choice.error());
    }
    printJson(describe(*choice));
    return Exit::Success;
}

int runInternalAgree(const Parsed &parsed)
{
    const Status agreed = Browsing::agree(parsed.positional.at(0));
    return agreed ? Exit::Success : reportError(agreed.error());
}

int runInternalOpen(const Parsed &parsed)
{
    const QString &id = parsed.positional.at(0);
    const Result<World> world = loadWorld();
    const Result<Browsing::Choice> choice = world ? Browsing::find(id) : fail(world.error());
    const Result<QList<Browsing::View>> views = choice ? Browsing::open(id, world->discovery.vms) : fail(choice.error());
    if (!views) {
        return reportToWorker(views.error());
    }
    printJson(
        {{u"title"_s, choice->title}, {u"inUse"_s, Browsing::inUseFile(id)}, {u"session"_s, Browsing::sessionFile(id)}, {u"partitions"_s, toJson(*views)}});
    return Exit::Success;
}

int runInternalReach(const Parsed &parsed)
{
    std::optional<Browsing::Key> key;
    if (parsed.isSet(u"key"_s)) {
        QFile input;
        constexpr qint64 LargestKey = 1024LL * 1024;
        if (!input.open(stdin, QIODevice::ReadOnly)) {
            return Exit::Failure;
        }
        key = Browsing::Key{input.read(LargestKey), false};
    }
    const Result<QString> folder = Browsing::reach(parsed.positional.at(0), parsed.positional.at(1).toInt(), key);
    if (!folder) {
        return reportToWorker(folder.error());
    }
    printJson({{u"folder"_s, *folder}});
    return Exit::Success;
}

int runInternalServe(const Parsed &parsed)
{
    return Browsing::serve(parsed.positional.at(0));
}

int runInternalEnd(const Parsed &parsed)
{
    const Status done = Browsing::cleanUp(parsed.positional.at(0), true);
    return done ? Exit::Success : reportError(done.error());
}

} // namespace

QList<CommandSpec> fileCommands()
{
    const OptionSpec disk{u"disk"_s, u"id"_s, i18n("The disk to look at, for a virtual machine with more than one.")};
    const OptionSpec snapshot{u"snapshot"_s, u"name"_s, i18n("The disk as it was in this snapshot.")};
    const OptionSpec keyFile{u"key-file"_s, u"file"_s, i18n("A file with the key of an encrypted partition, such as the .BEK file of BitLocker.")};
    return {
        CommandSpec{{u"files"_s, u"list"_s},
                    u"<vm|image> [<partition>/<path>]"_s,
                    1,
                    2,
                    i18n("List the partitions on the disk of a virtual machine that is off, or the files in one of them. Nothing is changed."),
                    {disk, snapshot, keyFile, yesOption(), jsonOption()},
                    runList},
        CommandSpec{{u"files"_s, u"copy"_s},
                    u"<vm|image> <partition>/<path> <folder>"_s,
                    3,
                    3,
                    i18n("Copy a file or a folder from the disk of a virtual machine that is off."),
                    {disk, snapshot, keyFile, yesOption()},
                    runCopy},
        CommandSpec{{u"files"_s, u"end"_s},
                    u"[<vm|image>]"_s,
                    0,
                    1,
                    i18n("Close the disks whose files are open. It happens by itself ten minutes after the last use."),
                    {},
                    runEnd},
        CommandSpec{{u"files"_s, u"allow"_s},
                    {},
                    0,
                    0,
                    i18n("Let UDisks open the disk of a virtual machine. Needed once. Asks for the password of an administrator."),
                    {},
                    runAllow},
        CommandSpec{{u"internal"_s, u"files-choose"_s}, u"<vm|image>"_s, 1, 1, {}, {disk, snapshot}, runInternalChoose, true},
        CommandSpec{{u"internal"_s, u"files-agree"_s}, u"<id>"_s, 1, 1, {}, {}, runInternalAgree, true},
        CommandSpec{{u"internal"_s, u"files-open"_s}, u"<id>"_s, 1, 1, {}, {}, runInternalOpen, true},
        CommandSpec{{u"internal"_s, u"files-reach"_s}, u"<id> <partition>"_s, 2, 2, {}, {OptionSpec{u"key"_s, {}, {}}}, runInternalReach, true},
        CommandSpec{{u"internal"_s, u"browse"_s}, u"<id>"_s, 1, 1, {}, {}, runInternalServe, true},
        CommandSpec{{u"internal"_s, u"browse-end"_s}, u"<id>"_s, 1, 1, {}, {}, runInternalEnd, true},
    };
}

} // namespace PlasmaVm::Cli
