// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QLockFile>
#include <QString>

#include <memory>

namespace PlasmaVm
{

/// Reads a whole file, refusing files larger than @p maxBytes.
[[nodiscard]] Result<QByteArray> readFileLimited(const QString &path, qint64 maxBytes);

/// Replaces @p path atomically: the data is written to a temporary file in the same
/// directory and renamed over the target. Permissions of an existing file are kept.
[[nodiscard]] Status writeFileAtomic(const QString &path, const QByteArray &data);

/// Waits until the drive has the content of a file, or the names in a folder. False when that failed.
[[nodiscard]] bool syncToDrive(const QString &path);

/// Removes a folder with everything in it. When @p path is a symbolic link, only the link goes: a
/// folder from somebody else must not lead to other files of the user.
void removeFolder(const QString &path);

/// True when @p text contains a C0 control character or DEL, or is not valid Unicode
/// (an unpaired surrogate would change when written to a file).
[[nodiscard]] bool containsControlCharacters(const QString &text);

/// Whether a path begins at the root. QDir::isAbsolutePath() also says so for paths that begin
/// with a colon, which only mean something inside Qt; for QEMU they are ordinary file names.
[[nodiscard]] bool isAbsolutePath(const QString &path);

/// Advisory lock on a folder, held for the lifetime of the object.
class FolderLock
{
public:
    /// Takes the lock, waiting at most @p timeoutMs.
    [[nodiscard]] static Result<FolderLock> acquire(const QString &folder, int timeoutMs = 5000);

    FolderLock(FolderLock &&) noexcept = default;
    FolderLock &operator=(FolderLock &&) noexcept = default;
    ~FolderLock() = default;

    FolderLock(const FolderLock &) = delete;
    FolderLock &operator=(const FolderLock &) = delete;

private:
    explicit FolderLock(std::unique_ptr<QLockFile> lock);

    std::unique_ptr<QLockFile> m_lock;
};

} // namespace PlasmaVm
