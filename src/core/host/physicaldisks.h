// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "host/hostuse.h"
#include "util/result.h"

#include <QList>
#include <QString>
#include <QStringList>

/// The physical disks of this computer (PHY-1). Everything here only looks.
namespace PlasmaVm::PhysicalDisks
{

struct Disk {
    /// The name of this moment, such as sdb. It can be another disk after the next start.
    QString name;
    /// The name in /dev/disk/by-id that stays (PHY-2). Empty when the disk has none.
    QString lastingName;
    /// All names in /dev/disk/by-id that no other disk has.
    QStringList names;
    QString model;
    PhysicalDiskIdentity identity;
    /// Such as USB, SATA or NVMe.
    QString connection;
    bool readOnly = false;
    /// What is on it: partitions with their file systems.
    QStringList contents;
    /// What this computer uses it for (PHY-3).
    QStringList uses;

    friend bool operator==(const Disk &, const Disk &) = default;
};

[[nodiscard]] QList<Disk> read(const HostUse::Source &source);

/// The disk that @p text names: a lasting name, or one of this moment such as sdb or /dev/sdb.
[[nodiscard]] Result<Disk> find(const QList<Disk> &disks, const QString &text);

/// Model and size for the user.
[[nodiscard]] QString title(const Disk &disk);
/// What the user must know before a VM gets the disk (PHY-7).
[[nodiscard]] QString consequence(const Disk &disk, bool readOnly);
/// The same for a disk in the settings of a VM, which does not have to be connected.
[[nodiscard]] QString consequence(const DiskConfig &wanted, const QList<Disk> &disks);
/// Why a VM cannot have the disk at all, and otherwise an empty text.
[[nodiscard]] QString problem(const Disk &disk);
/// Finds the disk of a VM and checks that it is the same one, and free (PHY-2, PHY-3).
[[nodiscard]] Result<Disk> check(const DiskConfig &wanted, const QList<Disk> &disks);

} // namespace PlasmaVm::PhysicalDisks
