// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "browse/partitiontable.h"

#include <KLocalizedString>

#include <QSet>
#include <QtEndian>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::PartitionTable
{

namespace
{

constexpr qint64 Sector = 512;
constexpr qint64 LargeSector = 4096;

template<typename T>
T little(const QByteArray &data, qsizetype at)
{
    return at >= 0 && at + static_cast<qsizetype>(sizeof(T)) <= data.size() ? qFromLittleEndian<T>(data.constData() + at) : T{};
}

bool hasAt(const QByteArray &data, qsizetype at, QByteArrayView text)
{
    return at >= 0 && at + text.size() <= data.size() && QByteArrayView(data).sliced(at, text.size()) == text;
}

/// A name from the disk, without what could hide or change the text around it.
QString cleaned(const QString &text)
{
    QString name;
    for (const QChar character : text) {
        if (character.isNull()) {
            break;
        }
        if (character.isPrint() && character.category() != QChar::Other_Format) {
            name += character;
        }
    }
    return name.trimmed();
}

QString nameAt(const QByteArray &data, qsizetype at, qsizetype length)
{
    return at + length <= data.size() ? cleaned(QString::fromUtf8(data.sliced(at, length))) : QString();
}

/// The numbers of a start and a length in sectors as bytes. Nothing when they are not on the disk.
bool place(quint64 first, quint64 count, qint64 sector, qint64 diskSize, Part *part)
{
    const auto sectors = static_cast<quint64>(diskSize / sector);
    if (count == 0 || first == 0 || first >= sectors || count > sectors - first) {
        return false;
    }
    part->offset = static_cast<qint64>(first) * sector;
    part->size = static_cast<qint64>(count) * sector;
    return true;
}

QList<Part> readGpt(const ReadAt &readAt, qint64 diskSize, qint64 sector, qint64 headerSector)
{
    const QByteArray header = readAt(headerSector * sector, 92);
    if (!hasAt(header, 0, "EFI PART")) {
        return {};
    }
    const auto entriesAt = little<quint64>(header, 72);
    const auto count = little<quint32>(header, 80);
    const auto entrySize = little<quint32>(header, 84);
    constexpr quint32 LeastEntry = 128;
    constexpr quint32 LargestEntry = 4096;
    if (entrySize < LeastEntry || entrySize > LargestEntry || std::cmp_greater_equal(entriesAt, diskSize / sector)) {
        return {};
    }
    const qint64 used = std::min<qint64>(count, MaxParts);
    const QByteArray table = readAt(static_cast<qint64>(entriesAt) * sector, used * entrySize);
    QList<Part> parts;
    for (qsizetype i = 0; i < used && (i + 1) * entrySize <= table.size(); ++i) {
        const QByteArray entry = table.sliced(i * entrySize, LeastEntry);
        const auto first = little<quint64>(entry, 32);
        const auto last = little<quint64>(entry, 40);
        Part part{.number = static_cast<int>(i + 1)};
        const bool isUsed = std::ranges::any_of(entry.first(16), [](char byte) {
            return byte != 0;
        });
        if (!isUsed || last < first || !place(first, last - first + 1, sector, diskSize, &part)) {
            continue;
        }
        QString name;
        for (qsizetype at = 56; std::cmp_less(at, LeastEntry); at += 2) {
            name += QChar(little<quint16>(entry, at));
        }
        part.name = cleaned(name);
        parts.append(part);
    }
    return parts;
}

bool isExtended(quint8 type)
{
    return type == 0x05 || type == 0x0f || type == 0x85;
}

struct MbrEntry {
    quint8 type = 0;
    quint32 first = 0;
    quint32 count = 0;
};

/// The four lines of an MBR; empty when it is none.
QList<MbrEntry> mbrEntries(const QByteArray &sector)
{
    if (!hasAt(sector, 510, "\x55\xaa")) {
        return {};
    }
    QList<MbrEntry> entries;
    for (qsizetype at = 446; at < 510; at += 16) {
        const auto flag = static_cast<quint8>(sector.at(at));
        if (flag != 0 && flag != 0x80) {
            return {};
        }
        entries.append(MbrEntry{static_cast<quint8>(sector.at(at + 4)), little<quint32>(sector, at + 8), little<quint32>(sector, at + 12)});
    }
    return entries;
}

QList<Part> readMbr(const ReadAt &readAt, qint64 diskSize)
{
    QList<Part> parts;
    const QList<MbrEntry> main = mbrEntries(readAt(0, Sector));
    int logical = 5;
    for (qsizetype i = 0; i < main.size(); ++i) {
        const MbrEntry &entry = main.at(i);
        Part part{.number = static_cast<int>(i + 1)};
        if (entry.type == 0 || !place(entry.first, entry.count, Sector, diskSize, &part)) {
            continue;
        }
        if (!isExtended(entry.type)) {
            parts.append(part);
            continue;
        }
        // Each logical partition names the next one. The table can point back to itself.
        QSet<quint64> seen;
        quint64 at = entry.first;
        while (!seen.contains(at) && parts.size() < MaxParts && std::cmp_less(at, diskSize / Sector)) {
            seen.insert(at);
            const QList<MbrEntry> pair = mbrEntries(readAt(static_cast<qint64>(at) * Sector, Sector));
            if (pair.isEmpty()) {
                break;
            }
            Part inside{.number = logical};
            if (pair.at(0).type != 0 && place(at + pair.at(0).first, pair.at(0).count, Sector, diskSize, &inside)) {
                parts.append(inside);
                ++logical;
            }
            if (!isExtended(pair.at(1).type) || pair.at(1).first == 0) {
                break;
            }
            at = static_cast<quint64>(entry.first) + pair.at(1).first;
        }
    }
    std::ranges::sort(parts, {}, &Part::number);
    return parts;
}

bool isRaid(const ReadAt &readAt, const QByteArray &head, qint64 offset, qint64 size)
{
    constexpr QByteArrayView Magic("\xfc\x4e\x2b\xa9");
    constexpr qint64 KiB = 1024;
    if (hasAt(head, 0, Magic) || hasAt(head, 4096, Magic)) {
        return true;
    }
    // Two older kinds are at the end, where a file system at the start knows nothing of them.
    const QList<qint64> places{((size / (4 * KiB)) * 4 * KiB) - (8 * KiB), ((size / (64 * KiB)) * 64 * KiB) - (64 * KiB)};
    return std::ranges::any_of(places, [&](qint64 at) {
        return at > 0 && hasAt(readAt(offset + at, 4), 0, Magic);
    });
}

} // namespace

Content contentOf(const ReadAt &readAt, qint64 offset, qint64 size, QString *name)
{
    constexpr qint64 HeadSize = 72LL * 1024;
    const QByteArray head = readAt(offset, std::min(size, HeadSize));
    const auto is = [&](Content content, const QString &label = {}) {
        if (name != nullptr && !label.isEmpty()) {
            *name = label;
        }
        return content;
    };
    // What others build on comes first: such a partition can look like a file system too.
    if (isRaid(readAt, head, offset, size)) {
        return is(Content::Raid);
    }
    for (qsizetype sector = 0; sector < 4; ++sector) {
        if (hasAt(head, sector * Sector, "LABELONE")) {
            return is(Content::Lvm);
        }
    }
    if (hasAt(head, 0, "LUKS\xba\xbe")) {
        return is(Content::Luks);
    }
    // The second is the number that BitLocker puts on a stick, which looks like FAT for older systems.
    if (hasAt(head, 3, "-FVE-FS-") || hasAt(head, 424, "\x3b\xd6\x67\x49\x29\x2e\xd8\x4a\x83\x99\xf6\xa3\x39\xe3\xd0\x01")) {
        return is(Content::BitLocker);
    }
    if (hasAt(head, 4086, "SWAPSPACE2") || hasAt(head, 4086, "SWAP-SPACE")) {
        return is(Content::Swap);
    }
    if (hasAt(head, 3, QByteArrayView("ReFS\0", 5))) {
        return is(Content::ReFs);
    }
    if (hasAt(head, 3, "NTFS    ")) {
        return is(Content::Ntfs);
    }
    if (hasAt(head, 3, "EXFAT   ")) {
        return is(Content::ExFat);
    }
    if (hasAt(head, 0, "XFSB")) {
        return is(Content::Xfs, nameAt(head, 0x6c, 12));
    }
    if (hasAt(head, 0x10040, "_BHRfS_M")) {
        return is(Content::Btrfs, nameAt(head, 0x1012b, 256));
    }
    constexpr quint32 F2fsMagic = 0xf2f52010;
    if (little<quint32>(head, 1024) == F2fsMagic) {
        return is(Content::F2fs);
    }
    constexpr quint16 ExtMagic = 0xef53;
    // Only the journal of another file system.
    constexpr quint32 JournalDevice = 0x8;
    if (little<quint16>(head, 0x438) == ExtMagic && (little<quint32>(head, 0x460) & JournalDevice) == 0) {
        return is(Content::Ext, nameAt(head, 0x478, 16));
    }
    if (hasAt(head, 0x8001, "CD001")) {
        return is(Content::Iso9660, nameAt(head, 0x8028, 32));
    }
    if (hasAt(head, 510, "\x55\xaa")) {
        const bool isNew = hasAt(head, 82, "FAT32   ");
        if (isNew || hasAt(head, 54, "FAT12   ") || hasAt(head, 54, "FAT16   ") || hasAt(head, 54, "FAT     ")) {
            const QString label = nameAt(head, isNew ? 71 : 43, 11);
            return is(Content::Fat, label == "NO NAME"_L1 ? QString() : label);
        }
    }
    return Content::Unknown;
}

QList<Part> read(const ReadAt &readAt, qint64 diskSize)
{
    // The start of a disk with only a file system can look like a table, so that is looked at first.
    Part whole{.size = diskSize};
    whole.content = contentOf(readAt, 0, diskSize, &whole.name);
    if (whole.content != Content::Unknown && whole.content != Content::Iso9660) {
        return {whole};
    }
    QList<Part> parts;
    for (const qint64 sector : {Sector, LargeSector}) {
        parts = readGpt(readAt, diskSize, sector, 1);
        if (parts.isEmpty() && diskSize >= 4 * sector) {
            // The copy at the end, for when the first one is damaged.
            parts = readGpt(readAt, diskSize, sector, (diskSize / sector) - 1);
        }
        if (!parts.isEmpty()) {
            break;
        }
    }
    if (parts.isEmpty()) {
        parts = readMbr(readAt, diskSize);
    }
    for (Part &part : parts) {
        part.content = contentOf(readAt, part.offset, part.size, &part.name);
    }
    if (parts.isEmpty() && whole.content != Content::Unknown) {
        parts.append(whole);
    }
    return parts;
}

bool isMountable(Content content)
{
    switch (content) {
    case Content::Fat:
    case Content::ExFat:
    case Content::Ntfs:
    case Content::Ext:
    case Content::Btrfs:
    case Content::Xfs:
    case Content::F2fs:
    case Content::Iso9660:
        return true;
    case Content::Unknown:
    case Content::Luks:
    case Content::BitLocker:
    case Content::Lvm:
    case Content::Raid:
    case Content::Swap:
    case Content::ReFs:
        break;
    }
    return false;
}

bool isEncrypted(Content content)
{
    return content == Content::Luks || content == Content::BitLocker;
}

QString nameOf(Content content)
{
    switch (content) {
    case Content::Unknown:
        break;
    case Content::Fat:
        return u"FAT"_s;
    case Content::ExFat:
        return u"exFAT"_s;
    case Content::Ntfs:
        return u"NTFS"_s;
    case Content::Ext:
        return u"ext4"_s;
    case Content::Btrfs:
        return u"Btrfs"_s;
    case Content::Xfs:
        return u"XFS"_s;
    case Content::F2fs:
        return u"F2FS"_s;
    case Content::Iso9660:
        return u"ISO 9660"_s;
    case Content::Luks:
        return u"LUKS"_s;
    case Content::BitLocker:
        return u"BitLocker"_s;
    case Content::Lvm:
        return u"LVM"_s;
    case Content::Raid:
        return i18nc("what is in a partition", "part of a Linux RAID");
    case Content::Swap:
        return i18nc("what is in a partition", "swap space");
    case Content::ReFs:
        return u"ReFS"_s;
    }
    return i18nc("what is in a partition", "not recognised");
}

} // namespace PlasmaVm::PartitionTable
