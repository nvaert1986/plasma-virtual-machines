// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QtEndian>

#include <utility>

/// ISO files as Microsoft makes them, with nothing of Microsoft in them.
namespace InventedMedia
{

inline constexpr qsizetype Sector = 2048;

template<typename T>
void put(QByteArray &data, qsizetype offset, T value)
{
    if (data.size() < offset + qsizetype(sizeof(T))) {
        data.resize(offset + qsizetype(sizeof(T)), '\0');
    }
    qToLittleEndian<T>(value, data.data() + offset);
}

/// Fills in the kind and the sum of a structure of UDF.
inline QByteArray tagged(QByteArray data, quint16 kind)
{
    put<quint16>(data, 0, kind);
    data[4] = 0;
    quint8 sum = 0;
    for (qsizetype i = 0; i < 16; ++i) {
        sum = static_cast<quint8>(sum + static_cast<quint8>(data.at(i)));
    }
    data[4] = static_cast<char>(sum);
    return data;
}

/// One entry of a folder.
inline QByteArray folderEntry(const QString &name, quint32 block, quint8 flags = 0)
{
    QByteArray coded;
    if (!name.isEmpty()) {
        coded.append(char(16));
        for (const QChar character : name) {
            coded.append(char(character.unicode() >> 8U)).append(char(character.unicode() & 0xffU));
        }
    }
    QByteArray entry(38, '\0');
    entry[18] = static_cast<char>(flags);
    entry[19] = static_cast<char>(coded.size());
    put<quint32>(entry, 20, quint32(Sector));
    put<quint32>(entry, 24, block);
    entry += coded;
    entry.resize((entry.size() + 3) / 4 * 4, '\0');
    return tagged(entry, 257);
}

/// The place of a file or folder. Without extents the content is in it.
inline QByteArray fileEntry(bool folder, qint64 size, const QList<std::pair<quint32, quint32>> &extents, const QByteArray &embedded = {})
{
    QByteArray entry(176, '\0');
    entry[27] = folder ? 4 : 5;
    put<quint16>(entry, 34, extents.isEmpty() ? 3 : 0);
    put<quint64>(entry, 56, static_cast<quint64>(size));
    if (extents.isEmpty()) {
        put<quint32>(entry, 172, static_cast<quint32>(embedded.size()));
        entry += embedded;
    } else {
        put<quint32>(entry, 172, static_cast<quint32>(extents.size() * 8));
        for (const auto &[length, block] : extents) {
            put<quint32>(entry, entry.size(), length);
            put<quint32>(entry, entry.size(), block);
        }
    }
    return tagged(entry, 261);
}

/// A description of editions, as at the end of an `install.wim`.
inline QByteArray description(const QString &images)
{
    const QString text = QChar(0xfeff) + QStringLiteral("<WIM>") + images + QStringLiteral("</WIM>");
    QByteArray data;
    for (const QChar character : text) {
        data.append(char(character.unicode() & 0xffU)).append(char(character.unicode() >> 8U));
    }
    return data;
}

inline QString image(const QString &name, const QString &displayName, int build, int arch = 9, const QString &type = QStringLiteral("Client"))
{
    return QStringLiteral(
               "<IMAGE INDEX=\"1\"><DIRCOUNT>5</DIRCOUNT><WINDOWS><ARCH>%4</ARCH><INSTALLATIONTYPE>%5</INSTALLATIONTYPE><LANGUAGES><LANGUAGE>"
               "de-DE</LANGUAGE><LANGUAGE>en-GB</LANGUAGE><DEFAULT>en-GB</DEFAULT></LANGUAGES><VERSION><MAJOR>10</MAJOR><BUILD>%3</BUILD>"
               "</VERSION></WINDOWS><NAME>%1</NAME><DISPLAYNAME>%2</DISPLAYNAME></IMAGE>")
        .arg(name, displayName, QString::number(build), QString::number(arch), type);
}

/// An `install.wim` with only the description in it.
inline QByteArray wim(const QByteArray &description)
{
    QByteArray data(QByteArrayView("MSWIM\0\0\0", 8).toByteArray());
    data.resize(5000, '\0');
    put<quint64>(data, 72, static_cast<quint64>(description.size()) | (quint64(2) << 56U));
    put<quint64>(data, 80, static_cast<quint64>(data.size()));
    return data + description;
}

/// An ISO file with @p content as `sources/<name>`, in two parts that do not follow each other.
inline QByteArray iso(const QByteArray &content, const QString &name = QStringLiteral("install.wim"))
{
    constexpr quint32 Partition = 300;
    QList<QByteArray> blocks(8);
    blocks[0] = tagged(
        [] {
            QByteArray set(512, '\0');
            put<quint32>(set, 404, 1);
            return set;
        }(),
        256);
    const QByteArray root = folderEntry({}, 1, 8) + folderEntry(QStringLiteral("boot"), 7) + folderEntry(QStringLiteral("Sources"), 2);
    blocks[1] = fileEntry(true, root.size(), {}, root);
    const QByteArray sources = folderEntry({}, 1, 8) + folderEntry(name, 7, 4) + folderEntry(name.toUpper(), 4);
    blocks[2] = fileEntry(true, sources.size(), {{static_cast<quint32>(sources.size()), 3}});
    blocks[3] = sources;
    const qsizetype half = Sector;
    const auto rest = static_cast<quint32>(content.size() - half);
    blocks[4] = fileEntry(false, content.size(), {{static_cast<quint32>(half), 6}, {rest, 8}});
    blocks[5] = "not used";
    blocks[6] = content.first(half);
    blocks[7] = fileEntry(false, 0, {});
    for (qsizetype at = half; at < content.size(); at += Sector) {
        blocks.append(content.mid(at, Sector));
    }

    QByteArray anchor(512, '\0');
    put<quint32>(anchor, 16, quint32(4 * Sector));
    put<quint32>(anchor, 20, 260);
    QByteArray partition(512, '\0');
    put<quint32>(partition, 188, Partition);
    put<quint32>(partition, 192, static_cast<quint32>(blocks.size()));
    QByteArray volume(512, '\0');
    put<quint32>(volume, 212, quint32(Sector));
    put<quint32>(volume, 268, 1);
    volume[440] = 1;

    QByteArray data;
    const auto place = [&data](qsizetype sector, const QByteArray &what) {
        data.resize(std::max(data.size(), (sector + 1) * Sector), '\0');
        data.replace(sector * Sector, what.size(), what);
    };
    place(256, tagged(anchor, 2));
    place(260, tagged(partition, 5));
    place(261, tagged(volume, 6));
    place(262, tagged(QByteArray(512, '\0'), 8));
    for (qsizetype i = 0; i < blocks.size(); ++i) {
        place(Partition + i, blocks.at(i));
    }
    return data;
}

} // namespace InventedMedia
