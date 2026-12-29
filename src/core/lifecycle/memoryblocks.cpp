// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/memoryblocks.h"

#include "qemu/commandline.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::MemoryBlocks
{

namespace
{

QString errorText()
{
    return QString::fromLocal8Bit(std::strerror(errno));
}

/// The folder, which no other start or stop changes while this exists.
class Folder
{
public:
    /// Every user can write in /dev/shm, so what is there already has to be a folder of this user that nobody else
    /// can enter.
    static Result<Folder> open(bool make)
    {
        const QString path = Paths::memoryBlockDir();
        const QByteArray name = QFile::encodeName(path);
        if (make && mkdir(name.constData(), S_IRWXU) != 0 && errno != EEXIST) {
            return fail(ErrorCode::Io, i18n("Cannot create the folder %1: %2", path, errorText()));
        }
        Folder folder(::open(name.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        struct stat status{};
        if (folder.m_fd < 0 || fstat(folder.m_fd, &status) != 0) {
            return fail(ErrorCode::Io, i18n("Cannot open the folder %1: %2", path, errorText()));
        }
        if (status.st_uid != getuid() || (status.st_mode & static_cast<mode_t>(S_IRWXG | S_IRWXO)) != 0) {
            return fail(ErrorCode::Io, i18n("The folder %1 is not only yours, so no memory is shared through it. Remove it first.", path));
        }
        while (flock(folder.m_fd, LOCK_EX) != 0) {
            if (errno != EINTR) {
                return fail(ErrorCode::Io, i18n("Cannot open the folder %1: %2", path, errorText()));
            }
        }
        return folder;
    }

    Folder(Folder &&other) noexcept
        : m_fd(std::exchange(other.m_fd, -1))
    {
    }
    Folder(const Folder &) = delete;
    Folder &operator=(const Folder &) = delete;
    Folder &operator=(Folder &&) = delete;
    ~Folder()
    {
        if (m_fd >= 0) {
            close(m_fd);
        }
    }

    [[nodiscard]] int fd() const
    {
        return m_fd;
    }

private:
    explicit Folder(int fd)
        : m_fd(fd)
    {
    }
    int m_fd = -1;
};

/// The blocks that VMs have a link to, by name.
QSet<QString> usedNames()
{
    QSet<QString> names;
    const Result<QString> base = Paths::runtimeBaseDir();
    if (!base) {
        return names;
    }
    const QStringList vms = QDir(*base).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &vm : vms) {
        const QString target = QFile::symLinkTarget(CommandLine::memoryBlockLink(QDir(*base).filePath(vm)));
        if (!target.isEmpty()) {
            names.insert(QFileInfo(target).fileName());
        }
    }
    return names;
}

} // namespace

Status prepare(const MemoryBlockConfig &block, const QString &runtimeDir)
{
    const Result<Folder> folder = Folder::open(true);
    if (!folder) {
        return fail(folder.error());
    }
    const QString path = QDir(Paths::memoryBlockDir()).filePath(block.name);
    const QByteArray name = QFile::encodeName(block.name);
    const off_t size = static_cast<off_t>(block.sizeMiB) * 1024 * 1024;
    if (!usedNames().contains(block.name)) {
        // What an earlier VM left in it is of no use to this one.
        (void)unlinkat(folder->fd(), name.constData(), 0);
    }
    const int fd = openat(folder->fd(), name.constData(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (fd < 0) {
        return fail(ErrorCode::Io, i18n("Cannot create the shared memory %1: %2", path, errorText()));
    }
    struct stat status{};
    Status made;
    const bool isKnown = fstat(fd, &status) == 0;
    if (isKnown && status.st_size != 0 && status.st_size != size) {
        made = fail(ErrorCode::WrongState,
                    i18n("Another virtual machine uses the shared memory %1 with %2 MiB, and this one wants %3 MiB. Give both the same size.",
                         block.name,
                         status.st_size / (1024LL * 1024),
                         block.sizeMiB));
    } else if (!isKnown || ftruncate(fd, size) != 0) {
        made = fail(ErrorCode::Io, i18n("Cannot create the shared memory %1: %2", path, errorText()));
    }
    close(fd);
    if (made && !QFile::link(path, CommandLine::memoryBlockLink(runtimeDir))) {
        made = fail(ErrorCode::Io, i18n("Cannot create a link in the runtime directory %1.", runtimeDir));
    }
    return made;
}

void dropUnused()
{
    if (!QFileInfo::exists(Paths::memoryBlockDir())) {
        return;
    }
    const Result<Folder> folder = Folder::open(false);
    if (!folder) {
        return;
    }
    const QSet<QString> used = usedNames();
    const QStringList present = QDir(Paths::memoryBlockDir()).entryList(QDir::Files | QDir::Hidden | QDir::System);
    for (const QString &name : present) {
        if (!used.contains(name)) {
            (void)unlinkat(folder->fd(), QFile::encodeName(name).constData(), 0);
        }
    }
}

} // namespace PlasmaVm::MemoryBlocks
