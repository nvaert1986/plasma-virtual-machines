// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// What browsing a disk reads of a guest: its partitions, and the files below a mount (spec 014).

#include "browse/guestfiles.h"
#include "browse/partitiontable.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <sys/stat.h>
#include <unistd.h>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;
using PartitionTable::Content;
using PartitionTable::Part;

namespace
{

constexpr qint64 MiB = 1024LL * 1024;

template<typename T>
void put(QByteArray &disk, qint64 at, T value)
{
    qToLittleEndian(value, disk.data() + at);
}

void putText(QByteArray &disk, qint64 at, QByteArrayView text)
{
    disk.replace(at, text.size(), text);
}

PartitionTable::ReadAt readerOf(const QByteArray &disk)
{
    return [disk](qint64 offset, qint64 size) {
        return offset < 0 || offset >= disk.size() ? QByteArray() : disk.mid(offset, size);
    };
}

QList<Part> partsOf(const QByteArray &disk)
{
    return PartitionTable::read(readerOf(disk), disk.size());
}

struct GptLine {
    qint64 first = 0;
    qint64 last = 0;
    QString name;
};

void putGpt(QByteArray &disk, qint64 sector, qint64 header, qint64 entries, const QList<GptLine> &lines)
{
    putText(disk, header * sector, "EFI PART");
    put<qint64>(disk, (header * sector) + 72, entries);
    put<quint32>(disk, (header * sector) + 80, 128);
    put<quint32>(disk, (header * sector) + 84, 128);
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const qint64 at = (entries * sector) + (i * 128);
        putText(disk, at, "some kind of id!");
        put<qint64>(disk, at + 32, lines.at(i).first);
        put<qint64>(disk, at + 40, lines.at(i).last);
        for (qsizetype letter = 0; letter < lines.at(i).name.size(); ++letter) {
            put<quint16>(disk, at + 56 + (2 * letter), lines.at(i).name.at(letter).unicode());
        }
    }
}

void putMbrLine(QByteArray &disk, qint64 sector, int line, quint8 type, quint32 first, quint32 count)
{
    const qint64 at = (sector * 512) + 446 + (16LL * line);
    disk[at + 4] = static_cast<char>(type);
    put<quint32>(disk, at + 8, first);
    put<quint32>(disk, at + 12, count);
    putText(disk, (sector * 512) + 510, "\x55\xaa");
}

void putExt(QByteArray &disk, qint64 offset, const char *label)
{
    put<quint16>(disk, offset + 0x438, 0xef53);
    putText(disk, offset + 0x478, label);
}

} // namespace

class BrowseTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // BRW-3, BRW-21.
    void gpt()
    {
        QByteArray disk(8 * MiB, '\0');
        const QList<GptLine> lines{{2048, 4095, u"EFI"_s}, {}, {4096, 8191, u"with\u202emarks\n"_s}, {8192, 999999, u"beyond"_s}, {9000, 8999, u"backwards"_s}};
        putGpt(disk, 512, 1, 2, lines);
        putText(disk, 2048 * 512 + 3, "NTFS    ");
        putText(disk, 4096 * 512, "LUKS\xba\xbe");
        const QList<Part> parts = partsOf(disk);
        QCOMPARE(parts.size(), 2);
        QVERIFY((parts.at(0) == Part{1, 2048 * 512LL, 2048 * 512LL, u"EFI"_s, Content::Ntfs}));
        QVERIFY((parts.at(1) == Part{3, 4096 * 512LL, 4096 * 512LL, u"withmarks"_s, Content::Luks}));

        // The copy at the end counts when the first one is gone, and disks with sectors of 4096 bytes have their own places.
        QByteArray damaged(8 * MiB, '\0');
        putGpt(damaged, 512, (8 * MiB / 512) - 1, (8 * MiB / 512) - 40, lines.first(1));
        QCOMPARE(partsOf(damaged).size(), 1);
        QByteArray large(8 * MiB, '\0');
        putGpt(large, 4096, 1, 2, {{256, 511, u"large"_s}});
        QCOMPARE(partsOf(large).value(0).offset, 256 * 4096LL);

        // Sizes that make no sense.
        put<quint32>(disk, 512 + 84, 0xffffffff);
        QVERIFY(partsOf(disk).isEmpty());
        QVERIFY(partsOf({}).isEmpty());
        QVERIFY(partsOf(QByteArray(8 * MiB, '\0')).isEmpty());
    }

    void mbr()
    {
        QByteArray disk(8 * MiB, '\0');
        putMbrLine(disk, 0, 0, 0x83, 2048, 2048);
        putMbrLine(disk, 0, 1, 0x05, 4096, 8192);
        putExt(disk, 2048 * 512, "root");
        // Two inside, and then a third that points back to the first.
        putMbrLine(disk, 4096, 0, 0x07, 10, 100);
        putMbrLine(disk, 4096, 1, 0x05, 1000, 1000);
        putMbrLine(disk, 5096, 0, 0x82, 10, 200);
        putMbrLine(disk, 5096, 1, 0x05, 2000, 1000);
        putMbrLine(disk, 6096, 0, 0x83, 10, 300);
        putMbrLine(disk, 6096, 1, 0x05, 1000, 1000);
        putText(disk, (4106 * 512) + 3, "-FVE-FS-");
        putText(disk, (5106 * 512) + 4086, "SWAPSPACE2");
        const QList<Part> parts = partsOf(disk);
        QCOMPARE(parts.size(), 4);
        QVERIFY((parts.at(0) == Part{1, 2048 * 512LL, 2048 * 512LL, u"root"_s, Content::Ext}));
        QVERIFY((parts.at(1) == Part{5, 4106 * 512LL, 100 * 512LL, {}, Content::BitLocker}));
        QVERIFY((parts.at(2) == Part{6, 5106 * 512LL, 200 * 512LL, {}, Content::Swap}));
        QCOMPARE(parts.at(3).number, 7);
        QCOMPARE(parts.at(3).content, Content::Unknown);
    }

    // BRW-27: only what is recognised goes to the system, and what others build on never does.
    void contents()
    {
        const auto kindOf = [](qint64 at, QByteArrayView text) {
            QByteArray disk(MiB, '\0');
            putExt(disk, 0, "both");
            putText(disk, at, text);
            const QList<Part> parts = partsOf(disk);
            return parts.size() == 1 && parts.constFirst().number == 0 && parts.constFirst().size == MiB ? parts.constFirst().content : Content::Unknown;
        };
        QCOMPARE(kindOf(0, ""), Content::Ext);
        QCOMPARE(kindOf(512, "LABELONE"), Content::Lvm);
        QCOMPARE(kindOf(4096, "\xfc\x4e\x2b\xa9"), Content::Raid);
        QCOMPARE(kindOf(MiB - 8192, "\xfc\x4e\x2b\xa9"), Content::Raid);
        QCOMPARE(kindOf(MiB - 65536, "\xfc\x4e\x2b\xa9"), Content::Raid);
        QCOMPARE(kindOf(3, QByteArrayView("ReFS\0", 5)), Content::ReFs);
        QCOMPARE(kindOf(3, "EXFAT   "), Content::ExFat);
        QCOMPARE(kindOf(0, "XFSB"), Content::Xfs);
        QCOMPARE(kindOf(0x10040, "_BHRfS_M"), Content::Btrfs);
        for (const Content content : {Content::Unknown, Content::Luks, Content::BitLocker, Content::Lvm, Content::Raid, Content::Swap, Content::ReFs}) {
            QVERIFY(!PartitionTable::isMountable(content));
        }

        QByteArray stick(MiB, '\0');
        putText(stick, 510, "\x55\xaa");
        putText(stick, 82, "FAT32   ");
        putText(stick, 71, "HOLIDAY    ");
        QCOMPARE(partsOf(stick).value(0).content, Content::Fat);
        QCOMPARE(partsOf(stick).value(0).name, u"HOLIDAY"_s);
    }

    // BRW-11.
    void names_data()
    {
        QTest::addColumn<QByteArray>("name");
        QTest::addColumn<QString>("shown");
        QTest::newRow("plain") << QByteArray("caf\xc3\xa9.txt") << u"café.txt"_s;
        QTest::newRow("latin1") << QByteArray("caf\xe9.txt") << u"caf\\xe9.txt"_s;
        QTest::newRow("newline") << QByteArray("a\nb") << u"a\\x0ab"_s;
        QTest::newRow("turned") << QByteArray(
            "a\xe2\x80\xae"
            "txt.exe") << u"a\\xe2\\x80\\xaetxt.exe"_s;
        QTest::newRow("looks escaped") << QByteArray("a\\x41") << u"a\\x5cx41"_s;
        QTest::newRow("backslash") << QByteArray("C:\\dir") << u"C:\\dir"_s;
        QTest::newRow("cut off") << QByteArray("end\xe2\x80") << u"end\\xe2\\x80"_s;
        QTest::newRow("surrogate") << QByteArray("\xed\xa0\x80") << u"\\xed\\xa0\\x80"_s;
        QTest::newRow("smile") << QByteArray("\xf0\x9f\x98\x80") << u"😀"_s;
    }

    void names()
    {
        QFETCH(const QByteArray, name);
        QFETCH(const QString, shown);
        QCOMPARE(GuestFiles::shownName(name), shown);
        QCOMPARE(GuestFiles::nameFromShown(shown), name);
    }

    // BRW-8 to BRW-10, BRW-13.
    void files()
    {
        QTemporaryDir outside;
        const QDir base(outside.path());
        QVERIFY(base.mkpath(u"guest/etc/deep"_s));
        const auto write = [&base](const QString &path, const QByteArray &text) {
            QFile file(base.filePath(path));
            return file.open(QIODevice::WriteOnly) && file.write(text) == text.size();
        };
        QVERIFY(write(u"secret"_s, "of this computer"));
        QVERIFY(write(u"guest/etc/passwd"_s, "of the guest"));
        QVERIFY(write(u"guest/closed"_s, "x"));
        const QByteArray guest = QFile::encodeName(base.filePath(u"guest"_s));
        const auto place = [&guest](const QByteArray &name) -> QByteArray {
            return guest + '/' + name;
        };
        const auto link = [&place](const QByteArray &target, const QByteArray &name) {
            return ::symlink(target.constData(), place(name).constData()) == 0;
        };
        QCOMPARE(::chmod(place("closed").constData(), 0), 0);
        QVERIFY(link("/etc/passwd", "absolute"));
        QVERIFY(link("../../secret", "out"));
        QVERIFY(link("../../../../../etc/passwd", "etc/deep/up"));
        QVERIFY(link("/etc", "folder"));
        QVERIFY(link("round", "round"));
        QVERIFY(link("/proc/self/root" + guest + "/../secret", "magic"));
        QCOMPARE(::mkfifo(place("pipe").constData(), 0600), 0);

        const Result<GuestFiles::Root> root = GuestFiles::Root::open(base.filePath(u"guest"_s));
        QVERIFY(root.has_value());
        const auto contentOf = [&root](const QByteArray &path) {
            const Result<GuestFiles::OpenFile> file = root->openFile(path);
            return file ? file->read(100).value_or("nothing") : QByteArray("refused");
        };
        QCOMPARE(contentOf("etc/passwd"), "of the guest");
        QCOMPARE(contentOf("/etc/passwd"), "of the guest");
        QCOMPARE(contentOf("absolute"), "of the guest");
        QCOMPARE(contentOf("folder/passwd"), "of the guest");
        QCOMPARE(contentOf("etc/deep/up"), "of the guest");
        for (const QByteArray &path : {"out", "../secret", "magic", "round", "pipe", "etc", "closed", "", "none"}) {
            QCOMPARE(contentOf(path), "refused");
        }
        QVERIFY(!root->openFile(QByteArray("etc/passwd\0x", 12)).has_value());
        QVERIFY(root->openFile("closed").error().message.contains(u"Only another user"_s));

        const Result<QList<GuestFiles::Entry>> top = root->list({});
        QVERIFY(top.has_value());
        QHash<QByteArray, GuestFiles::Entry> byName;
        for (const GuestFiles::Entry &entry : *top) {
            byName.insert(entry.name, entry);
        }
        QCOMPARE(byName.size(), 8);
        QVERIFY(byName.value("etc").isFolder() && !byName.value("etc").isLink());
        QVERIFY(byName.value("folder").isFolder() && byName.value("folder").isLink());
        QVERIFY(byName.value("absolute").isFile());
        QCOMPARE(byName.value("absolute").target, "/etc/passwd");
        QCOMPARE(byName.value("out").target, "../../secret");
        QCOMPARE(byName.value("out").targetMode, 0U);
        QVERIFY(!byName.value("pipe").isFile() && !byName.value("pipe").isFolder());
        QCOMPARE(root->list("folder")->size(), 2);
        QCOMPARE(root->look("etc/passwd")->size, 12);
        QCOMPARE(root->look("etc/passwd")->name, "passwd");
        QCOMPARE(root->look("absolute")->target, "/etc/passwd");
        QVERIFY(!root->look("nothing").has_value());
        QVERIFY(!root->list("etc/passwd").has_value());

        const Result<GuestFiles::OpenFile> file = root->openFile("etc/passwd");
        QVERIFY(file->seek(7).has_value());
        QCOMPARE(file->read(100).value(), "guest");
        QCOMPARE(file->read(100).value(), "");
        QCOMPARE(::chmod(place("closed").constData(), 0600), 0);
    }
};

QTEST_GUILESS_MAIN(BrowseTest)

#include "browsetest.moc"
