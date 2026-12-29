// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "filesworker.h"

#include "vmquery.h"

#include <KFormat>
#include <KIO/AuthInfo>
#include <KIO/UDSEntry>
#include <KLocalizedString>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeDatabase>
#include <QProcess>

#include <algorithm>
#include <sys/stat.h>
#include <utility>

using namespace Qt::StringLiterals;
using KIO::WorkerResult;

namespace PlasmaVm
{

namespace
{

/// So that KIO finds the protocol.
class VmFilesPlugin : public QObject
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.kde.kio.worker.vmfiles" FILE "filesworker.json")
};

/// What `plasma-vm` ends with when it needs a password or a key.
constexpr int NeedsKey = 20;
constexpr qint64 PieceBytes = 256LL * 1024;
/// Somebody may be asked for the password of an administrator meanwhile.
constexpr int LongestRunMs = 200000;

/// An error with a text of its own.
WorkerResult said(const QString &text)
{
    return WorkerResult::fail(KIO::ERR_WORKER_DEFINED, text);
}

WorkerResult failure(const Error &error, const QUrl &url)
{
    return error.code == ErrorCode::NotFound ? WorkerResult::fail(KIO::ERR_DOES_NOT_EXIST, url.toDisplayString()) : said(error.message);
}

KIO::UDSEntry folder(const QString &name, const QString &shown, const QString &icon)
{
    KIO::UDSEntry entry;
    entry.fastInsert(KIO::UDSEntry::UDS_NAME, name);
    entry.fastInsert(KIO::UDSEntry::UDS_FILE_TYPE, S_IFDIR);
    entry.fastInsert(KIO::UDSEntry::UDS_ACCESS, 0500);
    entry.fastInsert(KIO::UDSEntry::UDS_MIME_TYPE, u"inode/directory"_s);
    if (!shown.isEmpty()) {
        entry.fastInsert(KIO::UDSEntry::UDS_DISPLAY_NAME, shown);
    }
    if (!icon.isEmpty()) {
        entry.fastInsert(KIO::UDSEntry::UDS_ICON_NAME, icon);
    }
    return entry;
}

KIO::UDSEntry entryFrom(const GuestFiles::Entry &file, const QString &name)
{
    KIO::UDSEntry entry;
    entry.fastInsert(KIO::UDSEntry::UDS_NAME, name);
    // A link counts as what it leads to, with its target beside it, as for the files of this computer.
    const quint32 mode = file.isLink() && file.targetMode != 0 ? file.targetMode : file.mode;
    entry.fastInsert(KIO::UDSEntry::UDS_FILE_TYPE, mode & S_IFMT);
    entry.fastInsert(KIO::UDSEntry::UDS_ACCESS, mode & 07777U);
    entry.fastInsert(KIO::UDSEntry::UDS_SIZE, file.size);
    entry.fastInsert(KIO::UDSEntry::UDS_MODIFICATION_TIME, file.modified);
    entry.fastInsert(KIO::UDSEntry::UDS_ACCESS_TIME, file.accessed);
    // The names of the users are the guest's; here the numbers would be somebody else.
    entry.fastInsert(KIO::UDSEntry::UDS_USER, QString::number(file.user));
    entry.fastInsert(KIO::UDSEntry::UDS_GROUP, QString::number(file.group));
    if (file.isLink()) {
        entry.fastInsert(KIO::UDSEntry::UDS_LINK_DEST, GuestFiles::shownName(file.target));
    }
    return entry;
}

} // namespace

FilesWorker::FilesWorker(const QByteArray &pool, const QByteArray &app)
    : WorkerBase(QByteArrayLiteral("vmfiles"), pool, app)
{
}

// ---------------------------------------------------------------------------------------
// What plasma-vm does
// ---------------------------------------------------------------------------------------

FilesWorker::Run FilesWorker::run(const QStringList &arguments, const QByteArray &input)
{
    if (Query::tool().isEmpty()) {
        return Run{-1, {}, i18n("plasma-virtual-machines is not installed.")};
    }
    QProcess process;
    process.start(Query::tool(), QStringList{u"internal"_s} + arguments);
    process.write(input);
    process.closeWriteChannel();
    QElapsedTimer time;
    time.start();
    while (!process.waitForFinished(200) && process.state() != QProcess::NotRunning) {
        if (wasKilled() || time.hasExpired(LongestRunMs)) {
            process.terminate();
            if (!process.waitForFinished(2000)) {
                process.kill();
                process.waitForFinished(2000);
            }
            return Run{-1, {}, i18n("plasma-vm did not answer in time.")};
        }
    }
    QString problem = QString::fromUtf8(process.readAllStandardError()).trimmed();
    if (problem.startsWith("plasma-vm: "_L1)) {
        problem.remove(0, 11);
    }
    if (process.exitStatus() != QProcess::NormalExit || problem.isEmpty()) {
        problem = i18n("plasma-vm gave no answer.");
    }
    return Run{process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1, process.readAllStandardOutput(), problem};
}

FilesWorker::Answer<FilesWorker::Run>
FilesWorker::runWithKey(const QStringList &arguments, const QString &option, const QString &question, const QUrl &url, bool hasEmptyKey)
{
    Run done = run(arguments);
    if (done.code == NeedsKey && hasEmptyKey) {
        // BitLocker can have its key on the disk; then any answer opens it (BRW-22).
        done = run(arguments + QStringList{option}, QByteArrayLiteral("-"));
    }
    QString error;
    while (done.code == NeedsKey) {
        KIO::AuthInfo info;
        info.url = url;
        info.caption = i18nc("@title:window", "Encrypted Disk");
        info.prompt = question;
        info.username = i18n("Encrypted");
        info.readOnly = true;
        info.keepPassword = false;
        if (const int refused = openPasswordDialog(info, error); refused != 0) {
            return std::unexpected(WorkerResult::fail(refused, url.toDisplayString()));
        }
        done = run(arguments + QStringList{option}, info.password.toUtf8());
        error = done.problem;
    }
    if (done.code != 0) {
        return std::unexpected(said(done.problem));
    }
    return done;
}

QByteArray FilesWorker::stampOf(const Disk &disk)
{
    struct stat data{};
    if (disk.sessionFile.isEmpty() || ::stat(QFile::encodeName(disk.sessionFile).constData(), &data) != 0) {
        return {};
    }
    return QByteArray::number(static_cast<qulonglong>(data.st_ino)) + ' ' + QByteArray::number(static_cast<qlonglong>(data.st_mtim.tv_sec)) + ' '
        + QByteArray::number(static_cast<qlonglong>(data.st_mtim.tv_nsec));
}

FilesWorker::Answer<FilesWorker::Disk *> FilesWorker::diskFor(const QUrl &url, const FilesAddress &place)
{
    const Answer<Run> done = runWithKey({u"files-open"_s, place.disk},
                                        u"--password-stdin"_s,
                                        i18n("The disk of the virtual machine is encrypted. Its password is the one that starts the virtual machine."),
                                        url,
                                        false);
    if (!done) {
        return std::unexpected(done.error());
    }
    const QJsonObject answer = QJsonDocument::fromJson(done->output).object();
    Disk disk;
    disk.title = answer.value("title"_L1).toString();
    disk.lockFile = answer.value("inUse"_L1).toString();
    disk.sessionFile = answer.value("session"_L1).toString();
    if (disk.lockFile.isEmpty()) {
        return std::unexpected(said(i18n("plasma-vm gave no answer.")));
    }
    const QJsonArray partitions = answer.value("partitions"_L1).toArray();
    for (const auto &value : partitions) {
        const QJsonObject part = value.toObject();
        const auto size = static_cast<qint64>(part.value("sizeBytes"_L1).toDouble());
        const QString name = part.value("name"_L1).toString();
        const QString about =
            i18nc("the kind of a file system and its size", "%1, %2", part.value("content"_L1).toString(), KFormat().formatByteSize(static_cast<double>(size)));
        const int number = part.value("number"_L1).toInt();
        disk.partitions.append(Partition{.number = number,
                                         .title = name.isEmpty() ? i18nc("a partition: number (kind, size)", "%1 (%2)", number, about)
                                                                 : i18nc("a partition: number, name (kind, size)", "%1 %2 (%3)", number, name, about),
                                         .size = size,
                                         .encrypted = part.value("encrypted"_L1).toBool(),
                                         .readable = part.value("readable"_L1).toBool()});
    }
    if (const auto known = m_disks.constFind(place.disk); known != m_disks.cend() && !known->stamp.isEmpty() && known->stamp == stampOf(disk)) {
        disk.stamp = known->stamp;
        disk.folders = known->folders;
    }
    return &*m_disks.insert(place.disk, disk);
}

FilesWorker::Answer<GuestFiles::Root> FilesWorker::rootFor(const QUrl &url, const FilesAddress &place)
{
    // While this is locked nothing ends. What was known counts as long as nothing changed since.
    auto known = m_disks.find(place.disk);
    if (known != m_disks.end()) {
        m_use.emplace(known->lockFile);
        if (known->stamp.isEmpty() || known->stamp != stampOf(*known) || !known->folders.contains(place.part)) {
            m_use.reset();
            known = m_disks.end();
        }
    }
    if (known == m_disks.end()) {
        const Answer<Disk *> disk = diskFor(url, place);
        if (!disk) {
            return std::unexpected(disk.error());
        }
        known = m_disks.find(place.disk);
        m_use.emplace(known->lockFile);
        const auto part = std::ranges::find(known->partitions, place.part, &Partition::number);
        if (part == known->partitions.cend()) {
            return std::unexpected(WorkerResult::fail(KIO::ERR_DOES_NOT_EXIST, url.toDisplayString()));
        }
        const Answer<Run> done = runWithKey({u"files-reach"_s, place.disk, QString::number(place.part)},
                                            u"--key"_s,
                                            i18n("The partition %1 is encrypted. Type its passphrase, password or recovery key.", part->title),
                                            url,
                                            part->encrypted);
        if (!done) {
            return std::unexpected(done.error());
        }
        known->folders.insert(place.part, QJsonDocument::fromJson(done->output).object().value("folder"_L1).toString());
        known->stamp = stampOf(*known);
    }
    Result<GuestFiles::Root> root = GuestFiles::Root::open(known->folders.value(place.part));
    if (!root) {
        m_disks.erase(known);
        return std::unexpected(said(root.error().message));
    }
    return std::move(*root);
}

// ---------------------------------------------------------------------------------------
// What a program asks
// ---------------------------------------------------------------------------------------

WorkerResult FilesWorker::listDir(const QUrl &url)
{
    const std::optional<FilesAddress> place = FilesAddress::from(url);
    if (!place) {
        return WorkerResult::fail(KIO::ERR_DOES_NOT_EXIST, url.toDisplayString());
    }
    if (place->disk.isEmpty()) {
        return said(i18n("Choose \"Browse Files\" in the menu of a virtual machine or a disk image."));
    }
    const auto free = qScopeGuard([this] {
        m_use.reset();
    });
    if (place->part < 0) {
        const Answer<Disk *> disk = diskFor(url, *place);
        if (!disk) {
            return disk.error();
        }
        KIO::UDSEntryList entries{folder(u"."_s, {}, {})};
        for (const Partition &part : std::as_const((*disk)->partitions)) {
            if (part.readable) {
                entries.append(folder(QString::number(part.number), part.title, part.encrypted ? u"drive-harddisk-encrypted"_s : u"drive-harddisk"_s));
            }
        }
        if (entries.size() == 1) {
            return said(i18n("There is nothing on this disk that can be shown."));
        }
        listEntries(entries);
        return WorkerResult::pass();
    }
    const Answer<GuestFiles::Root> root = rootFor(url, *place);
    if (!root) {
        return root.error();
    }
    const Result<QList<GuestFiles::Entry>> files = root->list(place->path);
    if (!files) {
        return failure(files.error(), url);
    }
    KIO::UDSEntryList entries{folder(u"."_s, {}, {})};
    entries.reserve(files->size() + 1);
    for (const GuestFiles::Entry &file : *files) {
        entries.append(entryFrom(file, GuestFiles::shownName(file.name)));
    }
    listEntries(entries);
    return WorkerResult::pass();
}

WorkerResult FilesWorker::stat(const QUrl &url)
{
    const std::optional<FilesAddress> place = FilesAddress::from(url);
    if (!place) {
        return WorkerResult::fail(KIO::ERR_DOES_NOT_EXIST, url.toDisplayString());
    }
    // The folder of a disk or a partition is there without opening it.
    if (place->part < 0 || place->path.isEmpty()) {
        const auto known = m_disks.constFind(place->disk);
        const QString name = place->part < 0 ? (place->disk.isEmpty() ? u"."_s : place->disk) : QString::number(place->part);
        statEntry(folder(name, place->part < 0 && known != m_disks.cend() ? known->title : QString(), u"drive-harddisk"_s));
        return WorkerResult::pass();
    }
    const auto free = qScopeGuard([this] {
        m_use.reset();
    });
    const Answer<GuestFiles::Root> root = rootFor(url, *place);
    if (!root) {
        return root.error();
    }
    const Result<GuestFiles::Entry> file = root->look(place->path);
    if (!file) {
        return failure(file.error(), url);
    }
    statEntry(entryFrom(*file, GuestFiles::shownName(file->name)));
    return WorkerResult::pass();
}

WorkerResult FilesWorker::open(const QUrl &url, QIODevice::OpenMode mode)
{
    const std::optional<FilesAddress> place = FilesAddress::from(url);
    if (!place || place->part < 0 || place->path.isEmpty()) {
        return WorkerResult::fail(KIO::ERR_IS_DIRECTORY, url.toDisplayString());
    }
    if ((mode & (QIODevice::WriteOnly | QIODevice::Append | QIODevice::Truncate)) != 0) {
        return WorkerResult::fail(KIO::ERR_CANNOT_OPEN_FOR_WRITING, url.toDisplayString());
    }
    const Answer<GuestFiles::Root> root = rootFor(url, *place);
    Result<GuestFiles::OpenFile> file = root ? root->openFile(place->path) : fail(ErrorCode::Failure, {});
    struct stat data{};
    if (!file || ::fstat(file->descriptor(), &data) != 0) {
        m_use.reset();
        return root ? (file ? WorkerResult::fail(KIO::ERR_CANNOT_READ, url.toDisplayString()) : failure(file.error(), url)) : root.error();
    }
    m_open = std::move(*file);
    m_openSize = data.st_size;
    // KIO needs the kind of the file before anything else.
    const Result<QByteArray> start = m_open.read(4096);
    if (!start || !m_open.seek(0)) {
        (void)close();
        return WorkerResult::fail(KIO::ERR_CANNOT_READ, url.toDisplayString());
    }
    mimeType(QMimeDatabase().mimeTypeForFileNameAndData(url.fileName(), *start).name());
    totalSize(static_cast<KIO::filesize_t>(m_openSize));
    position(0);
    return WorkerResult::pass();
}

WorkerResult FilesWorker::read(KIO::filesize_t size)
{
    const Result<QByteArray> piece = m_open.read(static_cast<qint64>(std::min<KIO::filesize_t>(size, 16ULL * 1024 * 1024)));
    if (!piece) {
        return said(piece.error().message);
    }
    data(*piece);
    return WorkerResult::pass();
}

WorkerResult FilesWorker::seek(KIO::filesize_t offset)
{
    if (std::cmp_greater(offset, m_openSize) || !m_open.seek(static_cast<qint64>(offset))) {
        return WorkerResult::fail(KIO::ERR_CANNOT_SEEK, QString());
    }
    position(offset);
    return WorkerResult::pass();
}

WorkerResult FilesWorker::close()
{
    m_open = GuestFiles::OpenFile();
    m_use.reset();
    return WorkerResult::pass();
}

WorkerResult FilesWorker::get(const QUrl &url)
{
    if (const WorkerResult opened = open(url, QIODevice::ReadOnly); !opened.success()) {
        return opened;
    }
    const auto closed = qScopeGuard([this] {
        (void)close();
    });
    qint64 done = 0;
    while (!wasKilled()) {
        const Result<QByteArray> piece = m_open.read(PieceBytes);
        if (!piece) {
            return said(piece.error().message);
        }
        data(*piece);
        if (piece->isEmpty()) {
            break;
        }
        done += piece->size();
        processedSize(static_cast<KIO::filesize_t>(done));
    }
    return WorkerResult::pass();
}

WorkerResult FilesWorker::mimetype(const QUrl &url)
{
    if (const std::optional<FilesAddress> place = FilesAddress::from(url); place && place->path.isEmpty()) {
        mimeType(u"inode/directory"_s);
        return WorkerResult::pass();
    }
    const WorkerResult opened = open(url, QIODevice::ReadOnly);
    (void)close();
    return opened;
}

} // namespace PlasmaVm

extern "C" Q_DECL_EXPORT int kdemain(int argc, char **argv);
int kdemain(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    application.setApplicationName(u"kio_vmfiles"_s);
    if (argc != 4) {
        return 1;
    }
    PlasmaVm::FilesWorker worker(argv[2], argv[3]);
    worker.dispatchLoop();
    return 0;
}

#include "filesworker.moc"
