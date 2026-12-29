// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "osinfo/oslist.h"

#include <QList>
#include <QString>

namespace PlasmaVm
{

/// The first choice when looking for a system.
enum class OsMaker {
    Microsoft,
    Linux,
    Bsd,
    Appliance,
    Other
};

/// One version of a product.
struct OsRelease {
    OsEntry entry;
    /// The version alone, such as `13` or `2012 R2`. Empty for a product without versions.
    QString label;
};

/// Such as Windows Server or Debian.
struct OsProduct {
    QString name;
    /// The newest first; versions that are not a number follow.
    QList<OsRelease> releases;
};

struct OsGroup {
    OsMaker maker = OsMaker::Other;
    QString name;
    /// Sorted by name, with the general entry (such as "Other Linux") at the end.
    QList<OsProduct> products;
};

namespace OsGroups
{

/// Sorts @p entries into maker, product and version (OS-5). Every group is present, also when
/// it is empty.
[[nodiscard]] QList<OsGroup> group(const QList<OsEntry> &entries);

/// True for Windows 1.0 to 3.11, which is not a system of its own but is installed in MS-DOS.
[[nodiscard]] bool runsOnDos(const OsEntry &entry);

/// Compares texts without regard to case, and numbers in them by value: 9.4 before 10.0.
[[nodiscard]] int naturalCompare(const QString &a, const QString &b);

} // namespace OsGroups

} // namespace PlasmaVm
