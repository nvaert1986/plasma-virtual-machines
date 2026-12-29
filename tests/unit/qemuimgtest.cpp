// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qemu/qemuimg.h"
#include "util/paths.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

class QemuImgTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void parsesInfo()
    {
        const Result<ImageInfo> info =
            QemuImg::parseInfo(R"({"virtual-size": 21474836480, "filename": "disk0.qcow2", "cluster-size": 65536, "format": "qcow2", "dirty-flag": false})");
        QVERIFY(info.has_value());
        QCOMPARE(info->format, u"qcow2"_s);
        QCOMPARE(info->virtualSizeBytes, 21474836480LL);
    }

    // STO-5.
    void rejectsUnusableOutput_data()
    {
        QTest::addColumn<QByteArray>("output");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("text") << QByteArray("qemu-img: Could not open");
        QTest::newRow("array") << QByteArray("[]");
        QTest::newRow("no format") << QByteArray(R"({"virtual-size": 1024})");
        QTest::newRow("no size") << QByteArray(R"({"format": "raw"})");
        QTest::newRow("format not a string") << QByteArray(R"({"virtual-size": 1024, "format": 5})");
        QTest::newRow("size not a number") << QByteArray(R"({"virtual-size": "1024", "format": "raw"})");
        QTest::newRow("negative size") << QByteArray(R"({"virtual-size": -1, "format": "raw"})");
        QTest::newRow("fractional size") << QByteArray(R"({"virtual-size": 10.5, "format": "raw"})");
        QTest::newRow("huge size") << QByteArray(R"({"virtual-size": 1e300, "format": "raw"})");
        QTest::newRow("empty format") << QByteArray(R"({"virtual-size": 1024, "format": ""})");
        QTest::newRow("long format") << QByteArray("{\"virtual-size\": 1024, \"format\": \"" + QByteArray(100, 'a') + "\"}");
    }

    void rejectsUnusableOutput()
    {
        QFETCH(QByteArray, output);
        const Result<ImageInfo> info = QemuImg::parseInfo(output);
        QVERIFY(!info.has_value());
        QCOMPARE(info.error().code, ErrorCode::Protocol);
    }

    void readsBackingFile()
    {
        const Result<ImageInfo> info =
            QemuImg::parseInfo(R"({"format":"qcow2","virtual-size":1048576,"backing-filename":"../base.raw","full-backing-filename":"/srv/a/../base.raw","backing-filename-format":"raw"})");
        QVERIFY(info.has_value());
        QCOMPARE(info->otherFiles, QStringList{u"../base.raw"_s});
        QCOMPARE(info->backingFile, u"/srv/a/../base.raw"_s);
        QCOMPARE(info->backingFormat, u"raw"_s);
    }

    void readsReferences()
    {
        const QByteArray json = R"({"format":"vmdk","virtual-size":1048576,"actual-size":4096,"backing-filename":"base.vmdk",
            "format-specific":{"type":"qcow2","data":{"data-file":"content.raw"}},
            "children":[{"name":"file","info":{"filename":"self.vmdk"}},{"name":"extents.0","info":{"filename":"/etc/hostname"}}]})";
        const Result<ImageInfo> info = QemuImg::parseInfo(json);
        QVERIFY(info.has_value());
        QVERIFY(info->hasBackingFile);
        QCOMPARE(info->actualSizeBytes, 4096);
        QCOMPARE(info->otherFiles, (QStringList{u"base.vmdk"_s, u"content.raw"_s, u"/etc/hostname"_s}));
    }

    // STO-1, STO-2 against the real program, when it is installed.
    void createAndInspect()
    {
        const QString program = Paths::qemuImgBinary();
        if (program.isEmpty()) {
            QSKIP("qemu-img is not installed");
        }
        QTemporaryDir temp;
        // A comma and a space in the path must not confuse anything.
        const QString path = temp.filePath(u"my disk, v1.qcow2"_s);
        QVERIFY(QemuImg::createQcow2(program, path, 64LL * 1024 * 1024).has_value());
        const Result<ImageInfo> info = QemuImg::info(program, path);
        QVERIFY2(info.has_value(), qPrintable(info ? QString() : info.error().fullText()));
        QCOMPARE(info->format, u"qcow2"_s);
        QCOMPARE(info->virtualSizeBytes, 64LL * 1024 * 1024);

        // An existing file is never overwritten.
        QCOMPARE(QemuImg::createQcow2(program, path, 64LL * 1024 * 1024).error().code, ErrorCode::WrongState);
        QCOMPARE(QemuImg::createQcow2(program, temp.filePath(u"tiny.qcow2"_s), 10).error().code, ErrorCode::Usage);
        QCOMPARE(QemuImg::info(program, temp.filePath(u"missing.qcow2"_s)).error().code, ErrorCode::NotFound);
    }

    void rawImageIsReportedAsRaw()
    {
        const QString program = Paths::qemuImgBinary();
        if (program.isEmpty()) {
            QSKIP("qemu-img is not installed");
        }
        QTemporaryDir temp;
        const QString path = temp.filePath(u"plain.img"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.resize(1024 * 1024));
        file.close();
        const Result<ImageInfo> info = QemuImg::info(program, path);
        QVERIFY(info.has_value());
        QCOMPARE(info->format, u"raw"_s);
    }
};

QTEST_GUILESS_MAIN(QemuImgTest)

#include "qemuimgtest.moc"
