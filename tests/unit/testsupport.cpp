// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "testsupport.h"

#include "config/allocator.h"
#include "util/fileio.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaMethod>
#include <QStringList>
#include <QTest>

using namespace Qt::StringLiterals;

namespace PlasmaVm::TestSupport
{

namespace
{

QJsonValue edit(const QJsonValue &node, QStringList path, const QJsonValue &value, bool remove)
{
    const QString key = path.takeFirst();
    if (node.isArray()) {
        QJsonArray array = node.toArray();
        const qsizetype index = key.toLongLong();
        if (path.isEmpty()) {
            if (remove) {
                array.removeAt(index);
            } else {
                array.replace(index, value);
            }
        } else {
            array.replace(index, edit(array.at(index), path, value, remove));
        }
        return array;
    }
    QJsonObject object = node.toObject();
    if (path.isEmpty()) {
        if (remove) {
            object.remove(key);
        } else {
            object.insert(key, value);
        }
    } else {
        object.insert(key, edit(object.value(key), path, value, remove));
    }
    return object;
}

} // namespace

VmConfig sampleConfig()
{
    NewVmOptions options;
    options.name = u"sample"_s;
    options.os = u"debian13"_s;
    options.machineVersion = u"pc-q35-10.2"_s;
    options.cores = 2;
    options.memoryMiB = 2048;
    options.hardware.tablet = false;
    VmConfig config =
        *makeNewVm(options, QUuid::fromString(u"6f1c2a0e-3b5d-4c8e-9a41-2d7e5b90c113"_s), QDateTime::fromString(u"2026-01-31T12:00:00Z"_s, Qt::ISODate));

    DiskConfig disk;
    disk.id = u"disk0"_s;
    disk.file = u"disks/disk0.qcow2"_s;
    disk.bootIndex = 1;
    disk.pci = *Allocator::freePortAddress(config);
    config.disks.append(disk);

    NicConfig nic;
    nic.id = u"net0"_s;
    nic.mac = u"52:54:00:4a:1c:9e"_s;
    nic.backend = NicBackend::Passt;
    nic.forwards.append(PortForward{ForwardProtocol::Tcp, u"127.0.0.1"_s, 2222, 22});
    nic.pci = *Allocator::freePortAddress(config);
    config.nics.append(nic);
    return config;
}

QJsonObject sampleJson()
{
    return QJsonDocument::fromJson(sampleConfig().toJson()).object();
}

QJsonObject sampleJsonVersionTwo()
{
    QJsonObject object = sampleJson();
    object.insert(u"formatVersion"_s, 2);
    for (const QString &key : {u"tpm"_s,
                               u"sound"_s,
                               u"floppies"_s,
                               u"machine.clock"_s,
                               u"cpu.hyperv"_s,
                               u"cpu.numa"_s,
                               u"input.usbController"_s,
                               u"nics.0.cable"_s,
                               u"video.screens"_s}) {
        object = without(object, key);
    }
    return withoutOptions(object);
}

QJsonObject sampleJsonVersionOne()
{
    QJsonObject object = sampleJsonVersionTwo();
    object.insert(u"formatVersion"_s, 1);
    for (const QString &key : {u"cdroms"_s, u"video"_s, u"input"_s}) {
        object.remove(key);
    }
    return object;
}

QStringList functionsOf(const QObject &test, const QStringList &without)
{
    const QStringList helpers{u"init"_s, u"cleanup"_s, u"initTestCase"_s, u"cleanupTestCase"_s};
    QStringList functions;
    const QMetaObject *meta = test.metaObject();
    for (int i = meta->methodOffset(); i < meta->methodCount(); ++i) {
        const QString name = QString::fromLatin1(meta->method(i).name());
        if (meta->method(i).methodType() == QMetaMethod::Slot && !name.endsWith("_data"_L1) && !helpers.contains(name) && !without.contains(name)) {
            functions.append(name);
        }
    }
    return functions;
}

int runPart(QObject &test, int argc, char **argv)
{
    const QStringList part = qEnvironmentVariable("PVM_TEST_PART").split(u'/');
    if (part.size() != 2 || argc > 1) {
        return QTest::qExec(&test, argc, argv);
    }
    QStringList chosen{QString::fromLocal8Bit(argv[0])};
    const QStringList functions = functionsOf(test);
    for (qsizetype i = part.at(0).toInt() - 1; i < functions.size(); i += part.at(1).toInt()) {
        chosen.append(functions.at(i));
    }
    return QTest::qExec(&test, chosen);
}

QJsonObject withoutCards(const QJsonObject &document)
{
    return without(without(without(document, u"cards"_s), u"video.acceleration"_s), u"video.renderCard"_s);
}

QJsonObject withoutLinks(QJsonObject document)
{
    for (const QString &name : {u"spiceScreen"_s, u"vsock"_s, u"memoryBlock"_s, u"smartcard"_s}) {
        document = without(document, name);
    }
    return document;
}

QJsonObject withoutSleep(const QJsonObject &document)
{
    return without(without(withoutLinks(withoutCards(document)), u"lifecycle.pauseAtSleep"_s), u"lifecycle.autoSnapshots"_s);
}

QJsonObject withoutTemplates(const QJsonObject &document)
{
    const QJsonObject result = without(withoutSleep(document), u"template"_s);
    return result.contains(u"input"_s) ? without(result, u"input.keyboardLayout"_s) : result;
}

QJsonObject withoutEncryption(QJsonObject document)
{
    document = withoutTemplates(document);
    for (const char *path : {"parallelPort", "cpu.hypervFunctions", "smbios.firmware", "smbios.board", "smbios.chassis", "smbios.texts"}) {
        document = without(document, QString::fromLatin1(path));
    }
    for (qsizetype i = 0; i < document.value(u"disks"_s).toArray().size(); ++i) {
        document = without(document, u"disks.%1.encrypted"_s.arg(i));
    }
    return document;
}

QJsonObject withoutSpecialist(const QJsonObject &document)
{
    QJsonObject result = without(without(without(withoutEncryption(document), u"hostShare"_s), u"watchdog"_s), u"smbios"_s);
    if (result.value(u"machine"_s).toObject().contains(u"generationId"_s)) {
        result = without(result, u"machine.generationId"_s);
    }
    return without(without(result, u"machine.iommu"_s), u"cpu.features"_s);
}

QJsonObject withoutComputer(const QJsonObject &document)
{
    const QJsonObject result = without(without(withoutSpecialist(document), u"usbDevices"_s), u"sharedFolders"_s);
    return result.contains(u"input"_s) ? without(result, u"input.usbPorts"_s) : result;
}

QJsonObject withoutGrowth(const QJsonObject &document)
{
    return without(without(withoutComputer(document), u"cpu.inUse"_s), u"memory.maximumMiB"_s);
}

QJsonObject withoutAgents(const QJsonObject &document)
{
    const QJsonObject result = without(withoutGrowth(document), u"guestAgents"_s);
    return result.contains(u"sound"_s) ? without(result, u"sound.microphone"_s) : result;
}

QJsonObject withoutOptions(QJsonObject document)
{
    document = withoutAgents(document);
    for (const char *path : {"lifecycle.startOrder", "lifecycle.startDelaySec", "lifecycle.protected"}) {
        document = without(document, QString::fromLatin1(path));
    }
    for (qsizetype i = 0; i < document.value(u"disks"_s).toArray().size(); ++i) {
        for (const char *name : {"cache", "ssd", "ioThread"}) {
            document = without(document, u"disks.%1.%2"_s.arg(i).arg(QString::fromLatin1(name)));
        }
    }
    for (qsizetype i = 0; i < document.value(u"nics"_s).toArray().size(); ++i) {
        document = without(document, u"nics.%1.mtu"_s.arg(i));
    }
    return document;
}

QByteArray toBytes(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QJsonObject withValue(const QJsonObject &root, const QString &path, const QJsonValue &value)
{
    return edit(root, path.split(u'.'), value, false).toObject();
}

QJsonObject without(const QJsonObject &root, const QString &path)
{
    return edit(root, path.split(u'.'), QJsonValue(), true).toObject();
}

void writeTestFile(const QString &path, const QByteArray &data)
{
    QVERIFY(QDir().mkpath(QFileInfo(path).path()));
    QVERIFY(writeFileAtomic(path, data).has_value());
}

QJsonObject firmwareDescription(const QString &code, const QString &variables, const QStringList &machines, const QStringList &features)
{
    return QJsonObject{
        {u"description"_s, u"UEFI for tests"_s},
        {u"interface-types"_s, QJsonArray{u"uefi"_s}},
        {u"mapping"_s,
         QJsonObject{
             {u"device"_s, u"flash"_s},
             {u"mode"_s, u"split"_s},
             {u"executable"_s, QJsonObject{{u"filename"_s, code}, {u"format"_s, u"raw"_s}}},
             {u"nvram-template"_s, QJsonObject{{u"filename"_s, variables}, {u"format"_s, u"raw"_s}}},
         }},
        {u"targets"_s, QJsonArray{QJsonObject{{u"architecture"_s, u"x86_64"_s}, {u"machines"_s, QJsonArray::fromStringList(machines)}}}},
        {u"features"_s, QJsonArray::fromStringList(features)},
    };
}

QStringList secureBootFeatures()
{
    return {u"acpi-s3"_s, u"enrolled-keys"_s, u"requires-smm"_s, u"secure-boot"_s};
}

void writeFirmware(const QString &folder)
{
    const QDir dir(folder);
    writeTestFile(dir.filePath(u"code.fd"_s), "code");
    writeTestFile(dir.filePath(u"code.secure.fd"_s), "secure code");
    writeTestFile(dir.filePath(u"vars.fd"_s), QByteArray(128 * 1024, 'v'));
    writeTestFile(dir.filePath(u"vars.secure.fd"_s), QByteArray(256 * 1024, 's'));
    writeTestFile(dir.filePath(u"system/60-plain.json"_s),
                  toBytes(firmwareDescription(dir.filePath(u"code.fd"_s), dir.filePath(u"vars.fd"_s), {u"pc-i440fx-*"_s, u"pc-q35-*"_s}, {})));
    writeTestFile(dir.filePath(u"system/50-secure.json"_s),
                  toBytes(firmwareDescription(dir.filePath(u"code.secure.fd"_s), dir.filePath(u"vars.secure.fd"_s), {u"pc-q35-*"_s}, secureBootFeatures())));
}

} // namespace PlasmaVm::TestSupport
