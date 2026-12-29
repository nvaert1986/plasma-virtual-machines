// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/vmmonitor.h"
#include "registry/registry.h"

#include <QList>
#include <QSet>
#include <QString>

namespace PlasmaVm
{

/// Something to tell the user while they do something else (NOTE-1 to NOTE-3).
///
/// It can be on a locked screen, so it has the name of the VM and what happened, and nothing more (NOTE-5).
struct Notification {
    enum class Kind {
        /// A VM ended or stands still through a fault.
        VmFailed,
        /// The system in a VM crashed.
        GuestCrashed,
        /// A VM pauses, because its disk cannot be written.
        DiskError,
        DriveFull,
        /// Microsoft Windows installed itself (UNA-10).
        Installed,
        TaskDone,
        TaskFailed,
    };

    Kind kind = Kind::VmFailed;
    QString title;
    QString text;
    /// The folder of the VM it is about, or empty.
    QString folder;

    friend bool operator==(const Notification &, const Notification &) = default;
};

namespace NotificationRules
{

/// What happened between two moments that is worth a notification. What the user asked for is not (NOTE-1).
[[nodiscard]] QList<Notification> compare(const VmSnapshot &before, const VmSnapshot &after);

} // namespace NotificationRules

/// Free space of a drive with disk images.
struct DriveSpace {
    /// Where the drive is mounted.
    QString root;
    qint64 freeBytes = 0;
    qint64 totalBytes = 0;
    /// The VMs with a disk image on it.
    QStringList vms;

    friend bool operator==(const DriveSpace &, const DriveSpace &) = default;

    /// The drives of the disk images of all VMs. Slow when a drive sleeps or is in the network.
    [[nodiscard]] static QList<DriveSpace> read(const QList<KnownVm> &vms);
    /// With less than this free space a drive counts as nearly full (choice N6).
    [[nodiscard]] static qint64 limit(qint64 totalBytes);
};

/// Says once that a drive is nearly full, and again only after there was enough space in between (NOTE-2).
class DriveSpaceWatch
{
public:
    [[nodiscard]] QList<Notification> update(const QList<DriveSpace> &drives);

private:
    QSet<QString> m_full;
};

} // namespace PlasmaVm
