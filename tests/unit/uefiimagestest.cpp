// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "firmware/uefiimages.h"

#include "testsupport.h"
#include "util/fileio.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;
using namespace Qt::StringLiterals;

class UefiImagesTest : public QObject
{
    Q_OBJECT

private:
    static VmConfig uefiConfig(bool secureBoot)
    {
        VmConfig config = sampleConfig();
        config.machine.firmware = Firmware::Uefi;
        config.uefi = UefiConfig{secureBoot, u"uefi/variables.fd"_s};
        return config;
    }

private Q_SLOTS:
    // FW-1.
    void descriptions()
    {
        const QJsonObject good = firmwareDescription(u"/fw/code.fd"_s, u"/fw/vars.fd"_s, {u"pc-q35-*"_s}, secureBootFeatures());
        const auto parse = [](const QJsonObject &json) {
            return UefiImages::parseDescription(toBytes(json));
        };
        const Result<std::optional<UefiImage>> image = parse(good);
        QVERIFY(image.has_value() && image->has_value());
        QCOMPARE((*image)->codeFile, u"/fw/code.fd"_s);
        QCOMPARE((*image)->variablesTemplate, u"/fw/vars.fd"_s);
        QVERIFY((*image)->secureBoot);

        // Valid, but not something this application uses.
        const auto unsuitable = [&](const QString &path, const QJsonValue &value) {
            const Result<std::optional<UefiImage>> parsed = parse(withValue(good, path, value));
            return parsed.has_value() && !parsed->has_value();
        };
        QVERIFY(unsuitable(u"mapping.device"_s, u"memory"_s));
        QVERIFY(unsuitable(u"mapping.mode"_s, u"combined"_s));
        QVERIFY(unsuitable(u"interface-types"_s, QJsonArray{u"bios"_s}));
        QVERIFY(unsuitable(u"targets.0.architecture"_s, u"aarch64"_s));
        QVERIFY(unsuitable(u"features"_s, QJsonArray{u"secure-boot"_s, u"requires-smm"_s}));
        // Files from before there was a mode.
        QVERIFY(parse(without(good, u"mapping.mode"_s))->has_value());

        QVERIFY(!parse(withValue(good, u"mapping.executable.filename"_s, u"relative.fd"_s)).has_value());
        QVERIFY(!parse(withValue(good, u"mapping.executable.format"_s, u"vmdk"_s)).has_value());
        QVERIFY(!parse(without(good, u"mapping.nvram-template"_s)).has_value());
        QVERIFY(!UefiImages::parseDescription("[]").has_value());
        QVERIFY(!UefiImages::parseDescription("nonsense").has_value());
        QVERIFY(!UefiImages::parseDescription(QByteArray(UefiImages::MaxDescriptionBytes + 1, ' ')).has_value());
    }

    void searchOrder()
    {
        const QTemporaryDir dir;
        writeFirmware(dir.path());
        const QStringList folders{dir.filePath(u"user"_s), dir.filePath(u"system"_s)};
        QList<UefiImage> images = UefiImages::available(folders);
        QCOMPARE(images.size(), 2);
        QVERIFY(images.at(0).secureBoot && !images.at(1).secureBoot);
        QVERIFY(!UefiImages::choose(images, u"pc-i440fx-10.2"_s, true).has_value());
        QCOMPARE(UefiImages::choose(images, u"pc-i440fx-10.2"_s, false)->codeFile, dir.filePath(u"code.fd"_s));
        QCOMPARE(UefiImages::choose(images, u"pc-q35-10.2"_s, true)->codeFile, dir.filePath(u"code.secure.fd"_s));

        // An empty file of the user hides the one of the system; a damaged one hides nothing else.
        writeTestFile(dir.filePath(u"user/60-plain.json"_s), {});
        writeTestFile(dir.filePath(u"user/10-damaged.json"_s), "{");
        images = UefiImages::available(folders);
        QCOMPARE(images.size(), 1);
        QVERIFY(images.at(0).secureBoot);

        // Files that are not there are not offered.
        QVERIFY(QFile::remove(dir.filePath(u"code.secure.fd"_s)));
        QVERIFY(UefiImages::available(folders).isEmpty());
    }

    void storeSize()
    {
        const QTemporaryDir dir;
        const QString file = dir.filePath(u"store"_s);
        QByteArray header("QFI\xfb", 4);
        header.append(QByteArray(28, '\0'));
        qToBigEndian<quint64>(540672, header.data() + 24);
        writeTestFile(file, header);
        QCOMPARE(*UefiImages::variablesSize(file, DiskFormat::Qcow2), 540672);
        QCOMPARE(*UefiImages::variablesSize(file, DiskFormat::Raw), 32);
        qToBigEndian<quint64>(1ULL << 60, header.data() + 24);
        writeTestFile(file, header);
        QVERIFY(!UefiImages::variablesSize(file, DiskFormat::Qcow2).has_value());
        writeTestFile(file, "short");
        QVERIFY(!UefiImages::variablesSize(file, DiskFormat::Qcow2).has_value());
        QVERIFY(!UefiImages::variablesSize(dir.filePath(u"none"_s), DiskFormat::Raw).has_value());
    }

    // FW-2, FW-5.
    void variables()
    {
        const QTemporaryDir dir;
        writeFirmware(dir.path());
        const QString folder = dir.filePath(u"vm"_s);
        const QList<UefiImage> images = UefiImages::available({dir.filePath(u"system"_s)});
        VmConfig config = uefiConfig(true);
        const Result<QString> made = UefiImages::makeVariables(config, folder, images);
        QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error().fullText()));
        QCOMPARE(*made, QString());
        QCOMPARE(config.uefi->sizeBytes, 256 * 1024);
        QVERIFY(config.uefi->format == DiskFormat::Raw);
        QVERIFY(config.validate().isEmpty());
        const QString store = folder + u"/uefi/variables.fd"_s;
        QCOMPARE(QFileInfo(store).size(), 256 * 1024);
        QCOMPARE(QFile::permissions(store) & (QFileDevice::ReadGroup | QFileDevice::ReadOther | QFileDevice::WriteUser), QFileDevice::WriteUser);
        QCOMPARE(UefiImages::forVm(config, images)->codeFile, dir.filePath(u"code.secure.fd"_s));

        // A reset keeps every earlier store.
        writeTestFile(store, "changed by the guest");
        QCOMPARE(*UefiImages::makeVariables(config, folder, images), store + u".1.bak"_s);
        QCOMPARE(*readFileLimited(store + u".1.bak"_s, 100), QByteArray("changed by the guest"));
        QCOMPARE(*UefiImages::makeVariables(config, folder, images), store + u".2.bak"_s);
        QCOMPARE(QFileInfo(store).size(), 256 * 1024);

        // An image with a store of another size does not fit an existing VM.
        writeTestFile(dir.filePath(u"vars.secure.fd"_s), QByteArray(512 * 1024, 's'));
        const Result<UefiImage> missing = UefiImages::forVm(config, images);
        QVERIFY(!missing.has_value());
        QCOMPARE(missing.error().code, ErrorCode::NotFound);

        // Nothing is touched when there is no suitable image.
        QVERIFY(!UefiImages::makeVariables(config, folder, {}).has_value());
        QVERIFY(QFileInfo::exists(store));
        QVERIFY(!UefiImages::forVm(sampleConfig(), images).has_value());
    }

    // The images of this computer, when there are any.
    void installedImages()
    {
        const QList<UefiImage> images = UefiImages::available();
        if (images.isEmpty()) {
            QSKIP("no UEFI images are installed");
        }
        for (const UefiImage &image : images) {
            const Result<qint64> size = UefiImages::variablesSize(image.variablesTemplate, image.variablesFormat);
            QVERIFY(size.has_value());
            QVERIFY(*size >= Limits::MinVariablesBytes && *size <= Limits::MaxVariablesBytes);
        }
    }
};

QTEST_GUILESS_MAIN(UefiImagesTest)

#include "uefiimagestest.moc"
