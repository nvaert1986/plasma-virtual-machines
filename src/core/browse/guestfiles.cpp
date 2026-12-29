// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "browse/guestfiles.h"

#include <KLocalizedString>

#include <QFile>
#include <QStringDecoder>

#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::GuestFiles
{

namespace
{

std::unexpected<Error> failWith(int reason, const QByteArray &path)
{
    const QString name = path.isEmpty() ? u"/"_s : shownName(path);
    switch (reason) {
    case EACCES:
    case EPERM:
        return fail(ErrorCode::Io,
                    i18n("Only another user of the guest may read %1.", name),
                    {i18n("The rights of the guest count here too. Its own users can copy it to another place.")});
    case ENOENT:
    case ENOTDIR:
        return fail(ErrorCode::NotFound, i18n("The guest has no %1.", name));
    case ELOOP:
    case EXDEV:
        return fail(ErrorCode::NotFound, i18n("%1 is a link that leads nowhere inside this partition.", name));
    case EIO:
    case EUCLEAN:
    case EBADMSG:
        return fail(ErrorCode::Io, i18n("%1 cannot be read. The file system of the guest is damaged there.", name));
    default:
        return fail(ErrorCode::Io, i18n("%1 cannot be read: %2", name, QString::fromLocal8Bit(strerrordesc_np(reason))));
    }
}

Entry entryFrom(const struct stat &data)
{
    return Entry{.name = {},
                 .mode = data.st_mode,
                 .size = data.st_size,
                 .modified = data.st_mtim.tv_sec,
                 .accessed = data.st_atim.tv_sec,
                 .user = data.st_uid,
                 .group = data.st_gid,
                 .target = {},
                 .targetMode = 0};
}

QByteArray targetAt(int folder, const char *name)
{
    constexpr qsizetype Longest = 4096;
    QByteArray target(Longest, Qt::Uninitialized);
    const ssize_t length = ::readlinkat(folder, name, target.data(), static_cast<std::size_t>(target.size()));
    target.resize(std::max<ssize_t>(length, 0));
    return target;
}

int openBeneath(int folder, const QByteArray &path, int flags)
{
    open_how how{};
    how.flags = static_cast<quint64>(static_cast<unsigned>(flags) | static_cast<unsigned>(O_CLOEXEC));
    // An absolute link begins at the partition, as it does in the guest.
    how.resolve = RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS | RESOLVE_NO_XDEV;
    return static_cast<int>(::syscall(SYS_openat2, folder, path.isEmpty() ? "." : path.constData(), &how, sizeof(how)));
}

constexpr char Digits[] = "0123456789abcdef"; // NOLINT(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)

QString escaped(const QByteArray &bytes)
{
    QString text;
    for (const char byte : bytes) {
        const auto value = static_cast<quint8>(byte);
        text += u"\\x"_s + QLatin1Char(Digits[value >> 4U]) + QLatin1Char(Digits[value & 0x0fU]);
    }
    return text;
}

bool canBeShown(char32_t character)
{
    const QChar::Category category = QChar::category(character);
    return category != QChar::Other_Control && category != QChar::Other_Format && category != QChar::Other_Surrogate && category != QChar::Other_NotAssigned
        && category != QChar::Separator_Line && category != QChar::Separator_Paragraph;
}

int digit(QChar character)
{
    const qsizetype at = QLatin1StringView(Digits).indexOf(character);
    return character.isNull() ? -1 : static_cast<int>(at);
}

} // namespace

bool Entry::isFolder() const
{
    return S_ISDIR(isLink() ? targetMode : mode);
}

bool Entry::isFile() const
{
    return S_ISREG(isLink() ? targetMode : mode);
}

bool Entry::isLink() const
{
    return S_ISLNK(mode);
}

QString shownName(const QByteArray &name)
{
    QString shown;
    for (qsizetype at = 0; at < name.size();) {
        // One character of UTF-8 at a time, so that only what is wrong gets another form.
        qsizetype length = 1;
        const auto first = static_cast<quint8>(name.at(at));
        if (first >= 0xf0) {
            length = 4;
        } else if (first >= 0xe0) {
            length = 3;
        } else if (first >= 0xc0) {
            length = 2;
        }
        const QByteArray piece = name.sliced(at, std::min(length, name.size() - at));
        QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
        const QString text = decoder(piece);
        const QList<uint> characters = text.toUcs4();
        // "\x" itself has another meaning here.
        const bool isMark = first == '\\' && at + 1 < name.size() && name.at(at + 1) == 'x';
        if (!decoder.hasError() && characters.size() == 1 && !isMark && canBeShown(characters.constFirst())) {
            shown += text;
            at += piece.size();
        } else {
            shown += escaped(name.sliced(at, 1));
            ++at;
        }
    }
    return shown;
}

QByteArray nameFromShown(const QString &shown)
{
    QByteArray name;
    qsizetype from = 0;
    for (qsizetype at = shown.indexOf("\\x"_L1); at >= 0; at = shown.indexOf("\\x"_L1, from)) {
        name += shown.sliced(from, at - from).toUtf8();
        from = at;
        const int high = at + 3 < shown.size() ? digit(shown.at(at + 2)) : -1;
        const int low = at + 3 < shown.size() ? digit(shown.at(at + 3)) : -1;
        if (high >= 0 && low >= 0) {
            name += static_cast<char>((high * 16) + low);
            from += 4;
        } else {
            name += "\\x";
            from += 2;
        }
    }
    return name + shown.sliced(from).toUtf8();
}

Use::Use(const QString &lockFile)
    : m_file(::open(QFile::encodeName(lockFile).constData(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600))
{
    if (m_file >= 0) {
        (void)::flock(m_file, LOCK_SH);
    }
}

Use::~Use()
{
    if (m_file >= 0) {
        // The time from which it counts as not used.
        (void)::futimens(m_file, nullptr);
        ::close(m_file);
    }
}

OpenFile::OpenFile(int descriptor)
    : m_descriptor(descriptor)
{
}

OpenFile::~OpenFile()
{
    if (m_descriptor >= 0) {
        ::close(m_descriptor);
    }
}

OpenFile::OpenFile(OpenFile &&other) noexcept
    : m_descriptor(std::exchange(other.m_descriptor, -1))
{
}

OpenFile &OpenFile::operator=(OpenFile &&other) noexcept
{
    std::swap(m_descriptor, other.m_descriptor);
    return *this;
}

int OpenFile::descriptor() const
{
    return m_descriptor;
}

Result<QByteArray> OpenFile::read(qint64 most) const
{
    QByteArray data(most, Qt::Uninitialized);
    ssize_t count = 0;
    do {
        count = ::read(m_descriptor, data.data(), static_cast<std::size_t>(data.size()));
    } while (count < 0 && errno == EINTR);
    if (count < 0) {
        const int reason = errno;
        return fail(ErrorCode::Io, i18n("The file cannot be read any further: %1", QString::fromLocal8Bit(strerrordesc_np(reason))));
    }
    data.resize(count);
    return data;
}

Status OpenFile::seek(qint64 to) const
{
    if (::lseek(m_descriptor, to, SEEK_SET) < 0) {
        return fail(ErrorCode::Io, i18n("The file has no position %1.", to));
    }
    return {};
}

Root::Root(OpenFile folder)
    : m_folder(std::move(folder))
{
}

Result<Root> Root::open(const QString &mountPoint)
{
    OpenFile folder(::open(QFile::encodeName(mountPoint).constData(), O_PATH | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    if (folder.descriptor() < 0) {
        return fail(ErrorCode::Io, i18n("The files of the partition are not there any more: %1", mountPoint));
    }
    return Root(std::move(folder));
}

Result<OpenFile> Root::reach(const QByteArray &path, int flags) const
{
    if (path.contains('\0')) {
        return failWith(ENOENT, path);
    }
    OpenFile file(openBeneath(m_folder.descriptor(), path, flags));
    if (file.descriptor() < 0) {
        return failWith(errno, path);
    }
    return file;
}

Result<QList<Entry>> Root::list(const QByteArray &path) const
{
    Result<OpenFile> folder = reach(path, O_RDONLY | O_DIRECTORY);
    if (!folder) {
        return fail(folder.error());
    }
    // The stream closes its own copy.
    const std::unique_ptr<DIR, int (*)(DIR *)> stream(::fdopendir(::fcntl(folder->descriptor(), F_DUPFD_CLOEXEC, 0)), ::closedir);
    if (!stream) {
        return failWith(errno, path);
    }
    QList<Entry> entries;
    while (true) {
        errno = 0;
        const dirent *item = ::readdir(stream.get()); // NOLINT(concurrency-mt-unsafe): the stream is only used here
        if (item == nullptr) {
            break;
        }
        const char *name = static_cast<const char *>(item->d_name);
        if (qstrcmp(name, ".") == 0 || qstrcmp(name, "..") == 0) {
            continue;
        }
        if (entries.size() >= MaxEntries) {
            return fail(ErrorCode::Io, i18n("The folder %1 has too many files to show.", shownName(path)));
        }
        struct stat data{};
        // What cannot be looked at is shown too, without anything known about it.
        Entry entry = ::fstatat(folder->descriptor(), name, &data, AT_SYMLINK_NOFOLLOW) == 0 ? entryFrom(data) : Entry{};
        entry.name = name;
        if (entry.isLink()) {
            entry.target = targetAt(folder->descriptor(), name);
            const OpenFile behind(openBeneath(m_folder.descriptor(), path + '/' + entry.name, O_PATH));
            struct stat there{};
            if (behind.descriptor() >= 0 && ::fstat(behind.descriptor(), &there) == 0) {
                entry.targetMode = there.st_mode;
            }
        }
        entries.append(entry);
    }
    if (errno != 0) {
        return failWith(errno, path);
    }
    return entries;
}

Result<Entry> Root::look(const QByteArray &path) const
{
    const Result<OpenFile> file = reach(path, O_PATH | O_NOFOLLOW);
    struct stat data{};
    if (!file) {
        return fail(file.error());
    }
    if (::fstat(file->descriptor(), &data) != 0) {
        return failWith(errno, path);
    }
    Entry entry = entryFrom(data);
    entry.name = path.sliced(path.lastIndexOf('/') + 1);
    if (entry.isLink()) {
        entry.target = targetAt(file->descriptor(), "");
        struct stat there{};
        if (const Result<OpenFile> behind = reach(path, O_PATH); behind && ::fstat(behind->descriptor(), &there) == 0) {
            entry.targetMode = there.st_mode;
        }
    }
    return entry;
}

Result<OpenFile> Root::openFile(const QByteArray &path) const
{
    // Looked at before it is opened: opening a pipe or a device can do something.
    const Result<OpenFile> found = reach(path, O_PATH);
    if (!found) {
        return fail(found.error());
    }
    struct stat data{};
    if (::fstat(found->descriptor(), &data) != 0) {
        return failWith(errno, path);
    }
    if (!S_ISREG(data.st_mode)) {
        return fail(ErrorCode::Failure, i18n("%1 is not a file that can be opened.", shownName(path)));
    }
    const QByteArray same = "/proc/self/fd/" + QByteArray::number(found->descriptor());
    OpenFile file(::open(same.constData(), O_RDONLY | O_CLOEXEC | O_NOCTTY));
    if (file.descriptor() < 0) {
        return failWith(errno, path);
    }
    return file;
}

} // namespace PlasmaVm::GuestFiles
