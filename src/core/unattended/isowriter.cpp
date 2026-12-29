// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/isowriter.h"

#include <KLocalizedString>

#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::IsoWriter
{

namespace
{

constexpr qsizetype Sector = 2048;

/// The places in the image, in sectors. One sector is enough for each table with this few files.
enum Place : quint32 {
    Primary = 16,
    Joliet = 17,
    Terminator = 18,
    PathLittle = 19,
    PathBig = 20,
    JolietPathLittle = 21,
    JolietPathBig = 22,
    Root = 23,
    JolietRoot = 24,
    FirstFile = 25,
};
/// With a boot image: its record is right after the first volume, and the table of what can be started before the files.
constexpr quint32 BootRecord = 17;
constexpr quint32 BootTable = 26;
quint32 withBoot(Place place, bool boot)
{
    return place == Primary || !boot ? place : place + (place == FirstFile ? 2 : 1);
}

template<typename T>
void putLittle(QByteArray &data, qsizetype offset, T value)
{
    qToLittleEndian<T>(value, data.data() + offset);
}
template<typename T>
void putBig(QByteArray &data, qsizetype offset, T value)
{
    qToBigEndian<T>(value, data.data() + offset);
}
/// ISO 9660 has most numbers twice: once for each kind of processor.
void putBoth32(QByteArray &data, qsizetype offset, quint32 value)
{
    putLittle<quint32>(data, offset, value);
    putBig<quint32>(data, offset + 4, value);
}
void putBoth16(QByteArray &data, qsizetype offset, quint16 value)
{
    putLittle<quint16>(data, offset, value);
    putBig<quint16>(data, offset + 2, value);
}

QByteArray wide(const QString &text)
{
    QByteArray data(text.size() * 2, '\0');
    for (qsizetype i = 0; i < text.size(); ++i) {
        putBig<quint16>(data, i * 2, text.at(i).unicode());
    }
    return data;
}

/// A text of a fixed size, filled with spaces.
void putText(QByteArray &data, qsizetype offset, qsizetype size, const QString &text, bool joliet)
{
    QByteArray field = joliet ? wide(text.leftJustified(size / 2, u' ')) : text.leftJustified(size, u' ').toLatin1();
    field.resize(size, '\0');
    data.replace(offset, size, field);
}

QByteArray directoryRecord(const QByteArray &name, quint32 sector, quint32 size, bool folder, const QDateTime &time)
{
    QByteArray record(33, '\0');
    putBoth32(record, 2, sector);
    putBoth32(record, 10, size);
    const QDate date = time.date();
    const QTime clock = time.time();
    const std::array<int, 6> parts{date.year() - 1900, date.month(), date.day(), clock.hour(), clock.minute(), clock.second()};
    for (std::size_t i = 0; i < parts.size(); ++i) {
        record[18 + static_cast<qsizetype>(i)] = static_cast<char>(parts.at(i));
    }
    record[25] = folder ? 2 : 0;
    putBoth16(record, 28, 1);
    record[32] = static_cast<char>(name.size());
    record += name;
    if (record.size() % 2 != 0) {
        record.append('\0');
    }
    record[0] = static_cast<char>(record.size());
    return record;
}

/// Eight characters and three, as the oldest readers want them, different for each file.
QByteArray shortName(const QString &name, qsizetype index)
{
    static const QRegularExpression others(u"[^A-Z0-9]"_s);
    const qsizetype dot = name.lastIndexOf(u'.');
    QString base = (dot < 0 ? name : name.first(dot)).toUpper().remove(others).left(6);
    const QString extension = dot < 0 ? QString() : name.sliced(dot + 1).toUpper().remove(others).left(3);
    base += QString::number(index, 16).rightJustified(2, u'0').toUpper();
    return QString(base + u'.' + extension + u";1"_s).toLatin1();
}

QByteArray volume(bool joliet, const QString &label, quint32 sectors, const QDateTime &time, bool boot, quint32 pathSize)
{
    QByteArray data(Sector, '\0');
    data[0] = joliet ? 2 : 1;
    data.replace(1, 5, "CD001");
    data[6] = 1;
    putText(data, 8, 32, {}, joliet);
    putText(data, 40, 32, label, joliet);
    putBoth32(data, 80, sectors);
    if (joliet) {
        // Unicode with all characters.
        data.replace(88, 3, "%/E");
    }
    putBoth16(data, 120, 1);
    putBoth16(data, 124, 1);
    putBoth16(data, 128, static_cast<quint16>(Sector));
    putBoth32(data, 132, pathSize);
    putLittle<quint32>(data, 140, withBoot(joliet ? JolietPathLittle : PathLittle, boot));
    putBig<quint32>(data, 148, withBoot(joliet ? JolietPathBig : PathBig, boot));
    data.replace(156, 34, directoryRecord(QByteArray(1, '\0'), withBoot(joliet ? JolietRoot : Root, boot), static_cast<quint32>(Sector), true, time));
    for (const auto &[offset, size] : {std::pair{190, 128}, {318, 128}, {446, 128}, {574, 128}, {702, 37}, {739, 37}, {776, 37}}) {
        putText(data, offset, size, {}, joliet);
    }
    const QByteArray stamp = time.toString(u"yyyyMMddHHmmss00"_s).toLatin1() + '\0';
    const QByteArray never = QByteArray(16, '0') + '\0';
    data.replace(813, 17, stamp);
    data.replace(830, 17, stamp);
    data.replace(847, 17, never);
    data.replace(864, 17, never);
    data[881] = 1;
    return data;
}

struct Entry {
    QByteArray name;
    quint32 sector = 0;
    quint32 size = 0;
    bool isFolder = false;
};

/// A folder of the disc, once with short names and once with those of Joliet.
struct Folder {
    /// Such as `EFI/debian`. Empty for the first one, which holds all others.
    QString path;
    qsizetype parent = 0;
    quint32 sector = 0;
    quint32 jolietSector = 0;
    QList<Entry> entries = {};
    QList<Entry> jolietEntries = {};
};

QByteArray folderData(quint32 place, quint32 parent, QList<Entry> entries, const QDateTime &time)
{
    std::ranges::sort(entries, {}, &Entry::name);
    QByteArray data = directoryRecord(QByteArray(1, '\0'), place, static_cast<quint32>(Sector), true, time);
    data += directoryRecord(QByteArray(1, '\1'), parent, static_cast<quint32>(Sector), true, time);
    for (const Entry &entry : std::as_const(entries)) {
        data += directoryRecord(entry.name, entry.sector, entry.size, entry.isFolder, time);
    }
    return data;
}

struct PathTable {
    QByteArray data;
    quint32 size = 0;
};
/// The number of a folder is its place in the list, which has parents before their children.
PathTable pathTable(const QList<Folder> &folders, bool joliet, bool big)
{
    QByteArray data;
    for (const Folder &folder : folders) {
        const QString last = folder.path.section(u'/', -1);
        QByteArray name(1, '\0');
        if (!last.isEmpty()) {
            name = joliet ? wide(last) : last.toUpper().toLatin1();
        }
        QByteArray record(8, '\0');
        record[0] = static_cast<char>(name.size());
        const quint32 sector = joliet ? folder.jolietSector : folder.sector;
        const auto parent = static_cast<quint16>(folder.parent + 1);
        if (big) {
            putBig<quint32>(record, 2, sector);
            putBig<quint16>(record, 6, parent);
        } else {
            putLittle<quint32>(record, 2, sector);
            putLittle<quint16>(record, 6, parent);
        }
        record += name;
        if (record.size() % 2 != 0) {
            record.append('\0');
        }
        data += record;
    }
    const auto size = static_cast<quint32>(data.size());
    data.resize(Sector, '\0');
    return {.data = data, .size = size};
}

/// Says where the table is (El Torito).
QByteArray bootRecord()
{
    QByteArray data(Sector, '\0');
    data.replace(1, 5, "CD001");
    data[6] = 1;
    data.replace(7, 23, "EL TORITO SPECIFICATION");
    putLittle<quint32>(data, 71, BootTable);
    return data;
}

/// One entry, for UEFI.
QByteArray bootTable(quint32 sector, qsizetype size)
{
    QByteArray data(Sector, '\0');
    data[0] = 1;
    data[1] = '\xef';
    data[30] = '\x55';
    data[31] = '\xaa';
    quint16 sum = 0;
    for (qsizetype i = 0; i < 32; i += 2) {
        sum = static_cast<quint16>(sum + qFromLittleEndian<quint16>(data.constData() + i));
    }
    putLittle<quint16>(data, 28, static_cast<quint16>(-sum));
    data[32] = '\x88';
    putLittle<quint16>(data, 38, static_cast<quint16>((size + 511) / 512));
    putLittle<quint32>(data, 40, sector);
    return data;
}

} // namespace

Result<QByteArray> make(const QString &label, const QList<File> &files, const QDateTime &time, const QByteArray &bootImage)
{
    static const QRegularExpression labelExpression(u"^[A-Za-z0-9_-]{1,16}\\z"_s);
    // Folders have short names, which are the same for every reader.
    static const QRegularExpression nameExpression(u"^(?:[A-Za-z0-9_]{1,16}/){0,3}[A-Za-z0-9_][A-Za-z0-9_.-]*\\z"_s);
    const Error badNames{ErrorCode::Usage, i18n("The ISO file cannot be made with these names."), {}};
    const QDateTime utc = time.toUTC();
    const bool boot = !bootImage.isEmpty();
    if (!labelExpression.match(label).hasMatch() || files.size() > MaxFiles || !utc.isValid() || utc.date().year() < 1900 || utc.date().year() > 2155) {
        return fail(badNames);
    }
    if (bootImage.size() > MaxFileBytes) {
        return fail(ErrorCode::Usage, i18n("%1 is too large.", label));
    }
    QSet<QString> names;
    QList<QStringList> paths;
    for (const File &file : files) {
        const bool isNew = !names.contains(file.name.toLower());
        names.insert(file.name.toLower());
        if (!isNew || file.name.size() > MaxNameSize || !nameExpression.match(file.name).hasMatch()) {
            return fail(badNames);
        }
        if (file.content.size() > MaxFileBytes) {
            return fail(ErrorCode::Usage, i18n("%1 is too large.", file.name));
        }
        QStringList path = file.name.split(u'/');
        for (path.removeLast(); !path.isEmpty(); path.removeLast()) {
            if (!paths.contains(path)) {
                paths.append(path);
            }
        }
    }
    // By depth first, as the tables of paths want it.
    std::ranges::sort(paths, [](const QStringList &one, const QStringList &other) {
        return one.size() != other.size() ? one.size() < other.size() : one < other;
    });
    QList<Folder> folders{Folder{.path = {}, .sector = withBoot(Root, boot), .jolietSector = withBoot(JolietRoot, boot)}};
    const auto indexOf = [&folders](const QString &path) {
        return static_cast<qsizetype>(std::distance(folders.cbegin(), std::ranges::find(std::as_const(folders), path, &Folder::path)));
    };
    quint32 firstFile = withBoot(FirstFile, boot);
    for (const QStringList &path : std::as_const(paths)) {
        const QString whole = path.join(u'/');
        const bool isOther = std::ranges::any_of(std::as_const(folders), [&whole](const Folder &folder) {
            return folder.path.compare(whole, Qt::CaseInsensitive) == 0;
        });
        if (names.contains(whole.toLower()) || isOther) {
            return fail(badNames);
        }
        const qsizetype parent = indexOf(whole.section(u'/', 0, -2));
        const auto size = static_cast<quint32>(Sector);
        folders[parent].entries.append({.name = path.constLast().toUpper().toLatin1(), .sector = firstFile, .size = size, .isFolder = true});
        folders[parent].jolietEntries.append({.name = wide(path.constLast()), .sector = firstFile + 1, .size = size, .isFolder = true});
        folders.append({.path = whole, .parent = parent, .sector = firstFile, .jolietSector = firstFile + 1});
        firstFile += 2;
    }

    QByteArray contents = bootImage;
    contents.resize((contents.size() + Sector - 1) / Sector * Sector, '\0');
    for (qsizetype i = 0; i < files.size(); ++i) {
        const File &file = files.at(i);
        const QString name = file.name.section(u'/', -1);
        const auto sector = static_cast<quint32>(firstFile + (contents.size() / Sector));
        const auto size = static_cast<quint32>(file.content.size());
        Folder &folder = folders[indexOf(file.name.section(u'/', 0, -2))];
        folder.entries.append({.name = shortName(name, i), .sector = sector, .size = size});
        folder.jolietEntries.append({.name = wide(name + u";1"_s), .sector = sector, .size = size});
        contents += file.content;
        contents.resize((contents.size() + Sector - 1) / Sector * Sector, '\0');
    }
    // Some readers look a little further than the end.
    contents.append(16 * Sector, '\0');
    const auto sectors = static_cast<quint32>(firstFile + (contents.size() / Sector));

    QByteArray image(firstFile * Sector, '\0');
    const auto put = [&image](quint32 sector, const QByteArray &data) {
        image.replace(static_cast<qsizetype>(sector) * Sector, data.size(), data);
    };
    const auto place = [&put, boot](Place where, const QByteArray &data) {
        put(withBoot(where, boot), data);
    };
    for (const Folder &one : std::as_const(folders)) {
        const Folder &parent = folders.at(one.parent);
        const QByteArray joliet = folderData(one.jolietSector, parent.jolietSector, one.jolietEntries, utc);
        if (joliet.size() > Sector) {
            return fail(badNames);
        }
        put(one.sector, folderData(one.sector, parent.sector, one.entries, utc));
        put(one.jolietSector, joliet);
    }
    const PathTable little = pathTable(folders, false, false);
    const PathTable jolietLittle = pathTable(folders, true, false);
    place(Primary, volume(false, label, sectors, utc, boot, little.size));
    place(Joliet, volume(true, label, sectors, utc, boot, jolietLittle.size));
    place(Terminator,
          QByteArrayView("\xff"
                         "CD001\1",
                         7)
              .toByteArray());
    place(PathLittle, little.data);
    place(PathBig, pathTable(folders, false, true).data);
    place(JolietPathLittle, jolietLittle.data);
    place(JolietPathBig, pathTable(folders, true, true).data);
    if (boot) {
        put(BootRecord, bootRecord());
        put(BootTable, bootTable(firstFile, bootImage.size()));
    }
    return image + contents;
}

} // namespace PlasmaVm::IsoWriter
