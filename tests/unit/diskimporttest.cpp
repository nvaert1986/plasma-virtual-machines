// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "storage/diskimport.h"
#include "util/paths.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

class DiskImportTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QString m_qemuImg;

    QString path(const QString &name) const
    {
        return m_dir.filePath(name);
    }

    static QByteArray contentOf(const QString &file)
    {
        QFile opened(file);
        return opened.open(QIODevice::ReadOnly) ? opened.readAll() : QByteArray();
    }

    bool qemuImg(const QStringList &arguments) const
    {
        return QProcess::execute(m_qemuImg, arguments) == 0;
    }

private Q_SLOTS:
    void initTestCase()
    {
        m_qemuImg = Paths::qemuImgBinary();
        if (m_qemuImg.isEmpty()) {
            QSKIP("qemu-img is not installed");
        }
        // Content with a recognisable pattern, so a wrong conversion shows.
        QFile raw(path(u"content.raw"_s));
        QVERIFY(raw.open(QIODevice::WriteOnly));
        for (int i = 0; i < 4096; ++i) {
            raw.write(QByteArray::number(i).leftJustified(1024, i % 3 == 0 ? '\0' : 'x'));
        }
    }

    // IMP-1: every format comes in with its content intact, and the source untouched.
    void formats_data()
    {
        QTest::addColumn<QString>("format");
        QTest::addColumn<QStringList>("options");
        QTest::newRow("vdi") << u"vdi"_s << QStringList{};
        QTest::newRow("vdi fixed") << u"vdi"_s << QStringList{u"-o"_s, u"static=on"_s};
        QTest::newRow("vmdk") << u"vmdk"_s << QStringList{};
        QTest::newRow("vmdk split") << u"vmdk"_s << QStringList{u"-o"_s, u"subformat=twoGbMaxExtentSparse"_s};
        QTest::newRow("vmdk stream") << u"vmdk"_s << QStringList{u"-o"_s, u"subformat=streamOptimized"_s};
        QTest::newRow("vhd") << u"vpc"_s << QStringList{u"-o"_s, u"force_size=on"_s};
        // qemu-img itself takes this one for a raw image.
        QTest::newRow("vhd fixed") << u"vpc"_s << QStringList{u"-o"_s, u"subformat=fixed,force_size=on"_s};
        QTest::newRow("vhdx") << u"vhdx"_s << QStringList{};
        QTest::newRow("qcow2") << u"qcow2"_s << QStringList{};
    }

    void formats()
    {
        QFETCH(QString, format);
        QFETCH(QStringList, options);
        const QString source = path(u"source, one.img"_s);
        const QString target = path(u"target.qcow2"_s);
        QFile::remove(source);
        QFile::remove(target);
        QVERIFY(qemuImg(QStringList{u"convert"_s, u"-f"_s, u"raw"_s, u"-O"_s, format} + options + QStringList{path(u"content.raw"_s), source}));
        const QByteArray before = contentOf(source);

        const Result<ImageInfo> info = DiskImport::inspect(m_qemuImg, source);
        QVERIFY2(info.has_value(), qPrintable(info ? QString() : info.error().fullText()));
        QCOMPARE(info->format, format);
        QList<int> reports;
        const TaskControl control{[&reports](int percent) { reports.append(percent); }, {}};
        const Status converted = DiskImport::convert(m_qemuImg, source, info->format, target, control);
        QVERIFY2(converted.has_value(), qPrintable(converted ? QString() : converted.error().fullText()));
        QCOMPARE(reports.constLast(), 100);
        QVERIFY(contentOf(source) == before);
        QCOMPARE(QemuImg::info(m_qemuImg, target)->format, u"qcow2"_s);
        QVERIFY(qemuImg({u"compare"_s, u"-q"_s, u"-f"_s, u"raw"_s, u"-F"_s, u"qcow2"_s, path(u"content.raw"_s), target}));
        QVERIFY(!QFile::exists(target + u".part"_s));
    }

    // IMP-2.
    void unknownContentIsRaw()
    {
        const Result<ImageInfo> info = DiskImport::inspect(m_qemuImg, path(u"content.raw"_s));
        QVERIFY(info.has_value());
        QCOMPARE(info->format, u"raw"_s);
    }

    // IMP-3: images that read other files are refused.
    void referencesAreRefused()
    {
        const QString secret = path(u"secret.txt"_s);
        QFile file(secret);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray(1024, 's'));
        file.close();
        QVERIFY(QDir().mkpath(path(u"images"_s)));

        const QString flat = path(u"images/flat.vmdk"_s);
        QFile descriptor(flat);
        QVERIFY(descriptor.open(QIODevice::WriteOnly));
        descriptor.write("# Disk DescriptorFile\nversion=1\nCID=1\nparentCID=ffffffff\ncreateType=\"monolithicFlat\"\nRW 2 FLAT \"" + secret.toUtf8() + "\" 0\n");
        descriptor.close();
        const QString backed = path(u"images/backed.qcow2"_s);
        QVERIFY(qemuImg({u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, u"-b"_s, path(u"content.raw"_s), u"-F"_s, u"raw"_s, backed}));
        const QString external = path(u"images/external.qcow2"_s);
        QVERIFY(qemuImg({u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, u"-o"_s, u"data_file="_s + path(u"outside.raw"_s), external, u"1M"_s}));

        for (const QString &image : {flat, backed, external}) {
            const Result<ImageInfo> info = DiskImport::inspect(m_qemuImg, image);
            QVERIFY2(!info.has_value(), qPrintable(image));
            QCOMPARE(info.error().code, ErrorCode::Usage);
            // Also when the format is given by hand and inspect() was skipped.
            const QString format = image.endsWith(u"vmdk"_s) ? u"vmdk"_s : u"qcow2"_s;
            QVERIFY(!DiskImport::convert(m_qemuImg, image, format, path(u"stolen.qcow2"_s)).has_value());
            QVERIFY(!QFile::exists(path(u"stolen.qcow2"_s)));
        }

        // A part next to the image is fine, but not when it is a link to somewhere else.
        const QString linked = path(u"images/linked.vmdk"_s);
        QVERIFY(QFile::link(secret, path(u"images/part.bin"_s)));
        QFile second(linked);
        QVERIFY(second.open(QIODevice::WriteOnly));
        second.write("# Disk DescriptorFile\nversion=1\nCID=1\nparentCID=ffffffff\ncreateType=\"monolithicFlat\"\nRW 2 FLAT \"part.bin\" 0\n");
        second.close();
        QVERIFY(!DiskImport::inspect(m_qemuImg, linked).has_value());
    }

    // IMP-4.
    void cancelLeavesNothing()
    {
        const QString target = path(u"cancelled.qcow2"_s);
        const TaskControl control{{}, [] { return true; }};
        const Status converted = DiskImport::convert(m_qemuImg, path(u"content.raw"_s), u"raw"_s, target, control);
        QVERIFY(!converted.has_value());
        QCOMPARE(converted.error().code, ErrorCode::Cancelled);
        QVERIFY(!QFile::exists(target));
        QVERIFY(!QFile::exists(target + u".part"_s));
    }

    void failureLeavesNothing()
    {
        const QString target = path(u"failed.qcow2"_s);
        QVERIFY(!DiskImport::convert(m_qemuImg, path(u"content.raw"_s), u"vdi"_s, target).has_value());
        QVERIFY(!QFile::exists(target));
        QVERIFY(!QFile::exists(target + u".part"_s));
        QCOMPARE(DiskImport::convert(m_qemuImg, path(u"content.raw"_s), u"raw"_s, path(u"content.raw"_s)).error().code, ErrorCode::WrongState);
    }

    void progress()
    {
        QVERIFY(!DiskImport::parseProgress("").has_value());
        QVERIFY(!DiskImport::parseProgress("    (12.5").has_value());
        QCOMPARE(DiskImport::parseProgress("    (0.00/100%)\r    (37.12/100%)\r    (38."), std::optional(37));
        QCOMPARE(DiskImport::parseProgress("    (100.00/100%)\r"), std::optional(100));
        QCOMPARE(DiskImport::parseProgress("    (999.00/100%)\r"), std::optional(100));
    }

    // IMP-5.
    void freeSpace()
    {
        QVERIFY(DiskImport::freeSpace(path(u"not/there/yet"_s)).value_or(0) > 0);
    }
};

QTEST_GUILESS_MAIN(DiskImportTest)

#include "diskimporttest.moc"
