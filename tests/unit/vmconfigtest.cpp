// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "testsupport.h"

#include "config/allocator.h"

#include "config/vmconfig.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>

#include <functional>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;

class VmConfigTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void sampleIsValid()
    {
        QVERIFY(sampleConfig().validate().isEmpty());
    }

    // CFG-5, CFG-8: what is written can be read back unchanged.
    void roundTrip()
    {
        const VmConfig original = sampleConfig();
        const Result<VmConfig> parsed = VmConfig::fromJson(original.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, original);
        QCOMPARE(parsed->toJson(), original.toJson());
    }

    void writesFormatVersionSixteen()
    {
        QCOMPARE(sampleJson().value("formatVersion"_L1).toInt(), 16);
    }

    // CARD-3, GL-1.
    void cardsAndAcceleration()
    {
        QJsonObject document = sampleJson();
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withValue(withoutCards(document), u"formatVersion"_s, 15)));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QVERIFY(upgraded->cards.isEmpty() && !upgraded->video.acceleration);
        // Strict: an older format does not know them, and this one needs them.
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(document, u"formatVersion"_s, 15))).has_value());
        QVERIFY(!VmConfig::fromJson(toBytes(withoutCards(document))).has_value());

        document = withValue(withValue(document, u"video.model"_s, u"virtio"_s), u"video.acceleration"_s, true);
        QVERIFY(VmConfig::fromJson(toBytes(document)).has_value());
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(document, u"video.model"_s, u"vga"_s))).has_value());
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(document, u"video.renderCard"_s, u"/dev/dri/renderD128"_s))).has_value());
        QVERIFY(VmConfig::fromJson(toBytes(withValue(document, u"video.renderCard"_s, u"0000:01:00.0"_s))).has_value());

        VmConfig config = sampleConfig();
        CardConfig card;
        card.address = u"0000:01:00.0"_s;
        card.vendorId = u"1111"_s;
        card.productId = u"0001"_s;
        card.functions = {0, 1};
        QVERIFY(Allocator::addCard(config, card).has_value());
        const auto refused = [&config](const std::function<void(CardConfig &)> &change) {
            VmConfig other = config;
            change(other.cards.first());
            return !other.check().has_value() && !VmConfig::fromJson(other.toJson()).has_value();
        };
        QVERIFY(refused([](CardConfig &one) {
            one.address = u"0000:01:00.0,x=y"_s;
        }));
        QVERIFY(refused([](CardConfig &one) {
            one.functions = {1};
        }));
        QVERIFY(refused([](CardConfig &one) {
            one.functions = {0, 0};
        }));
        QVERIFY(refused([](CardConfig &one) {
            one.vendorId = u"111G"_s;
        }));
        QVERIFY(refused([](CardConfig &one) {
            one.pci.slot = 33;
        }));
        QVERIFY(refused([](CardConfig &one) {
            one.part = true;
            one.makeParts = 0;
        }));
        QVERIFY(refused([](CardConfig &one) {
            one.part = true;
            one.makeParts = 2;
            one.mac = u"01:00:00:00:00:01"_s;
        }));
    }

    // CFG-48, SLP-5.
    void pauseAtSleep()
    {
        const QJsonObject document = sampleJson();
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withValue(withoutSleep(document), u"formatVersion"_s, 14)));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QVERIFY(upgraded->lifecycle.pauseAtSleep);
        // Strict: an older format does not know it, and this one needs it.
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(document, u"formatVersion"_s, 14))).has_value());
        QVERIFY(!VmConfig::fromJson(toBytes(withoutSleep(document))).has_value());
        const Result<VmConfig> off = VmConfig::fromJson(toBytes(withValue(document, u"lifecycle.pauseAtSleep"_s, false)));
        QVERIFY(off.has_value() && !off->lifecycle.pauseAtSleep);
        QCOMPARE(*VmConfig::fromJson(off->toJson()), *off);
    }

    // CFG-48, ASN-1.
    void autoSnapshots()
    {
        const QJsonObject document = sampleJson();
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withValue(withoutSleep(document), u"formatVersion"_s, 14)));
        QVERIFY(upgraded.has_value());
        QVERIFY(upgraded->lifecycle.autoSnapshots == AutoSnapshotConfig{});
        QVERIFY(upgraded->lifecycle.autoSnapshots.schedule == SnapshotSchedule::Off);
        for (const auto &[text, schedule] : {std::pair{u"off"_s, SnapshotSchedule::Off},
                                             {u"start"_s, SnapshotSchedule::Start},
                                             {u"hour"_s, SnapshotSchedule::Hour},
                                             {u"day"_s, SnapshotSchedule::Day},
                                             {u"week"_s, SnapshotSchedule::Week}}) {
            const Result<VmConfig> config = VmConfig::fromJson(toBytes(withValue(document, u"lifecycle.autoSnapshots.schedule"_s, text)));
            QVERIFY(config.has_value());
            QVERIFY(config->lifecycle.autoSnapshots.schedule == schedule);
            QCOMPARE(*VmConfig::fromJson(config->toJson()), *config);
        }
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(document, u"lifecycle.autoSnapshots.schedule"_s, u"minute"_s))).has_value());
        for (const int keep : {0, -1, 101}) {
            QVERIFY(!VmConfig::fromJson(toBytes(withValue(document, u"lifecycle.autoSnapshots.keep"_s, keep))).has_value());
        }
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(document, u"lifecycle.autoSnapshots.more"_s, 1))).has_value());
    }

    // CFG-44.
    void templateAndKeyboard()
    {
        QJsonObject document = sampleJson();
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withValue(withoutTemplates(document), u"formatVersion"_s, 13)));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QVERIFY(!upgraded->isTemplate && upgraded->input.keyboardLayout.isEmpty());
        // Strict: an older format does not know them.
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(document, u"formatVersion"_s, 13))).has_value());
        document = withValue(withValue(document, u"template"_s, true), u"input.keyboardLayout"_s, u"us(intl)"_s);
        const Result<VmConfig> read = VmConfig::fromJson(toBytes(document));
        QVERIFY(read.has_value() && read->isTemplate);
        QCOMPARE(read->input.keyboardLayout, u"us(intl)"_s);
        QCOMPARE(*VmConfig::fromJson(read->toJson()), *read);
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(document, u"input.keyboardLayout"_s, u"../us"_s))).has_value());
    }

    // CFG-21, CFG-25: a version 1 document becomes the present version with the hardware it had.
    void upgradesVersionOne()
    {
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(sampleJsonVersionOne()));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(upgraded->formatVersion, CurrentFormatVersion);
        QVERIFY(upgraded->cdroms.isEmpty());
        QVERIFY(upgraded->video.model == VideoModel::Vga);
        QVERIFY(!upgraded->input.tablet);
        QCOMPARE(*VmConfig::storedFormatVersion(toBytes(sampleJsonVersionOne())), 1);
        QCOMPARE(*VmConfig::storedFormatVersion(upgraded->toJson()), CurrentFormatVersion);
    }

    // CFG-40, NET-31, NET-33, NET-34.
    void networkPort_data()
    {
        QTest::addColumn<QByteArray>("backend");
        QTest::addColumn<QString>("problem");
        const auto row = [](const char *name, const QByteArray &keys, const char *problem = "") {
            QTest::newRow(name) << QByteArray(R"({"type":"internal","network":"lab")" + (keys.isEmpty() ? QByteArray() : ',' + keys) + '}')
                                << QString::fromLatin1(problem);
        };
        row("all", "");
        row("vlan", R"("vlan":30)");
        row("trunk", R"("trunk":{"vlans":"10,20-30"})");
        row("trunk with untagged", R"("trunk":{"vlans":"10,20-30","untagged":5})");
        row("mirror of a vlan", R"("mirror":{"vlan":30})");
        row("mirror of a card", R"("mirror":{"vm":"6a3f8f0e-2a7e-4f52-9a64-1f0c5c1f7f11","nic":"net12"})");
        row("bad link", R"("fromGuest":{"lossPerMille":1000},"toGuest":{"delayMs":20,"jitterMs":20,"lossPerMille":15,"rateKbit":8})");
        row("two uses", R"("vlan":30,"trunk":{"vlans":"10"})", "only one of");
        row("list not in order", R"("trunk":{"vlans":"20-30,10"})", "trunk.vlans");
        row("no list", R"("trunk":{"vlans":""})", "trunk.vlans");
        row("no key", R"("trunk":{})", "trunk.vlans");
        row("untagged is in the list", R"("trunk":{"vlans":"10,20-30","untagged":25})", "trunk.untagged");
        row("mirror of nothing", R"("mirror":{})", "backend.mirror");
        row("mirror of both", R"("mirror":{"vlan":3,"vm":"6a3f8f0e-2a7e-4f52-9a64-1f0c5c1f7f11","nic":"net0"})", "backend.mirror");
        row("mirror of no vm", R"("mirror":{"vm":"x","nic":"net0"})", "backend.mirror");
        row("mirror of no card", R"("mirror":{"vm":"6a3f8f0e-2a7e-4f52-9a64-1f0c5c1f7f11","nic":"../x"})", "backend.mirror");
        row("too late", R"("toGuest":{"delayMs":10001})", "delayMs");
        row("more variation than delay", R"("toGuest":{"delayMs":5,"jitterMs":6})", "backend.toGuest");
        row("too slow", R"("fromGuest":{"rateKbit":7})", "backend.fromGuest");
        row("unknown", R"("fromGuest":{"speed":7})", "speed");
    }

    void networkPort()
    {
        QFETCH(QByteArray, backend);
        QFETCH(QString, problem);
        const QJsonObject wanted = QJsonDocument::fromJson(backend).object();
        const QJsonObject document = withValue(sampleJson(), u"nics.0.backend"_s, wanted);
        const Result<VmConfig> parsed = VmConfig::fromJson(toBytes(document));
        if (!problem.isEmpty()) {
            QVERIFY(!parsed);
            QVERIFY2(parsed.error().fullText().contains(problem), qPrintable(parsed.error().fullText()));
            return;
        }
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        const QJsonObject written = QJsonDocument::fromJson(parsed->toJson()).object();
        QCOMPARE(written.value("nics"_L1).toArray().at(0).toObject().value("backend"_L1).toObject(), wanted);
        // Format 11 had only the VLAN.
        const bool isNew = wanted.contains("trunk"_L1) || wanted.contains("mirror"_L1) || wanted.contains("fromGuest"_L1);
        QCOMPARE(VmConfig::fromJson(toBytes(withValue(withoutEncryption(document), u"formatVersion"_s, 11))).has_value(), !isNew);
    }

    void mirrorOfItself()
    {
        VmConfig config = sampleConfig();
        NicConfig &nic = config.nics.first();
        nic.backend = NicBackend::Internal;
        nic.network = u"lab"_s;
        nic.forwards.clear();
        nic.port.use = PortUse::Mirror;
        nic.port.mirror = {0, config.uuid, nic.id};
        QVERIFY(!config.validate().isEmpty());
        nic.port.mirror.nic = u"net99"_s;
        QVERIFY(config.validate().isEmpty());
    }

    // CFG-25: a version 2 document describes exactly the VM it described before.
    void upgradesVersionTwo()
    {
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(sampleJsonVersionTwo()));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(*upgraded, sampleConfig());
        QVERIFY(!upgraded->uefi && !upgraded->tpm.enabled && !upgraded->cpu.hyperv && !upgraded->machine.pciBridge);
        QVERIFY(upgraded->sound.model == SoundModel::None && upgraded->floppies.isEmpty());
        QVERIFY(upgraded->machine.clock == ClockBase::Utc && upgraded->input.usbController == UsbController::Xhci);
    }

    // An older document can neither have the new keys nor the new values.
    void versionTwoIsStrict()
    {
        const auto refused = [](const QString &path, const QJsonValue &value) {
            const Result<VmConfig> parsed = VmConfig::fromJson(toBytes(withValue(sampleJsonVersionTwo(), path, value)));
            return !parsed && parsed.error().fullText().contains(u"$."_s + QString(path).replace(u".0"_s, u"[0]"_s));
        };
        for (const QString &key : {u"tpm"_s, u"sound"_s, u"floppies"_s, u"machine.clock"_s, u"cpu.hyperv"_s, u"input.usbController"_s}) {
            QVERIFY2(refused(key, 1), qPrintable(key));
        }
        QVERIFY(refused(u"uefi"_s, QJsonObject()));
        QVERIFY(refused(u"scsi"_s, QJsonObject()));
        QVERIFY(refused(u"machine.chipset"_s, u"i440fx"_s));
        QVERIFY(refused(u"machine.firmware"_s, u"uefi"_s));
        QVERIFY(refused(u"cpu.model"_s, u"486"_s));
        QVERIFY(refused(u"disks.0.bus"_s, u"sata"_s));
        QVERIFY(refused(u"nics.0.model"_s, u"e1000"_s));
        QVERIFY(refused(u"video.model"_s, u"cirrus"_s));
    }

    // CFG-24: everything the format can hold survives being written and read.
    void roundTripOfNewHardware()
    {
        VmConfig modern = sampleConfig();
        modern.machine.firmware = Firmware::Uefi;
        modern.uefi = UefiConfig{true, u"uefi/variables.fd"_s, DiskFormat::Raw, 131072};
        modern.tpm.enabled = true;
        modern.machine.clock = ClockBase::LocalTime;
        modern.cpu.hyperv = true;
        QVERIFY(Allocator::setSoundModel(modern, SoundModel::Hda).has_value());
        modern.sound.output = SoundOutput::PipeWire;
        QVERIFY(Allocator::changeDiskBus(modern, u"disk0"_s, DiskBus::VirtioScsi).has_value());
        QVERIFY(Allocator::changeNicModel(modern, u"net0"_s, NicModel::E1000).has_value());
        QVERIFY(modern.scsiController && modern.machine.pciBridge);

        VmConfig old = sampleConfig();
        QVERIFY(Allocator::changeChipset(old, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
        old.cpu.model = CpuModel::Pentium;
        old.video.model = VideoModel::Cirrus;
        old.input.usbController = UsbController::Uhci;
        QVERIFY(Allocator::changeNicModel(old, u"net0"_s, NicModel::Ne2000).has_value());
        QVERIFY(Allocator::setSoundModel(old, SoundModel::Sb16).has_value());
        old.floppies.append(*Allocator::newFloppy(old));
        old.floppies.append(*Allocator::newFloppy(old));
        old.floppies[0].file = u"/images/boot, disk.img"_s;
        old.floppies[0].bootIndex = 3;
        old.floppies[1].readOnly = true;
        QVERIFY(!Allocator::newFloppy(old).has_value());

        for (const VmConfig &config : {modern, old}) {
            const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
            QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
            QCOMPARE(*parsed, config);
        }
    }

    // CFG-28, CFG-29: networks, the cable and serial ports of this computer.
    void networks()
    {
        VmConfig config = sampleConfig();
        for (int i = 0; i < 3; ++i) {
            NicConfig nic;
            nic.id = Allocator::nextNicId(config);
            nic.mac = u"52:54:00:00:00:0"_s + QString::number(i);
            nic.backend = i == 0 ? NicBackend::Bridge : NicBackend::Internal;
            nic.bridge = i == 0 ? u"br0"_s : QString();
            nic.network = i == 0 ? QString() : u"lab_1"_s;
            nic.hostInterface = i == 0 ? QString() : u"vmhost0"_s;
            nic.cable = i != 1;
            QVERIFY(Allocator::placeNic(config, nic).has_value());
            config.nics.append(nic);
        }
        config.serials[0].backend = SerialBackend::Host;
        config.serials[0].device = u"/dev/serial/by-id/usb-FTDI_FT232R-if00-port0"_s;
        const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, config);

        const auto issuesWith = [&config](auto change) {
            VmConfig changed = config;
            change(changed);
            QStringList paths;
            for (const ConfigIssue &issue : changed.validate()) {
                paths.append(issue.path);
            }
            return paths.join(u' ');
        };
        const int bridge = 1;
        for (const QString &name : {QString(), u"a/b"_s, u"br 0"_s, u"eth0:1"_s, u".."_s, u"sixteen-letters0"_s, u"br\u00e9"_s, u"br0\n"_s}) {
            QCOMPARE(issuesWith([&name](VmConfig &c) {
                         c.nics[bridge].bridge = name;
                     }),
                     u"$.nics[1].backend.bridge"_s);
        }
        for (const QString &name : {QString(), u"a b"_s, u"../lab"_s, u"lab.1"_s, QString(33, u'n'), u"lab\n"_s}) {
            QCOMPARE(issuesWith([&name](VmConfig &c) {
                         c.nics[2].network = c.nics[3].network = name;
                     }),
                     u"$.nics[2].backend.network $.nics[3].backend.network"_s);
        }
        QCOMPARE(issuesWith([](VmConfig &c) {
                     c.nics[3].hostInterface.clear();
                 }),
                 u"$.nics[3].backend.hostInterface"_s);
        QCOMPARE(issuesWith([](VmConfig &c) {
                     c.nics[3].network = u"other"_s;
                 }),
                 QString());
        for (const QString &device : {QString(), u"/etc/passwd"_s, u"/dev/../etc/passwd"_s, u"ttyS0"_s, u"/dev/tty\nS0"_s}) {
            QCOMPARE(issuesWith([&device](VmConfig &c) {
                         c.serials[0].device = device;
                     }),
                     u"$.serials[0].device"_s);
        }
        QCOMPARE(issuesWith([](VmConfig &c) {
                     c.serials.append(c.serials.at(0));
                     c.serials[1].id = u"serial1"_s;
                 }),
                 u"$.serials[1].device"_s);
    }

    // An older document has none of it, and every cable is plugged in.
    void versionThreeUpgrades()
    {
        QJsonObject document = QJsonDocument::fromJson(sampleConfig().toJson()).object();
        document.insert(u"formatVersion"_s, 3);
        document = withoutOptions(without(without(document, u"video.screens"_s), u"cpu.numa"_s));
        QVERIFY(!VmConfig::fromJson(QJsonDocument(document).toJson()).has_value());
        QJsonArray nics = document.value(u"nics"_s).toArray();
        QJsonObject nic = nics.at(0).toObject();
        nic.remove(u"cable"_s);
        nics[0] = nic;
        document.insert(u"nics"_s, nics);
        const Result<VmConfig> upgraded = VmConfig::fromJson(QJsonDocument(document).toJson());
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(*upgraded, sampleConfig());
        const auto refused = [&document](const QString &path, const QJsonValue &value) {
            return !VmConfig::fromJson(toBytes(withValue(document, path, value))).has_value();
        };
        QVERIFY(refused(u"nics.0.backend"_s, QJsonObject{{u"type"_s, u"bridge"_s}, {u"bridge"_s, u"br0"_s}}));
        QVERIFY(refused(u"serials.0.backend"_s, u"host"_s));
    }

    // SCR-24.
    void severalScreens()
    {
        VmConfig config = sampleConfig();
        config.video = {VideoModel::Virtio, Limits::MaxScreens};
        const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, config);

        // Version 4 did not know them.
        QJsonObject document = sampleJson();
        document.insert(u"formatVersion"_s, 4);
        QVERIFY(!VmConfig::fromJson(toBytes(document)).has_value());
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withoutOptions(without(without(document, u"video.screens"_s), u"cpu.numa"_s))));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(*upgraded, sampleConfig());
    }

    // HW-13.
    void numaNodes()
    {
        VmConfig config = sampleConfig();
        config.cpu.sockets = Limits::MaxSockets;
        config.cpu.cores = 2;
        config.cpu.threads = Limits::MaxThreads;
        config.cpu.numa = true;
        const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, config);
        QCOMPARE(parsed->cpu.total(), 32);

        // Version 5 did not know it.
        QJsonObject document = sampleJson();
        document.insert(u"formatVersion"_s, 5);
        QVERIFY(!VmConfig::fromJson(toBytes(document)).has_value());
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withoutOptions(without(document, u"cpu.numa"_s))));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(*upgraded, sampleConfig());
    }

    // SER-12, HW-14 to HW-16, STO-8, STO-9, NET-27, LIFE-15, LIFE-16.
    void options()
    {
        VmConfig config = sampleConfig();
        QVERIFY(Allocator::setBalloon(config, true).has_value());
        QVERIFY(config.memory.balloon.has_value());
        config.disks[0].cache = DiskCache::DirectSync;
        config.disks[0].ssd = false;
        config.nics[0].mtu = Limits::MaxMtu;
        config.lifecycle = {true, 60, 3, 20, true};
        config.video = {VideoModel::None, 1};
        QVERIFY2(config.check().has_value(), qPrintable(issueTexts(config.validate()).join(u'\n')));
        const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, config);

        // Without a display adapter the serial port is the only way to see anything.
        config.serials.clear();
        QVERIFY(issueTexts(config.validate()).join(u'\n').contains(u"$.video.model"_s));

        // The balloon and the random number device do not share a place, on either chipset.
        VmConfig moved = *parsed;
        QVERIFY(Allocator::setRng(moved, true).has_value());
        QVERIFY(Allocator::changeChipset(moved, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
        QVERIFY(moved.memory.balloon.has_value() && moved.rng.pci.has_value() && moved.memory.balloon != moved.rng.pci);
        QVERIFY2(moved.check().has_value(), qPrintable(issueTexts(moved.validate()).join(u'\n')));
        QVERIFY(Allocator::setRng(moved, false).has_value() && Allocator::setBalloon(moved, false).has_value());
        QVERIFY(moved.check().has_value() && !moved.rng.pci && !moved.memory.balloon);

        // Version 6 did not know them.
        QJsonObject document = sampleJson();
        document.insert(u"formatVersion"_s, 6);
        QVERIFY(!VmConfig::fromJson(toBytes(document)).has_value());
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withoutOptions(document)));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(*upgraded, sampleConfig());
        document = withoutOptions(document);
        document.insert(u"video"_s, QJsonObject{{u"model"_s, u"none"_s}, {u"screens"_s, 1}});
        QVERIFY(!VmConfig::fromJson(toBytes(document)).has_value());
    }

    // AGT-1, AGT-2, AGT-6, SND-7.
    void agentsAndMicrophone()
    {
        VmConfig config = sampleConfig();
        QVERIFY(!config.agents.spice && !config.agents.qemu && !config.agents.pci);
        QVERIFY(Allocator::setGuestAgents(config, true, false).has_value());
        const std::optional<PciAddress> address = config.agents.pci;
        QVERIFY(address.has_value() && config.check().has_value());
        // The other one uses the same controller.
        QVERIFY(Allocator::setGuestAgents(config, true, true).has_value());
        QVERIFY(config.agents.pci == address);
        QVERIFY(Allocator::setSoundModel(config, SoundModel::Hda).has_value());
        config.sound.microphone = true;
        QVERIFY(issueTexts(config.validate()).join(u'\n').contains(u"$.sound.microphone"_s));
        config.sound.output = SoundOutput::PipeWire;
        QVERIFY2(config.check().has_value(), qPrintable(issueTexts(config.validate()).join(u'\n')));
        const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, config);

        VmConfig moved = config;
        QVERIFY(Allocator::changeChipset(moved, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
        QVERIFY(moved.agents.spice && moved.agents.qemu && moved.agents.pci && moved.agents.pci != address);
        QVERIFY(Allocator::setSoundModel(moved, SoundModel::None).has_value());
        QVERIFY(!moved.sound.microphone && moved.check().has_value());

        VmConfig wrong = config;
        wrong.agents.pci.reset();
        QVERIFY(issueTexts(wrong.validate()).join(u'\n').contains(u"$.guestAgents"_s));
        QVERIFY(Allocator::setGuestAgents(config, false, false).has_value());
        QVERIFY(!config.agents.pci && config.check().has_value());

        // Version 7 did not know them, and such a VM keeps the hardware it has.
        QJsonObject document = sampleJson();
        document.insert(u"formatVersion"_s, 7);
        QVERIFY(!VmConfig::fromJson(toBytes(document)).has_value());
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withoutAgents(document)));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(*upgraded, sampleConfig());
    }

    // CFG-34, PLUG-7, PLUG-8.
    void processorsAndMemoryThatChange()
    {
        VmConfig config = sampleConfig();
        QCOMPARE(config.cpu.atStart(), 2);
        config.cpu.sockets = 2;
        config.cpu.threads = 2;
        config.cpu.inUse = 6;
        config.memory.maximumMiB = 8192;
        QVERIFY2(config.check().has_value(), qPrintable(issueTexts(config.validate()).join(u'\n')));
        QCOMPARE(config.cpu.atStart(), 6);
        const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
        QVERIFY(parsed.has_value());
        QCOMPARE(*parsed, config);
        for (const int number : {-2, 5, 10}) {
            VmConfig wrong = config;
            wrong.cpu.inUse = number;
            QVERIFY(issueTexts(wrong.validate()).join(u'\n').contains(u"$.cpu.inUse"_s));
        }
        for (const qint64 size : {qint64(-1), qint64(1024), Limits::MaxMemoryMiB + 1}) {
            VmConfig wrong = config;
            wrong.memory.maximumMiB = size;
            QVERIFY(issueTexts(wrong.validate()).join(u'\n').contains(u"$.memory.maximumMiB"_s));
        }
        // Version 8 did not know them, and such a VM keeps the hardware it has.
        QJsonObject document = sampleJson();
        document.insert(u"formatVersion"_s, 8);
        QVERIFY(!VmConfig::fromJson(toBytes(document)).has_value());
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withoutGrowth(document)));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(*upgraded, sampleConfig());
    }

    // CFG-35, USB-2, PHY-1, SHR-1.
    void thingsOfThisComputer()
    {
        VmConfig config = sampleConfig();
        QVERIFY(Allocator::addUsbDevice(config, {{}, UsbMatch::Device, u"046d"_s, u"c52b"_s, u"A1 \"x\""_s, {}, u"Receiver"_s}).has_value());
        QVERIFY(Allocator::addUsbDevice(config, {{}, UsbMatch::Port, {}, {}, {}, u"3-1.4"_s, {}}).has_value());
        QVERIFY(Allocator::addSharedFolder(config, {{}, u"work"_s, u"/home/user/My work, new"_s, true, ShareWay::Virtiofs, {}}).has_value());
        QVERIFY(Allocator::addSharedFolder(config, {{}, u"old"_s, u"/srv/old"_s, false, ShareWay::NineP, {}}).has_value());
        DiskConfig disk;
        disk.id = u"disk1"_s;
        disk.bus = DiskBus::VirtioScsi;
        disk.file = u"/dev/disk/by-id/ata-Example_Disk_123"_s;
        disk.format = DiskFormat::Raw;
        disk.physical = PhysicalDiskIdentity{500107862016, u"123"_s};
        QVERIFY(Allocator::placeDisk(config, disk).has_value());
        config.disks.append(disk);
        disk.id = u"disk2"_s;
        disk.bus = DiskBus::Usb;
        disk.file = u"disks/stick.img"_s;
        disk.physical.reset();
        QVERIFY(Allocator::placeDisk(config, disk).has_value());
        QCOMPARE(disk.unit, 2);
        config.disks.append(disk);
        QCOMPARE(config.usbDevices.at(1).id, u"usbdev1"_s);
        QVERIFY(config.sharedFolders.at(0).pci != config.sharedFolders.at(1).pci);
        const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, config);

        const auto refuses = [&config](const QString &path, const auto &change) {
            VmConfig wrong = config;
            change(wrong);
            const QString texts = issueTexts(wrong.validate()).join(u'\n');
            return texts.contains(path) ? QString() : path + u" was accepted: "_s + texts;
        };
        const auto check = [&refuses](const QString &path, const auto &change) {
            QCOMPARE(refuses(path, change), QString());
        };
        check(u"$.usbDevices[0]"_s, [](VmConfig &c) {
            c.usbDevices[0].vendorId = u"046D"_s;
        });
        check(u"$.usbDevices[1].id"_s, [](VmConfig &c) {
            c.usbDevices[1].id = u"usbdev0"_s;
        });
        for (const QString &port : {u"1"_s, u"0-1"_s, u"1-1."_s, u"1-1.1.1.1.1.1.1"_s, u"1-1/../2"_s, u"1-1\n"_s}) {
            check(u"$.usbDevices[1].port"_s, [&port](VmConfig &c) {
                c.usbDevices[1].port = port;
            });
        }
        check(u"$.usbDevices[1]"_s, [](VmConfig &c) {
            c.usbDevices[1] = c.usbDevices[0];
        });
        check(u"$.usbDevices"_s, [](VmConfig &c) {
            c.input.usbController = UsbController::Uhci;
        });
        check(u"$.input.usbPorts"_s, [](VmConfig &c) {
            c.input.usbPorts = 16;
        });
        check(u"$.sharedFolders[1].name"_s, [](VmConfig &c) {
            c.sharedFolders[1].name = u"work"_s;
        });
        check(u"$.sharedFolders[0].name"_s, [](VmConfig &c) {
            c.sharedFolders[0].name = u"a,b"_s;
        });
        check(u"$.sharedFolders[0].path"_s, [](VmConfig &c) {
            c.sharedFolders[0].path = u"shared"_s;
        });
        check(u"$.sharedFolders[0].path"_s, [](VmConfig &c) {
            c.sharedFolders[0].path = u"/srv/../etc"_s;
        });
        check(u"$.sharedFolders[1].pci"_s, [](VmConfig &c) {
            c.sharedFolders[1].pci = c.sharedFolders[0].pci;
        });
        for (const QString &file : {u"/dev/sda"_s, u"/dev/disk/by-id/"_s, u"/dev/disk/by-id/.."_s, u"/dev/disk/by-id/../../sda"_s}) {
            check(u"$.disks[1].file"_s, [&file](VmConfig &c) {
                c.disks[1].file = file;
            });
        }
        check(u"$.disks[1].format"_s, [](VmConfig &c) {
            c.disks[1].format = DiskFormat::Qcow2;
        });
        check(u"$.disks[1].physical.sizeBytes"_s, [](VmConfig &c) {
            c.disks[1].physical->sizeBytes = 0;
        });
        check(u"$.disks[2].unit"_s, [](VmConfig &c) {
            c.disks[2].unit = 1;
        });

        // Version 9 did not know them, and such a VM keeps the hardware it has.
        QJsonObject document = sampleJson();
        document.insert(u"formatVersion"_s, 9);
        QVERIFY(!VmConfig::fromJson(toBytes(document)).has_value());
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withoutComputer(document)));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(*upgraded, sampleConfig());
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(withoutComputer(document), u"disks.0.bus"_s, u"usb"_s))).has_value());
    }

    // CFG-38, ADV-2, ADV-5 to ADV-10.
    void specialistOptions()
    {
        VmConfig config = sampleConfig();
        config.cpu.features = {{u"aes"_s, true}, {u"sse4.1"_s, false}, {u"hv-tlbflush"_s, true}};
        config.hostShare = {150, {0, 2, 11}};
        config.machine.iommu = Iommu::Virtio;
        config.machine.generationId = QUuid::createUuid();
        QVERIFY(Allocator::setWatchdog(config, true, WatchdogAction::Report).has_value());
        QVERIFY(!config.watchdog.pci);
        config.smbios = {u"Example, Inc."_s, u"Model \"A\""_s, {}, u"S/N 1"_s, {}, {}};
        const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, config);

        const auto check = [&config](const QString &path, const auto &change) {
            VmConfig wrong = config;
            change(wrong);
            const QString texts = issueTexts(wrong.validate()).join(u'\n');
            QVERIFY2(texts.contains(path), qPrintable(path + u": "_s + texts));
        };
        for (const QString &name : {QString(), u"AES"_s, u"aes,vmx"_s, u"aes=on"_s, u"-aes"_s, u"aes\n"_s, QString(49, u'a')}) {
            check(u"$.cpu.features[0].name"_s, [&name](VmConfig &c) {
                c.cpu.features[0].name = name;
            });
        }
        check(u"$.cpu.features[1].name"_s, [](VmConfig &c) {
            c.cpu.features[1].name = u"aes"_s;
        });
        for (const int percent : {-1, 4, 25501}) {
            check(u"$.hostShare.limitPercent"_s, [percent](VmConfig &c) {
                c.hostShare.limitPercent = percent;
            });
        }
        for (const QList<int> &cpus : {QList<int>{1, 1}, QList<int>{2, 1}, QList<int>{-1}, QList<int>{8192}}) {
            check(u"$.hostShare.cpus"_s, [&cpus](VmConfig &c) {
                c.hostShare.cpus = cpus;
            });
        }
        check(u"$.machine.generationId"_s, [](VmConfig &c) {
            c.machine.generationId = QUuid();
        });
        check(u"$.watchdog"_s, [](VmConfig &c) {
            c.watchdog.pci = PciAddress{u"pci.0"_s, 5, 0};
        });
        check(u"$.smbios.serial"_s, [](VmConfig &c) {
            c.smbios.serial = u"\u00e9"_s;
        });
        check(u"$.smbios.family"_s, [](VmConfig &c) {
            c.smbios.family = QString(65, u'a');
        });
        const QJsonObject present = QJsonDocument::fromJson(config.toJson()).object();
        for (const QJsonValue &number : {QJsonValue(1.5), QJsonValue(u"1"_s), QJsonValue(1e300)}) {
            QVERIFY(!VmConfig::fromJson(toBytes(withValue(present, u"hostShare.cpus.0"_s, number))).has_value());
        }

        // The older chipset has no IOMMU, and its watchdog is a card.
        QVERIFY(Allocator::changeChipset(config, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
        QVERIFY(config.machine.iommu == Iommu::None && config.watchdog.pci && config.watchdog.action == WatchdogAction::Report);
        QVERIFY(config.check().has_value());
        check(u"$.machine.iommu"_s, [](VmConfig &c) {
            c.machine.iommu = Iommu::Intel;
        });
        QVERIFY(Allocator::changeChipset(config, Chipset::Q35, u"pc-q35-10.2"_s).has_value());
        QVERIFY(config.watchdog.enabled && !config.watchdog.pci);

        // Version 10 did not know them, and such a VM keeps the hardware it has.
        QJsonObject document = sampleJson();
        document.insert(u"formatVersion"_s, 10);
        QVERIFY(!VmConfig::fromJson(toBytes(document)).has_value());
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(withoutSpecialist(document)));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(*upgraded, sampleConfig());
    }

    // CFG-42, ADV-12, ADV-13, HW-17 to HW-20, STO-10, STO-11.
    void versionThirteen()
    {
        VmConfig config = sampleConfig();
        config.cpu.hyperv = true;
        config.cpu.hypervFunctions = {u"hv-xmm-input"_s, u"hv-evmcs"_s};
        config.video.model = VideoModel::Qxl;
        config.parallelPort = true;
        config.disks[0].encrypted = true;
        config.disks[0].limits = {0, 1024, 64, 500, 0, 0};
        config.smbios.manufacturer = u"Example, Inc."_s;
        config.smbios.firmware = {u"Example"_s, u"1.2"_s, u"01/31/2026"_s, u"4.255"_s};
        config.smbios.board = {u"Maker"_s, u"Board"_s, u"A"_s, u"B1"_s, u"Tag"_s, u"Slot"_s};
        config.smbios.chassis = {u"Maker"_s, u"A"_s, u"C1"_s, u"Tag"_s, u"Sku"_s};
        config.smbios.texts = {u"one=1, two=2"_s, QString(255, u'x')};
        for (const NicModel model : {NicModel::Igb, NicModel::I82559, NicModel::Tulip, NicModel::Ne2000Pci}) {
            NicConfig nic;
            nic.id = Allocator::nextNicId(config);
            nic.model = model;
            nic.mac = u"52:54:00:00:01:0"_s + QString::number(config.nics.size());
            QVERIFY(Allocator::placeNic(config, nic).has_value());
            config.nics.append(nic);
        }
        const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, config);

        const auto check = [&config](const QString &path, const auto &change) {
            VmConfig wrong = config;
            change(wrong);
            const QString texts = issueTexts(wrong.validate()).join(u'\n');
            QVERIFY2(texts.contains(path), qPrintable(path + u": "_s + texts));
        };
        check(u"$.cpu.hypervFunctions"_s, [](VmConfig &c) {
            c.cpu.hyperv = false;
        });
        for (const QStringList &functions :
             {QStringList{u"hv-evmcs"_s, u"hv-xmm-input"_s}, QStringList{u"hv-evmcs"_s, u"hv-evmcs"_s}, QStringList{u"hv-syndbg"_s}}) {
            check(u"$.cpu.hypervFunctions"_s, [&functions](VmConfig &c) {
                c.cpu.hypervFunctions = functions;
            });
        }
        check(u"$.disks[0].encrypted"_s, [](VmConfig &c) {
            c.disks[0].format = DiskFormat::Raw;
        });
        check(u"$.disks[0].limits.totalKiB"_s, [](VmConfig &c) {
            c.disks[0].limits.totalKiB = 1024;
        });
        check(u"$.disks[0].limits.totalOperations"_s, [](VmConfig &c) {
            c.disks[0].limits.writeOperations = 100;
        });
        for (const qint64 value : {qint64(-1), qint64(63), Limits::MaxDiskKiB + 1}) {
            check(u"$.disks[0].limits.readKiB"_s, [value](VmConfig &c) {
                c.disks[0].limits.readKiB = value;
            });
        }
        check(u"$.disks[0].limits.totalOperations"_s, [](VmConfig &c) {
            c.disks[0].limits.totalOperations = 9;
        });
        for (const QString &release : {u"4"_s, u"4.256"_s, u"-1.2"_s, u"4.2,x"_s, u"4.2\n"_s, u"1.2.3"_s}) {
            check(u"$.smbios.firmware.release"_s, [&release](VmConfig &c) {
                c.smbios.firmware.release = release;
            });
        }
        check(u"$.smbios.board.serial"_s, [](VmConfig &c) {
            c.smbios.board.serial = QString(65, u'a');
        });
        check(u"$.smbios.texts[1]"_s, [](VmConfig &c) {
            c.smbios.texts[1] = u"\u00e9"_s;
        });
        check(u"$.smbios.texts"_s, [](VmConfig &c) {
            c.smbios.texts = QStringList(17, u"a"_s);
        });

        // The cards on the ISA bus and the change of the chipset.
        QVERIFY(Allocator::changeChipset(config, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
        QVERIFY(config.nics.at(1).model == NicModel::E1000 && config.nics.at(2).model == NicModel::I82559);
        for (const SoundModel model : {SoundModel::Gus, SoundModel::Adlib}) {
            QVERIFY(Allocator::setSoundModel(config, model).has_value());
            QVERIFY(!config.sound.pci && config.check().has_value());
            QCOMPARE(VmConfig::fromJson(config.toJson()).value(), config);
        }
        QVERIFY(Allocator::changeChipset(config, Chipset::Q35, u"pc-q35-10.2"_s).has_value());
        QVERIFY(config.sound.model == SoundModel::Ac97);

        // Version 12 did not know them, and such a VM keeps the hardware it has (HW-21).
        QJsonObject document = sampleJson();
        document.insert(u"formatVersion"_s, 12);
        QVERIFY(!VmConfig::fromJson(toBytes(document)).has_value());
        const QJsonObject old = withoutEncryption(document);
        const Result<VmConfig> upgraded = VmConfig::fromJson(toBytes(old));
        QVERIFY2(upgraded.has_value(), qPrintable(upgraded ? QString() : upgraded.error().fullText()));
        QCOMPARE(*upgraded, sampleConfig());
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(old, u"video.model"_s, u"qxl"_s))).has_value());
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(old, u"nics.0.model"_s, u"igb"_s))).has_value());
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(old, u"sound.model"_s, u"gus"_s))).has_value());
    }

    // USB-9.
    void usbPortsGrow()
    {
        VmConfig config = sampleConfig();
        config.input.tablet = true;
        const auto add = [&config](int number) {
            return Allocator::addUsbDevice(config, {{}, UsbMatch::Device, u"1234"_s, u"%1"_s.arg(number, 4, 16, QChar(u'0')), {}, {}, {}});
        };
        for (int i = 0; i < 3; ++i) {
            QVERIFY(add(i).has_value());
        }
        QCOMPARE(config.input.usbPorts, 4);
        for (int i = 3; i < 14; ++i) {
            QVERIFY(add(i).has_value());
        }
        QCOMPARE(config.input.usbPorts, 15);
        QVERIFY(!add(14).has_value());
        QVERIFY(!Allocator::setUsbController(config, UsbController::Ehci).has_value());
        config.usbDevices.resize(1);
        QVERIFY(Allocator::setUsbController(config, UsbController::Uhci).has_value());
        QCOMPARE(config.input.usbPorts, 4);
        QVERIFY(config.check().has_value());
        QVERIFY(!add(1).has_value());
    }

    void optionsFollowTheHardware()
    {
        VmConfig config = sampleConfig();
        const QString disk = config.disks.at(0).id;
        QVERIFY(Allocator::changeDiskBus(config, disk, DiskBus::VirtioBlk).has_value());
        config.disks[0].ioThread = true;
        QVERIFY(config.check().has_value());
        QVERIFY(Allocator::changeDiskBus(config, disk, DiskBus::Sata).has_value());
        QVERIFY(!config.disks.at(0).ioThread && config.disks.at(0).ssd);
        config.disks[0].ioThread = true;
        QVERIFY(issueTexts(config.validate()).join(u'\n').contains(u"$.disks[0].ioThread"_s));
        config.disks[0].ioThread = false;

        // Only VirtIO and the built-in DHCP can tell the guest its MTU.
        config.nics[0].backend = NicBackend::None;
        config.nics[0].forwards.clear();
        config.nics[0].mtu = 1400;
        QVERIFY(config.check().has_value());
        QVERIFY(Allocator::changeNicModel(config, config.nics.at(0).id, NicModel::E1000e).has_value());
        QCOMPARE(config.nics.at(0).mtu, 0);
        config.nics[0].mtu = 1400;
        QVERIFY(issueTexts(config.validate()).join(u'\n').contains(u"$.nics[0].mtu"_s));
    }

    void serialPorts()
    {
        QList<SerialConfig> serials;
        for (int i = 0; i < Limits::MaxSerials; ++i) {
            QVERIFY(Allocator::addSerial(serials, i == 2 ? u"/dev/ttyUSB0"_s : QString()).has_value());
        }
        QVERIFY(!Allocator::addSerial(serials).has_value());
        QVERIFY(!Allocator::removeSerial(serials, u"serial4"_s).has_value());
        QVERIFY(Allocator::removeSerial(serials, u"serial1"_s).has_value());
        QCOMPARE(serials.size(), 3);
        QCOMPARE(serials.at(1).id, u"serial1"_s);
        QCOMPARE(serials.at(1).device, u"/dev/ttyUSB0"_s);
        QCOMPARE(serials.at(2).id, u"serial2"_s);
    }

    // CFG-26: a combination that cannot exist is refused, naming both settings.
    void impossibleCombinations()
    {
        const auto issuesWith = [](Chipset chipset, auto change) {
            VmConfig config = sampleConfig();
            if (chipset == Chipset::I440fx && !Allocator::changeChipset(config, chipset, u"pc-i440fx-10.2"_s)) {
                return u"the chipset could not be changed"_s;
            }
            change(config);
            return issueTexts(config.validate()).join(u'\n');
        };
        const auto q35 = Chipset::Q35;
        const auto i440fx = Chipset::I440fx;
        QCOMPARE(issuesWith(i440fx, [](VmConfig &) { }), QString());
        const auto names = [](const QString &issues, const QString &path) {
            return issues.contains(path) && issues.contains(u"machine.chipset"_s);
        };
        QVERIFY(names(issuesWith(q35,
                                 [](VmConfig &c) {
                                     c.disks[0].bus = DiskBus::Ide;
                                 }),
                      u"$.disks[0].bus"_s));
        QVERIFY(names(issuesWith(i440fx,
                                 [](VmConfig &c) {
                                     c.disks[0].bus = DiskBus::Sata;
                                 }),
                      u"$.disks[0].bus"_s));
        QVERIFY(names(issuesWith(i440fx,
                                 [](VmConfig &c) {
                                     c.disks[0].bus = DiskBus::Nvme;
                                 }),
                      u"$.disks[0].bus"_s));
        QVERIFY(names(issuesWith(q35,
                                 [](VmConfig &c) {
                                     c.nics[0].model = NicModel::Ne2000;
                                 }),
                      u"$.nics[0].model"_s));
        QVERIFY(names(issuesWith(i440fx,
                                 [](VmConfig &c) {
                                     c.nics[0].model = NicModel::E1000e;
                                 }),
                      u"$.nics[0].model"_s));
        QVERIFY(names(issuesWith(q35,
                                 [](VmConfig &c) {
                                     c.sound.model = SoundModel::Sb16;
                                 }),
                      u"$.sound.model"_s));
        QVERIFY(names(issuesWith(q35,
                                 [](VmConfig &c) {
                                     c.floppies.append(FloppyConfig{u"fd0"_s, 0, {}, false, {}});
                                 }),
                      u"$.floppies"_s));
        QVERIFY(names(issuesWith(i440fx,
                                 [](VmConfig &c) {
                                     c.tpm.enabled = true;
                                 }),
                      u"$.tpm.enabled"_s));
        QVERIFY(names(issuesWith(i440fx,
                                 [](VmConfig &c) {
                                     c.machine.firmware = Firmware::Uefi;
                                     c.uefi = UefiConfig{true, u"uefi/variables.fd"_s};
                                 }),
                      u"$.uefi.secureBoot"_s));
        QVERIFY(issuesWith(q35, [](VmConfig &c) {
                    c.machine.firmware = Firmware::Uefi;
                }).contains(u"$.uefi"_s));
        QVERIFY(issuesWith(q35, [](VmConfig &c) {
                    c.uefi = UefiConfig{false, u"uefi/variables.fd"_s};
                }).contains(u"$.uefi"_s));
        QVERIFY(issuesWith(q35, [](VmConfig &c) {
                    c.disks[0].bus = DiskBus::VirtioScsi;
                }).contains(u"$.disks[0].bus"_s));
        QVERIFY(issuesWith(q35, [](VmConfig &c) {
                    c.sound.model = SoundModel::Ac97;
                }).contains(u"$.sound"_s));
        // An older card has to be behind the bridge, a newer one on a port of its own.
        QVERIFY(issuesWith(q35, [](VmConfig &c) {
                    c.nics[0].model = NicModel::E1000;
                }).contains(u"$.nics[0].pci.bus"_s));
        QVERIFY(issuesWith(q35, [](VmConfig &c) {
                    c.machine.pciBridge = u"rp0"_s;
                }).contains(u"$.rng.pci.bus"_s));
        QVERIFY(issuesWith(i440fx, [](VmConfig &c) {
                    c.nics[0].pci.slot = 2;
                }).contains(u"$.nics[0].pci"_s));
        QVERIFY(issuesWith(i440fx, [](VmConfig &c) {
                    c.nics[0].pci.slot = c.disks[0].pci.slot;
                }).contains(u"$.nics[0].pci.bus"_s));
        QVERIFY(issuesWith(i440fx, [](VmConfig &c) {
                    c.machine.pciBridge = u"rp0"_s;
                }).contains(u"$.machine.pciPorts"_s));
        // A disk and a CD drive cannot share a port.
        QVERIFY(issuesWith(q35, [](VmConfig &c) {
                    c.disks[0].bus = DiskBus::Sata;
                    c.disks[0].unit = 1;
                    c.cdroms.append(CdromConfig{u"cd0"_s, 1, {}, {}});
                }).contains(u"$.cdroms[0].unit"_s));
    }

    // A version 1 document with keys of version 2 is damaged, not half upgraded.
    void versionOneIsStrict()
    {
        for (const QString &key : {u"cdroms"_s, u"video"_s, u"input"_s}) {
            const QJsonObject json = withValue(sampleJsonVersionOne(), key, sampleJson().value(key));
            const Result<VmConfig> parsed = VmConfig::fromJson(toBytes(json));
            QVERIFY(!parsed.has_value());
            QVERIFY(parsed.error().fullText().contains(u"$."_s + key));
        }
    }

    // CD-1, CFG-23.
    void cdDrives()
    {
        VmConfig config = sampleConfig();
        for (int i = 0; i < Limits::MaxCdroms; ++i) {
            const Result<CdromConfig> cdrom = Allocator::newCdrom(config);
            QVERIFY(cdrom.has_value());
            config.cdroms.append(*cdrom);
        }
        QVERIFY(config.validate().isEmpty());
        QVERIFY(!Allocator::newCdrom(config).has_value());
        config.cdroms[1].file = u"/isos/some, installer.iso"_s;
        config.cdroms[1].bootIndex = 2;
        const Result<VmConfig> parsed = VmConfig::fromJson(config.toJson());
        QVERIFY(parsed.has_value());
        QCOMPARE(*parsed, config);

        const auto issuesWith = [&config](auto change) {
            VmConfig changed = config;
            change(changed);
            return issueTexts(changed.validate()).join(u'\n');
        };
        QVERIFY(issuesWith([](VmConfig &c) {
                    c.cdroms[2].id = u"cd0"_s;
                }).contains(u"$.cdroms[2].id"_s));
        QVERIFY(issuesWith([](VmConfig &c) {
                    c.cdroms[2].id = u"cd9"_s;
                }).contains(u"$.cdroms[2].id"_s));
        QVERIFY(issuesWith([](VmConfig &c) {
                    c.cdroms[2].unit = 0;
                }).contains(u"$.cdroms[2].unit"_s));
        QVERIFY(issuesWith([](VmConfig &c) {
                    c.cdroms[2].unit = 6;
                }).contains(u"$.cdroms[2].unit"_s));
        QVERIFY(issuesWith([](VmConfig &c) {
                    c.cdroms[2].file = u"../x.iso"_s;
                }).contains(u"$.cdroms[2].file"_s));
        // Position 1 belongs to the disk.
        QVERIFY(issuesWith([](VmConfig &c) {
                    c.cdroms[2].bootIndex = 1;
                }).contains(u"$.cdroms[2].bootIndex"_s));
    }

    // CFG-6: a newer format is recognised as such, not reported as garbage.
    void newerFormatIsRefused()
    {
        const Result<VmConfig> parsed = VmConfig::fromJson(toBytes(withValue(sampleJson(), u"formatVersion"_s, CurrentFormatVersion + 1)));
        QVERIFY(!parsed.has_value());
        QCOMPARE(parsed.error().code, ErrorCode::ConfigTooNew);
    }

    // CFG-9: size limit and malformed input.
    void rejectsOversizedInput()
    {
        const QByteArray huge(MaxConfigBytes + 1, ' ');
        const Result<VmConfig> parsed = VmConfig::fromJson(huge);
        QVERIFY(!parsed.has_value());
        QCOMPARE(parsed.error().code, ErrorCode::InvalidConfig);
    }

    void rejectsNonJson_data()
    {
        QTest::addColumn<QByteArray>("input");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("text") << QByteArray("not json");
        QTest::newRow("array") << QByteArray("[]");
        QTest::newRow("number") << QByteArray("1");
        QTest::newRow("truncated") << sampleConfig().toJson().left(100);
        QTest::newRow("empty object") << QByteArray("{}");
        QTest::newRow("binary") << QByteArray("\x00\xff\xfe\x01", 4);
    }

    void rejectsNonJson()
    {
        QFETCH(QByteArray, input);
        const Result<VmConfig> parsed = VmConfig::fromJson(input);
        QVERIFY(!parsed.has_value());
        QCOMPARE(parsed.error().code, ErrorCode::InvalidConfig);
    }

    // CFG-8: every damaged value is refused, and the message names its JSON path.
    void rejectsBadValue_data()
    {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QJsonValue>("value");
        QTest::addColumn<QString>("expectedPath");

        const auto row = [](const char *name, const QString &path, const QJsonValue &value, const QString &expectedPath) {
            QTest::newRow(name) << path << value << expectedPath;
        };
        row("unknown top-level key", u"colour"_s, u"blue"_s, u"$.colour"_s);
        row("unknown nested key", u"cpu.speed"_s, 3, u"$.cpu.speed"_s);
        row("name with space", u"name"_s, u"my vm"_s, u"$.name"_s);
        row("name empty", u"name"_s, QString(), u"$.name"_s);
        row("name too long", u"name"_s, QString(65, u'a'), u"$.name"_s);
        row("name starts with dot", u"name"_s, u".hidden"_s, u"$.name"_s);
        row("name wrong type", u"name"_s, 5, u"$.name"_s);
        row("uuid malformed", u"uuid"_s, u"1234"_s, u"$.uuid"_s);
        row("uuid upper case", u"uuid"_s, u"6F1C2A0E-3B5D-4C8E-9A41-2D7E5B90C113"_s, u"$.uuid"_s);
        row("uuid with braces", u"uuid"_s, u"{6f1c2a0e-3b5d-4c8e-9a41-2d7e5b90c113}"_s, u"$.uuid"_s);
        row("created not a date", u"created"_s, u"yesterday"_s, u"$.created"_s);
        row("created without zone", u"created"_s, u"2026-01-31T12:00:00"_s, u"$.created"_s);
        row("created with fraction", u"created"_s, u"2026-01-31T12:00:00.500Z"_s, u"$.created"_s);
        row("name trailing newline", u"name"_s, u"sample\n"_s, u"$.name"_s);
        row("machine version trailing newline", u"machine.version"_s, u"pc-q35-10.2\n"_s, u"$.machine.version"_s);
        row("disk file unpaired surrogate", u"disks.0.file"_s, QString(QChar(0xd800)), u"$.disks[0].file"_s);
        row("forward address short spelling", u"nics.0.backend.forwards.0.hostAddress"_s, u"127.1"_s, u"$.nics[0].backend.forwards[0].hostAddress"_s);
        row("revision negative", u"revision"_s, -1, u"$.revision"_s);
        row("revision fractional", u"revision"_s, 1.5, u"$.revision"_s);
        row("description control character", u"description"_s, u"a\u0007b"_s, u"$.description"_s);
        row("os upper case", u"os"_s, u"Debian"_s, u"$.os"_s);
        row("chipset unknown", u"machine.chipset"_s, u"x58"_s, u"$.machine.chipset"_s);
        row("machine version unversioned", u"machine.version"_s, u"q35"_s, u"$.machine.version"_s);
        row("machine version injection", u"machine.version"_s, u"pc-q35-10.2,accel=tcg"_s, u"$.machine.version"_s);
        row("accel unknown", u"machine.accel"_s, u"xen"_s, u"$.machine.accel"_s);
        row("firmware unknown", u"machine.firmware"_s, u"coreboot"_s, u"$.machine.firmware"_s);
        row("port id pattern", u"machine.pciPorts.0.id"_s, u"port0"_s, u"$.machine.pciPorts[0].id"_s);
        row("port id duplicate", u"machine.pciPorts.1.id"_s, u"rp0"_s, u"$.machine.pciPorts[1].id"_s);
        row("port slot reserved low", u"machine.pciPorts.0.slot"_s, 1, u"$.machine.pciPorts[0].slot"_s);
        row("port slot reserved high", u"machine.pciPorts.0.slot"_s, 31, u"$.machine.pciPorts[0].slot"_s);
        row("port function range", u"machine.pciPorts.0.function"_s, 8, u"$.machine.pciPorts[0].function"_s);
        row("port position duplicate", u"machine.pciPorts.1.function"_s, 0, u"$.machine.pciPorts[1]"_s);
        row("port chassis zero", u"machine.pciPorts.0.chassis"_s, 0, u"$.machine.pciPorts[0].chassis"_s);
        row("port chassis duplicate", u"machine.pciPorts.1.chassis"_s, 1, u"$.machine.pciPorts[1].chassis"_s);
        row("cpu model unknown", u"cpu.model"_s, u"z80"_s, u"$.cpu.model"_s);
        row("cpu sockets zero", u"cpu.sockets"_s, 0, u"$.cpu.sockets"_s);
        row("cpu cores zero", u"cpu.cores"_s, 0, u"$.cpu.cores"_s);
        row("cpu cores huge", u"cpu.cores"_s, 100000, u"$.cpu.cores"_s);
        row("cpu threads three", u"cpu.threads"_s, 3, u"$.cpu.threads"_s);
        row("cpu count as string", u"cpu.cores"_s, u"2"_s, u"$.cpu.cores"_s);
        row("memory too small", u"memory.sizeMiB"_s, 1, u"$.memory.sizeMiB"_s);
        row("memory too large", u"memory.sizeMiB"_s, 99999999999.0, u"$.memory.sizeMiB"_s);
        row("disk id pattern", u"disks.0.id"_s, u"hda"_s, u"$.disks[0].id"_s);
        row("disk bus unknown", u"disks.0.bus"_s, u"scsi"_s, u"$.disks[0].bus"_s);
        row("disk format unknown", u"disks.0.format"_s, u"vmdk"_s, u"$.disks[0].format"_s);
        row("disk file empty", u"disks.0.file"_s, QString(), u"$.disks[0].file"_s);
        row("disk file escapes folder", u"disks.0.file"_s, u"../other/disk.qcow2"_s, u"$.disks[0].file"_s);
        row("disk file escapes after a colon", u"disks.0.file"_s, u":/../../x.qcow2"_s, u"$.disks[0].file"_s);
        row("disk file escapes after cleaning", u"disks.0.file"_s, u"disks/../../x.qcow2"_s, u"$.disks[0].file"_s);
        row("disk file control character", u"disks.0.file"_s, u"disks/a\nb.qcow2"_s, u"$.disks[0].file"_s);
        row("disk boot index zero", u"disks.0.bootIndex"_s, 0, u"$.disks[0].bootIndex"_s);
        row("disk readOnly as number", u"disks.0.readOnly"_s, 1, u"$.disks[0].readOnly"_s);
        row("disk port unknown", u"disks.0.pci.bus"_s, u"rp99"_s, u"$.disks[0].pci.bus"_s);
        row("disk port shared with rng", u"disks.0.pci.bus"_s, u"rp0"_s, u"$.rng.pci.bus"_s);
        row("disk slot not zero", u"disks.0.pci.slot"_s, 1, u"$.disks[0].pci"_s);
        row("nic id pattern", u"nics.0.id"_s, u"eth0"_s, u"$.nics[0].id"_s);
        row("nic model unknown", u"nics.0.model"_s, u"tulips"_s, u"$.nics[0].model"_s);
        row("nic mac upper case", u"nics.0.mac"_s, u"52:54:00:4A:1C:9E"_s, u"$.nics[0].mac"_s);
        row("nic mac multicast", u"nics.0.mac"_s, u"53:54:00:4a:1c:9e"_s, u"$.nics[0].mac"_s);
        row("nic mac short", u"nics.0.mac"_s, u"52:54:00"_s, u"$.nics[0].mac"_s);
        row("nic backend unknown", u"nics.0.backend.type"_s, u"tap"_s, u"$.nics[0].backend.type"_s);
        row("forward protocol unknown", u"nics.0.backend.forwards.0.protocol"_s, u"sctp"_s, u"$.nics[0].backend.forwards[0].protocol"_s);
        row("forward address not an address", u"nics.0.backend.forwards.0.hostAddress"_s, u"localhost"_s, u"$.nics[0].backend.forwards[0].hostAddress"_s);
        row("forward host port zero", u"nics.0.backend.forwards.0.hostPort"_s, 0, u"$.nics[0].backend.forwards[0].hostPort"_s);
        row("forward guest port too high", u"nics.0.backend.forwards.0.guestPort"_s, 70000, u"$.nics[0].backend.forwards[0].guestPort"_s);
        row("serial id out of range", u"serials.0.id"_s, u"serial4"_s, u"$.serials[0].id"_s);
        row("serial backend unknown", u"serials.0.backend"_s, u"pty"_s, u"$.serials[0].backend"_s);
        row("rng enabled without address", u"rng.pci"_s, QJsonValue(), u"$.rng"_s);
        row("shutdown timeout zero", u"lifecycle.shutdownTimeoutSec"_s, 0, u"$.lifecycle.shutdownTimeoutSec"_s);
        row("shutdown timeout huge", u"lifecycle.shutdownTimeoutSec"_s, 99999, u"$.lifecycle.shutdownTimeoutSec"_s);
        row("autostart as string", u"lifecycle.autostart"_s, u"yes"_s, u"$.lifecycle.autostart"_s);
        row("extra args not a list", u"extraArgs"_s, u"-snapshot"_s, u"$.extraArgs"_s);
        row("extra arg not a string", u"extraArgs"_s, QJsonArray{1}, u"$.extraArgs[0]"_s);
        row("extra arg control character", u"extraArgs"_s, QJsonArray{u"a\u0000b"_s}, u"$.extraArgs[0]"_s);
        row("video model unknown", u"video.model"_s, u"s3"_s, u"$.video.model"_s);
        row("no screen", u"video.screens"_s, 0, u"$.video.screens"_s);
        row("five screens", u"video.screens"_s, 5, u"$.video.screens"_s);
        row("screens as text", u"video.screens"_s, u"2"_s, u"$.video.screens"_s);
        row("two screens without virtio", u"video.screens"_s, 2, u"$.video.screens"_s);
        row("numa as number", u"cpu.numa"_s, 1, u"$.cpu.numa"_s);
        row("unknown cache mode", u"disks.0.cache"_s, u"fast"_s, u"$.disks[0].cache"_s);
        row("mtu too small", u"nics.0.mtu"_s, 1279, u"$.nics[0].mtu"_s);
        row("mtu too large", u"nics.0.mtu"_s, 9001, u"$.nics[0].mtu"_s);
        row("start order", u"lifecycle.startOrder"_s, 1000, u"$.lifecycle.startOrder"_s);
        row("start delay", u"lifecycle.startDelaySec"_s, -1, u"$.lifecycle.startDelaySec"_s);
        row("protected as number", u"lifecycle.protected"_s, 1, u"$.lifecycle.protected"_s);
        row("nine sockets", u"cpu.sockets"_s, 9, u"$.cpu.sockets"_s);
        row("three threads", u"cpu.threads"_s, 3, u"$.cpu.threads"_s);
        row("tablet as number", u"input.tablet"_s, 1, u"$.input.tablet"_s);
        row("clock unknown", u"machine.clock"_s, u"mars"_s, u"$.machine.clock"_s);
        row("sound model unknown", u"sound.model"_s, u"opl3"_s, u"$.sound.model"_s);
        row("sound output unknown", u"sound.output"_s, u"alsa"_s, u"$.sound.output"_s);
        row("usb controller unknown", u"input.usbController"_s, u"ohci"_s, u"$.input.usbController"_s);
        row("tpm as text", u"tpm.enabled"_s, u"yes"_s, u"$.tpm.enabled"_s);
        row("cdroms not a list", u"cdroms"_s, 5, u"$.cdroms"_s);
        row("disks not a list", u"disks"_s, 5, u"$.disks"_s);
        row("disk entry not an object", u"disks"_s, QJsonArray{5}, u"$.disks[0]"_s);
    }

    void rejectsBadValue()
    {
        QFETCH(QString, path);
        QFETCH(QJsonValue, value);
        QFETCH(QString, expectedPath);

        const QJsonObject damaged =
            value.isUndefined() || (value.isNull() && path == u"rng.pci"_s) ? without(sampleJson(), path) : withValue(sampleJson(), path, value);
        const Result<VmConfig> parsed = VmConfig::fromJson(toBytes(damaged));
        QVERIFY2(!parsed.has_value(), "the damaged configuration was accepted");
        QCOMPARE(parsed.error().code, ErrorCode::InvalidConfig);
        const QString details = parsed.error().details.join(u'\n');
        QVERIFY2(details.contains(expectedPath + u':'), qPrintable(u"expected a message about %1, got:\n%2"_s.arg(expectedPath, details)));
    }

    void rejectsMissingKey_data()
    {
        QTest::addColumn<QString>("path");
        for (const char *path : {"uuid",
                                 "name",
                                 "description",
                                 "os",
                                 "created",
                                 "revision",
                                 "machine",
                                 "machine.chipset",
                                 "machine.version",
                                 "machine.accel",
                                 "machine.firmware",
                                 "machine.pciPorts",
                                 "cpu",
                                 "cpu.model",
                                 "cpu.sockets",
                                 "cpu.cores",
                                 "cpu.threads",
                                 "memory",
                                 "memory.sizeMiB",
                                 "disks",
                                 "disks.0.id",
                                 "disks.0.bus",
                                 "disks.0.file",
                                 "disks.0.format",
                                 "disks.0.readOnly",
                                 "disks.0.discard",
                                 "disks.0.pci",
                                 "disks.0.pci.bus",
                                 "nics",
                                 "nics.0.mac",
                                 "nics.0.backend",
                                 "nics.0.backend.type",
                                 "nics.0.pci",
                                 "serials",
                                 "serials.0.log",
                                 "rng",
                                 "rng.enabled",
                                 "lifecycle",
                                 "lifecycle.autostart",
                                 "lifecycle.shutdownTimeoutSec",
                                 "extraArgs",
                                 "cdroms",
                                 "video",
                                 "video.model",
                                 "video.screens",
                                 "input",
                                 "input.tablet",
                                 "input.usbController",
                                 "disks.0.cache",
                                 "disks.0.ssd",
                                 "disks.0.ioThread",
                                 "nics.0.mtu",
                                 "lifecycle.startOrder",
                                 "lifecycle.startDelaySec",
                                 "lifecycle.protected",
                                 "machine.clock",
                                 "cpu.hyperv",
                                 "cpu.numa",
                                 "tpm",
                                 "tpm.enabled",
                                 "sound",
                                 "sound.model",
                                 "sound.output",
                                 "floppies",
                                 "parallelPort",
                                 "cpu.hypervFunctions",
                                 "disks.0.encrypted",
                                 "smbios.firmware",
                                 "smbios.board",
                                 "smbios.board.asset",
                                 "smbios.chassis",
                                 "smbios.texts"}) {
            QTest::newRow(path) << QString::fromLatin1(path);
        }
    }

    void rejectsMissingKey()
    {
        QFETCH(QString, path);
        const Result<VmConfig> parsed = VmConfig::fromJson(toBytes(without(sampleJson(), path)));
        QVERIFY2(!parsed.has_value(), "a configuration with a missing key was accepted");
        QCOMPARE(parsed.error().code, ErrorCode::InvalidConfig);
    }

    // Port functions of one slot must include function 0.
    void rejectsSlotWithoutFunctionZero()
    {
        VmConfig config = sampleConfig();
        config.machine.pciPorts.removeFirst();
        // rp0 held the random number device; move it so only the port rule is broken.
        config.rng.pci->bus = u"rp7"_s;
        const QStringList issues = issueTexts(config.validate());
        QVERIFY2(issues.join(u'\n').contains(u"function 0"_s), qPrintable(issues.join(u'\n')));
    }

    void acceptsOptionalValues()
    {
        // No boot index, IPv6 forward, a card without a backend, an empty description.
        QJsonObject json = without(sampleJson(), u"disks.0.bootIndex"_s);
        json = withValue(json, u"nics.0.backend.forwards.0.hostAddress"_s, u"::1"_s);
        QVERIFY(VmConfig::fromJson(toBytes(json)).has_value());

        json = withValue(sampleJson(), u"nics.0.backend"_s, QJsonObject{{u"type"_s, u"none"_s}});
        QVERIFY(VmConfig::fromJson(toBytes(json)).has_value());
    }

    void forwardsNeedPasst()
    {
        const QJsonObject json = withValue(sampleJson(), u"nics.0.backend.type"_s, u"none"_s);
        QVERIFY(!VmConfig::fromJson(toBytes(json)).has_value());
    }

    void hostModelNeedsKvm()
    {
        const QJsonObject json = withValue(sampleJson(), u"machine.accel"_s, u"tcg"_s);
        QVERIFY(!VmConfig::fromJson(toBytes(json)).has_value());
        QVERIFY(VmConfig::fromJson(toBytes(withValue(json, u"cpu.model"_s, u"max"_s))).has_value());
    }

    // CFG-2.
    void vmNames_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("valid");
        QTest::newRow("simple") << u"debian13"_s << true;
        QTest::newRow("punctuation") << u"Win-11_test.2"_s << true;
        QTest::newRow("digit first") << u"7zip"_s << true;
        QTest::newRow("64 characters") << QString(64, u'a') << true;
        QTest::newRow("65 characters") << QString(65, u'a') << false;
        QTest::newRow("empty") << QString() << false;
        QTest::newRow("space") << u"my vm"_s << false;
        QTest::newRow("slash") << u"a/b"_s << false;
        QTest::newRow("leading hyphen") << u"-rf"_s << false;
        QTest::newRow("leading dot") << u".x"_s << false;
        QTest::newRow("comma") << u"a,b"_s << false;
        QTest::newRow("non-ASCII") << u"café"_s << false;
        QTest::newRow("trailing newline") << u"abc\n"_s << false;
    }

    void vmNames()
    {
        QFETCH(QString, name);
        QFETCH(bool, valid);
        QCOMPARE(isValidVmName(name), valid);
    }
};

QTEST_GUILESS_MAIN(VmConfigTest)

#include "vmconfigtest.moc"
