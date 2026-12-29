// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/udfimage.h"

#include <KLocalizedString>

#include <QIODevice>
#include <QtEndian>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 SectorSize = 2048;
/// A folder of a few thousand files is smaller, and those of Microsoft hold a few hundred.
constexpr qint64 MaxFolderBytes = 4LL * 1024 * 1024;
constexpr qsizetype MaxExtents = 65536;
constexpr int MaxDescriptorBlocks = 256;

/// The kinds of structures, from ECMA-167.
enum Tag : quint16 {
    AnchorTag = 2,
    PartitionTag = 5,
    LogicalVolumeTag = 6,
    EndTag = 8,
    FileSetTag = 256,
    FileIdentifierTag = 257,
    FileEntryTag = 261,
    ExtendedFileEntryTag = 266,
};

std::unexpected<Error> damaged()
{
    return fail(ErrorCode::Protocol, i18n("The file system in the ISO file is damaged, or of a kind that this application does not know."));
}

template<typename T>
T number(QByteArrayView data, qsizetype offset)
{
    return offset >= 0 && offset + static_cast<qsizetype>(sizeof(T)) <= data.size() ? qFromLittleEndian<T>(data.data() + offset) : T{};
}

quint16 tagOf(QByteArrayView data)
{
    // The sum of the other fifteen bytes of the tag.
    if (data.size() < 16) {
        return 0;
    }
    quint8 sum = 0;
    for (qsizetype i = 0; i < 16; ++i) {
        sum = static_cast<quint8>(sum + (i == 4 ? 0 : static_cast<quint8>(data[i])));
    }
    return sum == static_cast<quint8>(data[4]) ? number<quint16>(data, 0) : quint16{0};
}

/// A name in the coding of OSTA: one byte that says how many bits a character has, then the characters.
QString nameOf(QByteArrayView data)
{
    if (data.isEmpty()) {
        return {};
    }
    const QByteArrayView text = data.sliced(1);
    if (data[0] == 8) {
        return QString::fromLatin1(text);
    }
    QString name;
    for (qsizetype i = 0; data[0] == 16 && i + 1 < text.size(); i += 2) {
        name.append(QChar(qFromBigEndian<quint16>(text.data() + i)));
    }
    return name;
}

} // namespace

Result<UdfImage> UdfImage::open(QIODevice *device)
{
    UdfImage image(device);
    const auto sector = [device](qint64 index) {
        return device->seek(index * SectorSize) ? device->read(SectorSize) : QByteArray();
    };
    const QByteArray anchor = sector(256);
    if (tagOf(anchor) != AnchorTag) {
        return fail(ErrorCode::NotFound, i18n("The ISO file has no file system of the kind that Microsoft Windows uses."));
    }
    const qint64 count = std::min<qint64>(number<quint32>(anchor, 16) / SectorSize, MaxDescriptorBlocks);
    const qint64 first = number<quint32>(anchor, 20);
    std::optional<qint64> fileSet;
    for (qint64 i = 0; i < count; ++i) {
        const QByteArray data = sector(first + i);
        const quint16 tag = tagOf(data);
        if (tag == EndTag) {
            break;
        }
        if (tag == PartitionTag) {
            image.m_partition = number<quint32>(data, 188);
            image.m_partitionSize = number<quint32>(data, 192);
        } else if (tag == LogicalVolumeTag) {
            // One simple partition. Discs that are written to later have tables in between.
            const bool simple = number<quint32>(data, 212) == SectorSize && number<quint32>(data, 268) == 1 && number<quint8>(data, 440) == 1;
            if (!simple) {
                return damaged();
            }
            fileSet = number<quint32>(data, 252);
        }
    }
    if (!fileSet || image.m_partitionSize == 0) {
        return damaged();
    }
    const Result<QByteArray> set = image.readBlock(*fileSet);
    if (!set || tagOf(*set) != FileSetTag) {
        return damaged();
    }
    image.m_root = number<quint32>(*set, 404);
    return image;
}

Result<QByteArray> UdfImage::readBlock(qint64 block) const
{
    if (block < 0 || block >= m_partitionSize || !m_device->seek((m_partition + block) * SectorSize)) {
        return damaged();
    }
    QByteArray data = m_device->read(SectorSize);
    if (data.size() != SectorSize) {
        return damaged();
    }
    return data;
}

Status UdfImage::addExtents(File &file, QByteArrayView descriptors, int kind) const
{
    const qsizetype step = kind == 0 ? 8 : 16;
    qint64 known = 0;
    for (const File::Extent &extent : std::as_const(file.extents)) {
        known += extent.size;
    }
    for (qsizetype at = 0; at + step <= descriptors.size(); at += step) {
        const auto length = number<quint32>(descriptors, at);
        const qint64 size = length & 0x3fffffffU;
        const quint32 type = length >> 30U;
        const qint64 block = number<quint32>(descriptors, at + 4);
        if (size == 0) {
            break;
        }
        // Type 3 goes on in another block. A file on such a disc has at most a few dozen parts, which fit here.
        if (type == 3 || file.extents.size() >= MaxExtents || block + (size + SectorSize - 1) / SectorSize > m_partitionSize) {
            return damaged();
        }
        file.extents.append({.offset = type == 0 ? std::optional((m_partition + block) * SectorSize) : std::nullopt, .size = size});
        known += size;
    }
    return known >= file.size ? Status{} : Status(damaged());
}

Result<UdfImage::File> UdfImage::readEntry(qint64 block) const
{
    const Result<QByteArray> data = readBlock(block);
    if (!data) {
        return fail(data.error());
    }
    const quint16 tag = tagOf(*data);
    if (tag != FileEntryTag && tag != ExtendedFileEntryTag) {
        return damaged();
    }
    const qsizetype lengths = tag == FileEntryTag ? 168 : 208;
    const qint64 begin = lengths + 8 + static_cast<qint64>(number<quint32>(*data, lengths));
    const qint64 size = number<quint32>(*data, lengths + 4);
    if (begin + size > data->size()) {
        return damaged();
    }
    File file;
    file.size = static_cast<qint64>(number<quint64>(*data, 56));
    file.isFolder = number<quint8>(*data, 27) == 4;
    if (file.size < 0) {
        return damaged();
    }
    const QByteArrayView descriptors = QByteArrayView(*data).sliced(begin, size);
    const int kind = number<quint16>(*data, 34) % 8;
    if (kind == 3) {
        if (file.size > size) {
            return damaged();
        }
        file.embedded = descriptors.first(file.size).toByteArray();
        return file;
    }
    if (kind > 1) {
        return damaged();
    }
    if (const Status added = addExtents(file, descriptors, kind); !added) {
        return fail(added.error());
    }
    return file;
}

Result<QByteArray> UdfImage::read(const File &file, qint64 offset, qint64 size) const
{
    if (offset < 0 || size < 0 || offset > file.size || size > file.size - offset) {
        return damaged();
    }
    if (file.extents.isEmpty()) {
        return size == 0 || offset + size <= file.embedded.size() ? Result<QByteArray>(file.embedded.mid(offset, size)) : Result<QByteArray>(damaged());
    }
    QByteArray result;
    for (const File::Extent &extent : file.extents) {
        if (result.size() == size) {
            break;
        }
        if (offset >= extent.size) {
            offset -= extent.size;
            continue;
        }
        const qint64 part = std::min(extent.size - offset, size - result.size());
        if (!extent.offset) {
            result.append(part, '\0');
        } else {
            const QByteArray data = m_device->seek(*extent.offset + offset) ? m_device->read(part) : QByteArray();
            if (data.size() != part) {
                return damaged();
            }
            result += data;
        }
        offset = 0;
    }
    return result;
}

std::optional<qint64> UdfImage::lookUp(QByteArrayView folder, const QString &name) const
{
    constexpr quint32 Deleted = 4;
    constexpr quint32 Parent = 8;
    qsizetype at = 0;
    while (at + 38 <= folder.size()) {
        const QByteArrayView entry = folder.sliced(at);
        if (tagOf(entry) != FileIdentifierTag) {
            return {};
        }
        const auto flags = static_cast<quint32>(number<quint8>(entry, 18));
        const qsizetype nameSize = number<quint8>(entry, 19);
        const qsizetype nameBegin = 38 + static_cast<qsizetype>(number<quint16>(entry, 36));
        if (nameBegin + nameSize > entry.size()) {
            return {};
        }
        if ((flags & (Deleted | Parent)) == 0 && nameOf(entry.sliced(nameBegin, nameSize)).compare(name, Qt::CaseInsensitive) == 0) {
            return number<quint32>(entry, 24);
        }
        at += (nameBegin + nameSize + 3) / 4 * 4;
    }
    return {};
}

Result<UdfImage::File> UdfImage::find(const QString &path) const
{
    Result<File> file = readEntry(m_root);
    const QStringList names = path.split(u'/');
    for (const QString &name : names) {
        if (!file) {
            return file;
        }
        if (!file->isFolder || file->size > MaxFolderBytes) {
            return damaged();
        }
        const Result<QByteArray> folder = read(*file, 0, file->size);
        if (!folder) {
            return fail(folder.error());
        }
        const std::optional<qint64> block = lookUp(*folder, name);
        if (!block) {
            return fail(ErrorCode::NotFound, i18n("The ISO file does not contain %1.", path));
        }
        file = readEntry(*block);
    }
    return file;
}

} // namespace PlasmaVm
