// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>

/// Makes small ISO files with a few files in them, without another program. The names are also there in the
/// extension of Microsoft (Joliet), which is what Windows reads.
namespace PlasmaVm::IsoWriter
{

struct File {
    /// Such as `Autounattend.xml`: letters, digits, dot, underscore and hyphen. Before it can be up to three folders with
    /// short names, such as `EFI/debian/`.
    QString name;
    QByteArray content;
};

inline constexpr qsizetype MaxFiles = 16;
inline constexpr qsizetype MaxNameSize = 60;
inline constexpr qsizetype MaxFileBytes = 16LL * 1024 * 1024;

/// @p label is the name of the disc: at most 16 letters, digits, underscores and hyphens. A computer with UEFI starts from
/// @p bootImage, which holds a FAT file system, when there is one.
[[nodiscard]] Result<QByteArray> make(const QString &label, const QList<File> &files, const QDateTime &time, const QByteArray &bootImage = {});

} // namespace PlasmaVm::IsoWriter
