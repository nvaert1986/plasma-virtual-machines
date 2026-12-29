// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringEncoder>
#include <QVariant>
#include <QtEndian>

/// Makes the settings of an invented machine of Hyper-V, as a binary file and as XML. No file of a real one is needed.
namespace InventedHyperV
{

/// Paths without the root, with a text, a number or a truth.
using Entries = QList<std::pair<QString, QVariant>>;

template<typename T>
void put(QByteArray &to, T number)
{
    char raw[sizeof(T)];
    qToLittleEndian(number, raw);
    to.append(raw, sizeof(T));
}

inline QByteArray utf16(const QString &text)
{
    QStringEncoder encoder(QStringEncoder::Utf16LE);
    return QByteArray(encoder.encode(text)) + QByteArray(2, '\0');
}

/// CRC-32, as zlib has it.
inline quint32 checksum(const QByteArray &data)
{
    quint32 crc = 0xffffffff;
    for (const char byte : data) {
        crc ^= static_cast<quint8>(byte);
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (crc % 2 != 0 ? 0xedb88320 : 0);
        }
    }
    return ~crc;
}

inline QByteArray header(quint16 sequence, quint32 version = 0x400)
{
    QByteArray made;
    put<quint32>(made, 0x01282014);
    put<quint32>(made, 0);
    put<quint16>(made, sequence);
    put<quint32>(made, version);
    put<quint64>(made, 0);
    put<quint32>(made, 0x1000);
    put<quint64>(made, 0xa000);
    put<quint64>(made, 0x1000);
    put<quint32>(made, 0x1000);
    qToLittleEndian<quint32>(checksum(made), made.data() + 4);
    return made.leftJustified(0x1000, '\0');
}

/// The nodes are in one table and the values in a second one, as in a file that grew. Long texts are outside them.
inline QByteArray binary(const Entries &entries, quint32 pending = 0, quint16 tableSequence = 5)
{
    constexpr quint32 TableBytes = 0x8000;
    constexpr quint32 FirstTable = 0xb000;
    QByteArray nodes;
    QByteArray values;
    QByteArray outside;
    for (QByteArray *table : {&nodes, &values}) {
        put<quint16>(*table, 2);
        put<quint16>(*table, table == &nodes ? 1 : 2);
        put<quint16>(*table, tableSequence);
        put<quint32>(*table, 0);
    }
    const auto add = [](QByteArray &table, quint16 type, quint32 parent, const QString &name, const QByteArray &data) {
        const auto place = static_cast<quint32>(table.size());
        const QByteArray text = name.toUtf8() + '\0';
        put<quint16>(table, type);
        put<quint32>(table, static_cast<quint32>(21 + text.size() + data.size()));
        put<quint16>(table, parent == 0 ? 0 : 1);
        put<quint32>(table, parent);
        put<quint32>(table, 0);
        put<quint32>(table, 0);
        put<quint8>(table, static_cast<quint8>(text.size()));
        table += text + data;
        return place;
    };
    QHash<QString, quint32> places{{QString(), add(nodes, 9, 0, QStringLiteral("configuration"), QByteArray(12, '\0'))}};
    // What was deleted stays in the table.
    add(values, 1, 0, QStringLiteral("old"), QByteArray(8, 'x'));
    for (const auto &[path, value] : entries) {
        const QStringList names = path.split(QLatin1Char('/'));
        QString above;
        for (qsizetype i = 0; i + 1 < names.size(); ++i) {
            const QString here = above + QLatin1Char('/') + names.at(i);
            if (!places.contains(here)) {
                places.insert(here, add(nodes, 9, places.value(above), names.at(i), QByteArray(12, '\0')));
            }
            above = here;
        }
        QByteArray data;
        quint16 type = 6;
        if (value.typeId() == QMetaType::Bool) {
            type = 8;
            put<quint32>(data, value.toBool() ? 1 : 0);
        } else if (value.typeId() == QMetaType::Int) {
            type = 3;
            put<qint64>(data, value.toInt());
        } else {
            const QByteArray text = utf16(value.toString());
            put<quint32>(data, static_cast<quint32>(text.size()));
            if (text.size() > 0x800) {
                type |= 0x100;
                put<quint64>(data, FirstTable + 2 * TableBytes + static_cast<quint64>(outside.size()));
                outside += text;
            } else {
                data += text;
            }
        }
        add(values, type, places.value(above), names.constLast(), data);
    }
    QByteArray objects;
    put<quint32>(objects, 0x01110001);
    put<quint32>(objects, 4);
    // An older copy of the values, which must not count, and a free place.
    const quint32 oldTable = FirstTable + 2 * TableBytes + static_cast<quint32>(outside.size());
    QByteArray old = values.first(10);
    old[4] = 1;
    for (const auto &[type, offset, size, used] : {std::tuple<quint8, quint32, quint32, quint8>{2, oldTable, 10, 1},
                                                   {2, FirstTable, TableBytes, 1},
                                                   {2, FirstTable + TableBytes, TableBytes, 1},
                                                   {2, 0, 0, 0}}) {
        put<quint8>(objects, type);
        put<quint32>(objects, 0);
        put<quint64>(objects, offset);
        put<quint32>(objects, size);
        put<quint8>(objects, used);
    }
    QByteArray log;
    put<quint32>(log, 0x01110003);
    put<quint32>(log, 0);
    put<quint32>(log, pending);
    return header(7) + header(6) + objects.leftJustified(0x8000, '\0') + log.leftJustified(0x1000, '\0') + nodes.leftJustified(TableBytes, '\0')
        + values.leftJustified(TableBytes, '\0') + outside + old;
}

/// As Windows Server 2012 R2 writes it: in UTF-16.
inline QByteArray xml(const Entries &entries)
{
    QString text = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-16\" standalone=\"yes\"?>\n<configuration>\n");
    for (const auto &[path, value] : entries) {
        const QStringList names = path.split(QLatin1Char('/'));
        for (qsizetype i = 0; i + 1 < names.size(); ++i) {
            text += QLatin1Char('<') + names.at(i) + QStringLiteral(">\n  ");
        }
        const bool truth = value.typeId() == QMetaType::Bool;
        text += QStringLiteral("<%1 type=\"%2\">").arg(names.constLast(), truth ? QStringLiteral("bool") : QStringLiteral("string"))
            + (truth ? (value.toBool() ? QStringLiteral("True") : QStringLiteral("False")) : value.toString().toHtmlEscaped())
            + QStringLiteral("</%1>\n").arg(names.constLast());
        for (qsizetype i = names.size() - 2; i >= 0; --i) {
            text += QStringLiteral("</") + names.at(i) + QStringLiteral(">\n");
        }
    }
    text += QStringLiteral("</configuration>\n");
    QStringEncoder encoder(QStringEncoder::Utf16LE, QStringEncoder::Flag::WriteBom);
    return encoder.encode(text);
}

} // namespace InventedHyperV
