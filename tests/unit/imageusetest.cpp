// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/imageuse.h"
#include "testsupport.h"
#include "util/paths.h"
#include "util/process.h"

#include <QDir>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;

namespace
{

void makeImage(const QStringList &arguments)
{
    const Result<ProcessOutput> made = runProcess(Paths::qemuImgBinary(), QStringList{u"create"_s, u"-q"_s} + arguments);
    QVERIFY(made);
    QCOMPARE(made->exitCode, 0);
}

KnownVm vmWith(const QString &folder, const QString &name, const QString &file)
{
    VmConfig config = TestSupport::sampleConfig();
    config.uuid = QUuid::createUuid();
    config.name = name;
    config.disks.resize(1);
    config.disks.first().file = file;
    config.disks.first().format = DiskFormat::Qcow2;
    return KnownVm{.folder = folder, .config = config, .error = {}};
}

QByteArray qcow2Head(quint32 version, quint64 features)
{
    QByteArray head(512, '\0');
    head.replace(0, 4, "QFI\xfb");
    qToBigEndian(version, head.data() + 4);
    qToBigEndian(features, head.data() + 72);
    return head;
}

QByteArray vmdkHead(quint64 capacity)
{
    QByteArray head(512, '\0');
    head.replace(0, 4, "KDMV");
    qToLittleEndian(capacity, head.data() + 12);
    return head;
}

} // namespace

class ImageUseTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        if (Paths::qemuImgBinary().isEmpty()) {
            QSKIP("qemu-img is not installed");
        }
    }

    // DOL-23: what has its content elsewhere is refused before QEMU sees it.
    void formats_data()
    {
        QTest::addColumn<QByteArray>("head");
        QTest::addColumn<QByteArray>("tail");
        QTest::addColumn<QString>("format");
        QTest::newRow("empty") << QByteArray() << QByteArray() << u"raw"_s;
        QTest::newRow("qcow2") << qcow2Head(3, 0) << QByteArray() << u"qcow2"_s;
        QTest::newRow("qcow2 in use") << qcow2Head(3, 1) << QByteArray() << u"qcow2"_s;
        QTest::newRow("qcow2 with a data file") << qcow2Head(3, 4) << QByteArray() << QString();
        QTest::newRow("qcow2 with a data file and more") << qcow2Head(3, 7) << QByteArray() << QString();
        QTest::newRow("old qcow2") << qcow2Head(2, 4) << QByteArray() << u"qcow2"_s;
        QTest::newRow("qcow2 cut off") << qcow2Head(3, 4).left(40) << QByteArray() << u"qcow2"_s;
        QTest::newRow("vmdk") << vmdkHead(2048) << QByteArray() << u"vmdk"_s;
        QTest::newRow("vmdk that is only a list") << vmdkHead(0) << QByteArray() << QString();
        QTest::newRow("vmdk list as text") << QByteArray("# Disk DescriptorFile\n") << QByteArray() << QString();
        QTest::newRow("vhdx") << QByteArray("vhdxfile....") << QByteArray() << u"vhdx"_s;
        QTest::newRow("vhd") << QByteArray(512, 'x') << QByteArray("conectix....") << u"vpc"_s;
        QTest::newRow("luks") << QByteArray("LUKS\xba\xbe") << QByteArray() << u"luks"_s;
    }

    void formats()
    {
        QFETCH(QByteArray, head);
        QFETCH(QByteArray, tail);
        QFETCH(QString, format);
        const Result<QString> found = ImageUse::formatOf(head, tail);
        QCOMPARE(found.value_or(QString()), format);
    }

    void properties()
    {
        const QTemporaryDir folder;
        const QString base = folder.filePath(u"base.qcow2"_s);
        makeImage({u"-f"_s, u"qcow2"_s, base, u"64M"_s});
        QCOMPARE(runProcess(Paths::qemuImgBinary(), {u"snapshot"_s, u"-c"_s, u"before"_s, base})->exitCode, 0);
        const Result<ImageUse::Properties> plain = ImageUse::properties(base, {});
        QVERIFY(plain);
        QCOMPARE(plain->format, u"qcow2"_s);
        QCOMPARE(plain->virtualSizeBytes, std::optional<qint64>(64LL * 1024 * 1024));
        QVERIFY(!plain->encrypted);
        QVERIFY(plain->backingFile.isEmpty());
        QCOMPARE(plain->snapshots.size(), 1);
        QCOMPARE(plain->snapshots.constFirst().name, u"before"_s);
        QVERIFY(plain->snapshots.constFirst().created.secsTo(QDateTime::currentDateTime()) < 60);

        // The base is only named, so it does not have to be there.
        const QString top = folder.filePath(u"top.qcow2"_s);
        makeImage({u"-f"_s, u"qcow2"_s, u"-F"_s, u"qcow2"_s, u"-b"_s, base, top});
        QVERIFY(QFile::remove(base));
        const Result<ImageUse::Properties> differences = ImageUse::properties(top, {});
        QVERIFY(differences);
        QCOMPARE(differences->backingFile, base);

        QVERIFY(!ImageUse::properties(base, {}));
        QVERIFY(!ImageUse::properties(folder.path(), {}));
        QVERIFY(!ImageUse::properties(u"/dev/null"_s, {}));
    }

    void users()
    {
        const QTemporaryDir folder;
        const QString base = folder.filePath(u"one/base.qcow2"_s);
        const QString top = folder.filePath(u"two/top.qcow2"_s);
        QVERIFY(QDir(folder.path()).mkpath(u"one"_s) && QDir(folder.path()).mkpath(u"two"_s));
        makeImage({u"-f"_s, u"qcow2"_s, base, u"1M"_s});
        makeImage({u"-f"_s, u"qcow2"_s, u"-F"_s, u"qcow2"_s, u"-b"_s, base, top});
        const QList<KnownVm> vms{vmWith(folder.filePath(u"one"_s), u"one"_s, u"base.qcow2"_s),
                                 vmWith(folder.filePath(u"two"_s), u"two"_s, u"top.qcow2"_s),
                                 KnownVm{.folder = u"/nonexistent"_s, .config = {}, .error = Error{}}};
        QCOMPARE(ImageUse::all(vms).size(), 2);
        const QList<ImageUse::User> ofBase = ImageUse::usersOf(base, vms);
        QCOMPARE(ofBase.size(), 2);
        QCOMPARE(ofBase.at(0).name, u"one"_s);
        QVERIFY(!ofBase.at(0).asBase);
        QCOMPARE(ofBase.at(1).name, u"two"_s);
        QVERIFY(ofBase.at(1).asBase);
        // Also by another name of the same file.
        const QString link = folder.filePath(u"link.qcow2"_s);
        QVERIFY(QFile::link(top, link));
        QCOMPARE(ImageUse::usersOf(link, vms).size(), 1);
        QVERIFY(ImageUse::usersOf(folder.filePath(u"other.qcow2"_s), vms).isEmpty());
    }

    // DOL-18.
    void marks()
    {
        QVERIFY(ImageUse::marksAreShown());
        QVERIFY(ImageUse::showMarks(false));
        QVERIFY(!ImageUse::marksAreShown());
        QVERIFY(ImageUse::showMarks(true));
        QVERIFY(ImageUse::marksAreShown());
        TestSupport::writeTestFile(QDir(Paths::configDir()).filePath(u"marks.json"_s), "nonsense");
        QVERIFY(ImageUse::marksAreShown());
    }
};

int main(int argc, char **argv)
{
    const QTemporaryDir home;
    qputenv("XDG_CONFIG_HOME", home.path().toLocal8Bit());
    QCoreApplication application(argc, argv);
    ImageUseTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "imageusetest.moc"
