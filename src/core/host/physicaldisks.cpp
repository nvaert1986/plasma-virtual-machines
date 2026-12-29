// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/physicaldisks.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>
#include <QLocale>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace PlasmaVm::PhysicalDisks
{

namespace
{

constexpr qint64 SectorBytes = 512;

/// Names that say what the disk is come before names that are only a number.
int rank(const QString &name)
{
    constexpr std::array Prefixes{"nvme-eui."_L1, "nvme-nvme."_L1, "nvme-uuid."_L1, "wwn-"_L1, "scsi-3"_L1, "dm-"_L1, "lvm-"_L1, "md-"_L1};
    const QString last = QFileInfo(name).fileName();
    return std::ranges::any_of(Prefixes, [&last](QLatin1StringView prefix) { return last.startsWith(prefix); }) ? 1 : 0;
}

QString connectionOf(const QHash<QString, QString> &udev, const QString &path)
{
    const QString bus = udev.value(u"ID_BUS"_s);
    if (path.contains("/usb"_L1) || bus == u"usb"_s) {
        return u"USB"_s;
    }
    if (path.contains("/nvme/"_L1)) {
        return u"NVMe"_s;
    }
    if (bus == u"ata"_s) {
        return u"SATA"_s;
    }
    if (path.contains("/mmc"_L1)) {
        return i18nc("connection of a disk", "memory card");
    }
    return bus.isEmpty() ? i18nc("connection of a disk", "other") : bus.toUpper();
}

/// The file system or other content of a disk or partition, as udev recognised it.
QString contentOf(const QHash<QString, QString> &udev)
{
    const QString type = udev.value(u"ID_FS_TYPE"_s);
    if (type.isEmpty()) {
        return i18nc("content of a partition", "unknown");
    }
    const QString label = udev.value(u"ID_FS_LABEL"_s).left(64);
    return label.isEmpty() ? type : i18nc("file system and its name", "%1 \"%2\"", type, label);
}

} // namespace

QList<Disk> read(const HostUse::Source &source)
{
    QList<Disk> disks;
    const HostUse::State state = HostUse::read(source);
    const QDir blocks(QDir(source.root).filePath(u"sys/class/block"_s));
    for (const HostUse::BlockDevice &device : state.devices) {
        const QDir folder(blocks.filePath(device.name));
        // Loop devices, RAID and the device mapper have no device behind them. A CD or floppy is no disk.
        const bool isDisk = device.disk.isEmpty() && folder.exists(u"device"_s) && !device.name.startsWith("sr"_L1) && !device.name.startsWith("fd"_L1);
        const bool isPart = device.name.startsWith("mmcblk"_L1) && (device.name.contains("boot"_L1) || device.name.contains("rpmb"_L1));
        const qint64 sectors = HostUse::readLine(folder.filePath(u"size"_s)).toLongLong();
        if (!isDisk || isPart || sectors <= 0 || sectors > std::numeric_limits<qint64>::max() / SectorBytes || HostUse::readLine(folder.filePath(u"hidden"_s)) == u"1"_s) {
            continue;
        }
        const QHash<QString, QString> udev = source.udev ? source.udev(device.name) : QHash<QString, QString>();
        Disk disk;
        disk.name = device.name;
        const QStringList links = udev.value(u"DEVLINKS"_s).split(u' ', Qt::SkipEmptyParts);
        for (const QString &link : links) {
            if (isLastingDiskName(link)) {
                disk.names.append(link);
            }
        }
        std::ranges::sort(disk.names);
        std::ranges::stable_sort(disk.names, {}, rank);
        disk.model = udev.value(u"ID_MODEL"_s).replace(u'_', u' ').simplified();
        if (disk.model.isEmpty()) {
            disk.model = HostUse::readLine(folder.filePath(u"device/model"_s));
        }
        disk.identity.sizeBytes = sectors * SectorBytes;
        disk.identity.serial = udev.value(u"ID_SERIAL_SHORT"_s, udev.value(u"ID_SERIAL"_s)).left(255);
        disk.connection = connectionOf(udev, device.path);
        disk.readOnly = HostUse::readLine(folder.filePath(u"ro"_s)) == u"1"_s;
        for (const HostUse::BlockDevice &partition : state.devices) {
            if (partition.disk == device.name) {
                const qint64 size = HostUse::readLine(blocks.filePath(partition.name + u"/size"_s)).toLongLong() * SectorBytes;
                disk.contents.append(i18nc("content and size of a partition",
                                           "%1 (%2)",
                                           contentOf(source.udev ? source.udev(partition.name) : QHash<QString, QString>()),
                                           QLocale().formattedDataSize(size, 1, QLocale::DataSizeIecFormat)));
            }
        }
        if (disk.contents.isEmpty() && !udev.value(u"ID_FS_TYPE"_s).isEmpty()) {
            disk.contents.append(contentOf(udev));
        }
        disk.uses = HostUse::usesOf(state, device.name);
        disks.append(disk);
    }
    // Cheap USB adapters all have the same serial number, and then udev gives two disks the same name.
    // Such a name can become the other disk at any moment.
    QHash<QString, int> count;
    for (const Disk &disk : std::as_const(disks)) {
        for (const QString &name : disk.names) {
            ++count[name];
        }
    }
    for (Disk &disk : disks) {
        disk.names.removeIf([&count](const QString &name) {
            return count.value(name) > 1;
        });
        disk.lastingName = disk.names.value(0);
    }
    return disks;
}

Result<Disk> find(const QList<Disk> &disks, const QString &text)
{
    const auto found = std::ranges::find_if(disks, [&text](const Disk &disk) {
        return text == disk.name || text == u"/dev/"_s + disk.name || disk.names.contains(text) || disk.names.contains(u"/dev/disk/by-id/"_s + text);
    });
    if (found == disks.end()) {
        return fail(ErrorCode::NotFound, i18n("This computer has no physical disk \"%1\". See: plasma-vm disk physical", text));
    }
    return *found;
}

QString consequence(const Disk &disk, bool readOnly)
{
    const QString contents = disk.contents.isEmpty() ? i18nc("what is on a disk", "nothing that this computer knows") : disk.contents.join(u", "_s);
    if (readOnly) {
        return i18n("The guest can read everything on the disk %1. On it now: %2.", title(disk), contents);
    }
    return i18n("The guest can change and erase everything on the disk %1. On it now: %2.", title(disk), contents);
}

QString consequence(const DiskConfig &wanted, const QList<Disk> &disks)
{
    const auto found = std::ranges::find_if(disks, [&wanted](const Disk &disk) {
        return disk.names.contains(wanted.file);
    });
    if (found != disks.end()) {
        return consequence(*found, wanted.readOnly);
    }
    return wanted.readOnly ? i18n("The guest can read everything on the disk %1.", wanted.file) : i18n("The guest can change and erase everything on the disk %1.", wanted.file);
}

QString title(const Disk &disk)
{
    const QString size = QLocale().formattedDataSize(disk.identity.sizeBytes, 1, QLocale::DataSizeIecFormat);
    return disk.model.isEmpty() ? i18nc("a disk without a known model, with its size", "Disk of %1", size) : i18nc("model and size of a disk", "%1 (%2)", disk.model, size);
}

QString problem(const Disk &disk)
{
    if (!disk.uses.isEmpty()) {
        return i18n("This computer uses the disk %1: %2.", title(disk), disk.uses.join(u", "_s));
    }
    if (disk.lastingName.isEmpty()) {
        return i18n("The disk %1 has no lasting name of its own in /dev/disk/by-id, so the virtual machine could get another disk after a restart.", title(disk));
    }
    return {};
}

Result<Disk> check(const DiskConfig &wanted, const QList<Disk> &disks)
{
    const auto found = std::ranges::find_if(disks, [&wanted](const Disk &disk) {
        return disk.names.contains(wanted.file);
    });
    if (found == disks.end()) {
        return fail(ErrorCode::Preflight, i18n("The physical disk %1 is not connected, or two disks have this name.", wanted.file));
    }
    if (!wanted.physical || found->identity != *wanted.physical) {
        return fail(ErrorCode::Preflight,
                    i18n("The physical disk %1 has another size or serial number than the one that was chosen. Remove it from the virtual machine and choose it again.", wanted.file));
    }
    if (const QString reason = problem(*found); !reason.isEmpty()) {
        return fail(ErrorCode::Preflight, reason);
    }
    if (found->readOnly && !wanted.readOnly) {
        return fail(ErrorCode::Preflight, i18n("The physical disk %1 is write-protected. Connect it read-only.", title(*found)));
    }
    return *found;
}

} // namespace PlasmaVm::PhysicalDisks
