// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "util/fileio.h"

#include <KLocalizedString>

#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QSaveFile>

#include <algorithm>
#include <chrono>

#include <fcntl.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

Result<QByteArray> readFileLimited(const QString &path, qint64 maxBytes)
{
    QFile file(path);
    if (!file.exists()) {
        return fail(ErrorCode::NotFound, i18n("File not found: %1", path));
    }
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot open %1: %2", path, file.errorString()));
    }
    // Read one byte more than allowed so an oversized file is detected even when its
    // reported size is wrong or it grows while being read.
    QByteArray data = file.read(maxBytes + 1);
    if (file.error() != QFileDevice::NoError) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", path, file.errorString()));
    }
    if (data.size() > maxBytes) {
        return fail(ErrorCode::InvalidConfig, i18n("%1 is larger than the allowed %2 bytes.", path, maxBytes));
    }
    return data;
}

Status writeFileAtomic(const QString &path, const QByteArray &data)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot write %1: %2", path, file.errorString()));
    }
    if (file.write(data) != data.size()) {
        const QString reason = file.errorString();
        file.cancelWriting();
        return fail(ErrorCode::Io, i18n("Cannot write %1: %2", path, reason));
    }
    if (!file.commit()) {
        return fail(ErrorCode::Io, i18n("Cannot write %1: %2", path, file.errorString()));
    }
    return {};
}

bool isAbsolutePath(const QString &path)
{
    return path.startsWith(u'/');
}

void removeFolder(const QString &path)
{
    if (QFileInfo(path).isSymLink()) {
        QFile::remove(path);
    } else {
        QDir(path).removeRecursively();
    }
}

bool containsControlCharacters(const QString &text)
{
    if (!text.isValidUtf16()) {
        return true;
    }
    return std::ranges::any_of(text, [](QChar c) {
        return c.unicode() < 0x20 || c.unicode() == 0x7f;
    });
}

bool syncToDrive(const QString &path)
{
    const int descriptor = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC);
    if (descriptor < 0) {
        return false;
    }
    const bool synced = ::fsync(descriptor) == 0;
    ::close(descriptor);
    return synced;
}

FolderLock::FolderLock(std::unique_ptr<QLockFile> lock)
    : m_lock(std::move(lock))
{
}

Result<FolderLock> FolderLock::acquire(const QString &folder, int timeoutMs)
{
    auto lock = std::make_unique<QLockFile>(QDir(folder).filePath(u".plasma-vm.lock"_s));
    // A lock is stale only when its owning process is gone, never because of its age.
    lock->setStaleLockTime(std::chrono::milliseconds(0));
    if (!lock->tryLock(std::chrono::milliseconds(timeoutMs))) {
        if (lock->error() == QLockFile::LockFailedError) {
            return fail(ErrorCode::WrongState, i18n("%1 is being changed by another program. Try again in a moment.", folder));
        }
        return fail(ErrorCode::Io, i18n("Cannot create a lock file in %1. Check that the folder is writable.", folder));
    }
    return FolderLock(std::move(lock));
}

} // namespace PlasmaVm
