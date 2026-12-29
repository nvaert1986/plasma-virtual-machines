// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

/// What this computer uses its disks for, so that nothing in use goes to a VM (USB-5, PHY-3).
/// Everything here only looks.
namespace PlasmaVm::HostUse
{

/// Where the lists come from. Tests give a folder with an invented computer in it (TST-31).
struct Source {
    /// The folder that holds `sys` and `proc`.
    QString root = QStringLiteral("/");
    /// What udev knows about a block device, such as ID_MODEL and DEVLINKS.
    std::function<QHash<QString, QString>(const QString &name)> udev;
};

/// This computer, or the invented one that PLASMA_VM_HOST_ROOT names.
[[nodiscard]] Source thisComputer();
/// What a program that runs as a unit has to know of the environment here: another place of the settings,
/// and what tests put in place of this computer (TST-31).
[[nodiscard]] QStringList unitEnvironment();

struct Mount {
    /// Major and minor number, such as 8:1. Btrfs has a number of its own here.
    QString number;
    QString source;
    QString place;
    /// The file system, such as ext4.
    QString type;

    friend bool operator==(const Mount &, const Mount &) = default;
};

/// The content of /proc/self/mountinfo and of /proc/swaps. Lines that make no sense are left out.
[[nodiscard]] QList<Mount> parseMounts(const QByteArray &text);
[[nodiscard]] QStringList parseSwaps(const QByteArray &text);

struct BlockDevice {
    /// As in /sys/class/block.
    QString name;
    QString number;
    /// The folder of the device in /sys, without the root.
    QString path;
    /// For a partition: its disk.
    QString disk;
    /// What is built on it: opened encryption, LVM, RAID.
    QStringList holders;
    /// For something the device mapper made: its name in /dev/mapper.
    QString mapperName;
    /// What udev found on it, such as ext4 or zfs_member.
    QString content;
};

struct State {
    QList<BlockDevice> devices;
    QList<Mount> mounts;
    QStringList swaps;
    /// Devices of a file system over several disks, of which the mounts name only one.
    QStringList multiDevices;
    /// Devices that a loop device shows once more.
    QStringList looped;
    /// ZFS does not tell which disks a pool has.
    bool zfsPools = false;
};

[[nodiscard]] State read(const Source &source);

/// What uses a disk, its partitions and what is built on them, for the user. Empty when nothing does.
[[nodiscard]] QStringList usesOf(const State &state, const QString &disk);
/// The disks that belong to a device, given its folder in /sys.
[[nodiscard]] QStringList disksBelow(const State &state, const QString &path);

/// One line of a file in /sys, without what a terminal or a message cannot show.
[[nodiscard]] QString readLine(const QString &file);

} // namespace PlasmaVm::HostUse
