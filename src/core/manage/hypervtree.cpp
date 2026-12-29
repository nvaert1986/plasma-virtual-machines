// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/hypervtree.h"

#include <KLocalizedString>

#include <QHash>
#include <QSet>
#include <QStringDecoder>
#include <QXmlStreamReader>
#include <QtEndian>

#include <optional>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

// Microsoft does not describe the binary file. This is what a file of Windows Server 2019 looks like; see the plan of
// spec 012. All numbers are little-endian and nothing is aligned.
constexpr quint32 HeaderSignature = 0x01282014;
constexpr quint64 HeaderBytes = 46;
constexpr quint64 SecondHeader = 0x1000;
constexpr quint32 KnownVersion = 0x400;
constexpr quint32 LogSignature = 0x01110003;
constexpr quint32 ObjectsSignature = 0x01110001;
constexpr quint64 FirstObjects = 0x2000;
constexpr quint64 ObjectBytes = 18;
constexpr quint16 KeysSignature = 2;
constexpr quint64 KeysHeaderBytes = 10;
constexpr quint64 KeyHeaderBytes = 21;
constexpr qsizetype MaxTables = 1024;

enum ObjectType : quint8 {
    MoreObjects = 1,
    Keys = 2
};
enum KeyType : quint8 {
    Free = 1,
    Int = 3,
    UInt = 4,
    String = 6,
    Bool = 8,
    Node = 9
};
constexpr quint32 ElsewhereFlag = 0x100;

std::unexpected<Error> unreadable(const QString &detail)
{
    return fail(ErrorCode::InvalidConfig, i18n("The settings of the Hyper-V machine cannot be read."), {detail});
}

/// Reads numbers from anywhere in the file; what is outside it is nothing.
class Bytes
{
public:
    explicit Bytes(const QByteArray &data)
        : m_data(data)
    {
    }
    [[nodiscard]] quint64 size() const
    {
        return static_cast<quint64>(m_data.size());
    }
    [[nodiscard]] bool has(quint64 offset, quint64 size) const
    {
        const auto all = this->size();
        return offset <= all && size <= all - offset;
    }
    template<typename T>
    [[nodiscard]] T number(quint64 offset) const
    {
        return has(offset, sizeof(T)) ? qFromLittleEndian<T>(m_data.constData() + offset) : T{};
    }
    [[nodiscard]] QByteArrayView part(quint64 offset, quint64 size) const
    {
        return has(offset, size) ? QByteArrayView(m_data).sliced(static_cast<qsizetype>(offset), static_cast<qsizetype>(size)) : QByteArrayView();
    }

private:
    const QByteArray &m_data;
};

quint32 checksum(QByteArrayView data)
{
    quint32 crc = 0xffffffff;
    for (const char byte : data) {
        crc ^= static_cast<quint32>(static_cast<quint8>(byte));
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1U) ^ (crc % 2 != 0 ? 0xedb88320U : 0U);
        }
    }
    return ~crc;
}

/// The place of the header that counts: of the whole ones the one that was written last.
std::optional<quint64> findHeader(const QByteArray &data)
{
    const Bytes bytes(data);
    std::optional<quint64> found;
    for (const quint64 place : {quint64{0}, SecondHeader}) {
        if (!bytes.has(place, HeaderBytes) || bytes.number<quint32>(place) != HeaderSignature) {
            continue;
        }
        QByteArray header = bytes.part(place, HeaderBytes).toByteArray();
        header.replace(4, 4, QByteArray(4, '\0'));
        if (checksum(header) != bytes.number<quint32>(place + 4)) {
            continue;
        }
        if (!found || bytes.number<quint16>(place + 8) > bytes.number<quint16>(*found + 8)) {
            found = place;
        }
    }
    return found;
}

struct KeyTable {
    quint16 sequence = 0;
    quint64 offset = 0;
    quint32 size = 0;
};

/// The newest table of keys for each number.
Result<QMap<quint16, KeyTable>> findKeyTables(const Bytes &bytes)
{
    QMap<quint16, KeyTable> tables;
    QList<quint64> waiting{FirstObjects};
    QSet<quint64> known{FirstObjects};
    // Tables do not overlap, so together they have no more entries than fit in the file.
    quint64 left = bytes.size() / ObjectBytes;
    while (!waiting.isEmpty()) {
        const quint64 place = waiting.takeFirst();
        if (bytes.number<quint32>(place) != ObjectsSignature) {
            return unreadable(i18n("A table is not where it should be."));
        }
        const auto count = bytes.number<quint32>(place + 4);
        for (quint64 i = 0; i < count && bytes.has(place + 8 + i * ObjectBytes, ObjectBytes); ++i) {
            if (left-- == 0) {
                return unreadable(i18n("The file has too many entries."));
            }
            const quint64 entry = place + 8 + i * ObjectBytes;
            const auto type = bytes.number<quint8>(entry);
            const auto offset = bytes.number<quint64>(entry + 5);
            const auto size = bytes.number<quint32>(entry + 13);
            if (bytes.number<quint8>(entry + 17) == 0) {
                continue;
            }
            if (type == MoreObjects && offset != 0) {
                if (known.size() < MaxTables && !known.contains(offset)) {
                    known.insert(offset);
                    waiting.append(offset);
                }
            } else if (type == Keys) {
                if (!bytes.has(offset, size) || size < KeysHeaderBytes || bytes.number<quint16>(offset) != KeysSignature) {
                    return unreadable(i18n("A table is not where it should be."));
                }
                const auto index = bytes.number<quint16>(offset + 2);
                const auto sequence = bytes.number<quint16>(offset + 4);
                if (!tables.contains(index) || tables.value(index).sequence < sequence) {
                    tables.insert(index, {sequence, offset, size});
                }
            }
        }
    }
    return tables;
}

struct Key {
    QString name;
    quint8 type = Free;
    /// Table and offset in it; table 0 is none.
    std::pair<quint16, quint32> parent;
    QString value;
};

QString textOf(QByteArrayView utf16)
{
    QStringDecoder decoder(QStringDecoder::Utf16LE, QStringDecoder::Flag::Stateless | QStringDecoder::Flag::ConvertInitialBom);
    QString text = decoder.decode(utf16.first(std::min<qsizetype>(utf16.size(), HyperVTree::MaxTextLength * 2) / 2 * 2));
    if (const qsizetype end = text.indexOf(QChar(u'\0')); end >= 0) {
        text.truncate(end);
    }
    return text;
}

/// @p place is where the value begins and @p size what the entry has for it.
QString valueOf(const Bytes &bytes, quint16 type, quint64 place, quint64 size)
{
    switch (type & 0xffU) {
    case Int:
        return size >= 8 ? QString::number(bytes.number<qint64>(place)) : QString();
    case UInt:
        return size >= 8 ? QString::number(bytes.number<quint64>(place)) : QString();
    case Bool:
        return size >= 4 && bytes.number<quint32>(place) != 0 ? u"true"_s : u"false"_s;
    case String: {
        if (size < 4) {
            return {};
        }
        const auto length = bytes.number<quint32>(place);
        if ((type & ElsewhereFlag) != 0) {
            return size >= 12 ? textOf(bytes.part(bytes.number<quint64>(place + 4), length)) : QString();
        }
        return textOf(bytes.part(place + 4, std::min<quint64>(length, size - 4)));
    }
    default:
        return {};
    }
}

} // namespace

bool HyperVTree::isBinary(const QByteArray &data)
{
    return Bytes(data).number<quint32>(0) == HeaderSignature || Bytes(data).number<quint32>(SecondHeader) == HeaderSignature;
}

Result<HyperVTree> HyperVTree::fromVmcx(const QByteArray &data)
{
    const Bytes bytes(data);
    const std::optional<quint64> header = findHeader(data);
    if (!header) {
        return unreadable(i18n("The beginning of the file is damaged."));
    }
    if (const auto version = bytes.number<quint32>(*header + 10); version != KnownVersion) {
        return unreadable(i18n("The file has the unknown format %1.", QString::number(version, 16)));
    }
    const auto log = bytes.number<quint64>(*header + 26);
    if (bytes.number<quint32>(log) != LogSignature) {
        return unreadable(i18n("A table is not where it should be."));
    }
    if (bytes.number<quint32>(log + 8) != 0) {
        return fail(ErrorCode::WrongState,
                    i18n("Hyper-V has not finished writing the settings of this machine. Start and stop it there once, or export it, and import that."));
    }
    const Result<QMap<quint16, KeyTable>> tables = findKeyTables(bytes);
    if (!tables) {
        return fail(tables.error());
    }

    QHash<std::pair<quint16, quint32>, Key> keys;
    quint64 total = 0;
    for (auto table = tables->cbegin(); table != tables->cend(); ++table) {
        total += table->size;
        if (total > bytes.size()) {
            return unreadable(i18n("The file has too many entries."));
        }
        quint64 place = KeysHeaderBytes;
        while (place + KeyHeaderBytes <= table->size) {
            const quint64 entry = table->offset + place;
            const auto type = bytes.number<quint16>(entry);
            const auto size = bytes.number<quint32>(entry + 2);
            const auto dataOffset = bytes.number<quint8>(entry + 20);
            if (size == 0) {
                break;
            }
            if (size < KeyHeaderBytes || size > table->size - place) {
                return unreadable(i18n("An entry is longer than its table."));
            }
            if ((type & 0xffU) != Free) {
                if (KeyHeaderBytes + dataOffset > size || dataOffset == 0) {
                    return unreadable(i18n("An entry is longer than its table."));
                }
                if (keys.size() >= MaxEntries) {
                    return unreadable(i18n("The file has too many entries."));
                }
                // The name ends with a zero, which the offset counts.
                const QString name = QString::fromUtf8(bytes.part(entry + KeyHeaderBytes, dataOffset - 1)).toLower();
                keys.insert({table.key(), static_cast<quint32>(place)},
                            {name,
                             static_cast<quint8>(type & 0xffU),
                             {bytes.number<quint16>(entry + 6), bytes.number<quint32>(entry + 8)},
                             valueOf(bytes, type, entry + KeyHeaderBytes + dataOffset, size - KeyHeaderBytes - dataOffset)});
            }
            place += size;
        }
    }

    HyperVTree tree;
    for (const Key &key : std::as_const(keys)) {
        if (key.type == Node) {
            continue;
        }
        QStringList path{key.name};
        auto parent = key.parent;
        while (parent.first != 0) {
            const auto above = keys.constFind(parent);
            if (above == keys.cend() || path.size() > MaxDepth) {
                return unreadable(i18n("The entries do not form a tree."));
            }
            path.prepend(above->name);
            parent = above->parent;
        }
        if (path.size() > 1 && path.constFirst() == "configuration"_L1) {
            path.removeFirst();
        }
        tree.m_values.insert(path.join(u'/'), key.value);
    }
    return tree;
}

Result<HyperVTree> HyperVTree::fromXml(const QByteArray &data)
{
    HyperVTree tree;
    QXmlStreamReader xml(data);
    QStringList path;
    bool inside = false;
    // Of the element that ends next, when it has no elements in it.
    QString text;
    while (!xml.atEnd()) {
        switch (xml.readNext()) {
        case QXmlStreamReader::DTD:
            // It can define entities.
            return unreadable(i18n("The file defines a document type."));
        case QXmlStreamReader::StartElement:
            if (!inside) {
                if (xml.name() != "configuration"_L1) {
                    return unreadable(i18n("The file does not describe a virtual machine."));
                }
                inside = true;
                break;
            }
            path.append(xml.name().toString().toLower());
            if (path.size() > MaxDepth || tree.m_values.size() >= MaxEntries) {
                return unreadable(i18n("The file has too many entries."));
            }
            text.clear();
            break;
        case QXmlStreamReader::Characters:
            text += xml.text();
            text.truncate(MaxTextLength);
            break;
        case QXmlStreamReader::EndElement:
            if (!path.isEmpty()) {
                if (const QString value = text.trimmed(); !value.isEmpty() || !tree.m_values.contains(path.join(u'/'))) {
                    tree.m_values.insert(path.join(u'/'), value);
                }
                path.removeLast();
            }
            text.clear();
            break;
        default:
            break;
        }
    }
    if (xml.hasError() || !inside) {
        return unreadable(i18n("Line %1: %2", xml.lineNumber(), xml.errorString()));
    }
    return tree;
}

QString HyperVTree::value(const QString &path) const
{
    return m_values.value(path.toLower());
}

bool HyperVTree::isTrue(const QString &path) const
{
    const QString text = value(path);
    return text.compare("true"_L1, Qt::CaseInsensitive) == 0 || text == "1"_L1;
}

QStringList HyperVTree::children(const QString &path) const
{
    const QString above = path.toLower() + u'/';
    QStringList names;
    QSet<QString> seen;
    for (auto it = m_values.lowerBound(above); it != m_values.cend() && it.key().startsWith(above); ++it) {
        const QString name = it.key().sliced(above.size()).section(u'/', 0, 0);
        // In the order of the whole paths, `a/b` can come after `a-c`.
        if (!name.isEmpty() && !seen.contains(name)) {
            seen.insert(name);
            names.append(name);
        }
    }
    return names;
}

} // namespace PlasmaVm
