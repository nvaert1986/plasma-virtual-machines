// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QDate>
#include <QList>
#include <QString>

#include <optional>

namespace PlasmaVm
{

/// The kind of system, which decides the built-in defaults.
enum class OsFamily { Linux, Bsd, Windows, Other };

/// One operating system a VM can be created for (OS-1).
struct OsEntry {
    /// Stored in `vm.json`, such as `debian13`.
    QString id;
    QString name;
    QString vendor;
    /// Short name of the distribution in the database, such as `rhel`. Empty for the built-in
    /// entries.
    QString distro;
    QString version;
    OsFamily family = OsFamily::Other;
    QDate released;
    /// Recommended resources, or twice the minimum; zero when the database has neither.
    qint64 memoryMiB = 0;
    int cpus = 0;
    qint64 diskBytes = 0;
    bool memoryIsRecommended = false;
    bool diskIsRecommended = false;
    /// The system has a driver for the virtio display adapter (WIZ-5).
    bool virtioVideo = false;
    /// The system comes with a driver for virtio disks.
    bool virtioDisk = false;
    /// The ISO file of this VM holds a 32-bit Windows; never set in the list itself.
    bool image32Bit = false;

    friend bool operator==(const OsEntry &, const OsEntry &) = default;
};

namespace OsList
{

/// All known systems, in the order of OsGroups::group(). Falls back to a
/// short built-in list when libosinfo or its database is missing (OS-4). The first call
/// loads the database, later calls return the same list. Safe to call from any thread.
[[nodiscard]] QList<OsEntry> all();

/// The generic entries used without a database, and offered in addition to it.
[[nodiscard]] QList<OsEntry> builtIn();

/// True when the list comes from libosinfo.
[[nodiscard]] bool hasDatabase();

[[nodiscard]] std::optional<OsEntry> find(const QString &id);

/// The system an ISO file installs, when it is recognised (OS-2).
[[nodiscard]] std::optional<OsEntry> detect(const QString &isoPath);

/// Corrects what the database says about an ISO file with Windows 10 or 11. Both have the same
/// labels, so the date in the volume descriptor of the file (its sector 16) decides; the
/// database calls them all Windows 11 and does not know the label of volume licences.
[[nodiscard]] QString correctWindows(const QString &id, const QByteArray &volumeDescriptor);

/// True for an ISO file of a 32-bit Windows, judged by the label that Microsoft gives it. The
/// 64-bit UEFI firmware cannot start these.
[[nodiscard]] bool is32BitWindows(const QString &isoPath);
[[nodiscard]] bool is32BitWindows(const QByteArray &volumeDescriptor);

} // namespace OsList

} // namespace PlasmaVm
