// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "testsupport.h"

#include "config/allocator.h"

#include <QRegularExpression>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;

class AllocatorTest : public QObject
{
    Q_OBJECT

private:
    static NewVmOptions options()
    {
        NewVmOptions result;
        result.name = u"fresh"_s;
        result.machineVersion = u"pc-q35-10.2"_s;
        return result;
    }

private Q_SLOTS:
    // CFG-13: a new VM has eight ports filling slot 2, chassis 1 to 8.
    void newVmHasOnePortGroup()
    {
        const Result<VmConfig> config = makeNewVm(options(), QUuid::createUuid(), QDateTime::currentDateTimeUtc());
        QVERIFY(config.has_value());
        QCOMPARE(config->machine.pciPorts.size(), 8);
        for (int i = 0; i < 8; ++i) {
            const PciPort &port = config->machine.pciPorts.at(i);
            QCOMPARE(port.id, u"rp%1"_s.arg(i));
            QCOMPARE(port.slot, 2);
            QCOMPARE(port.function, i);
            QCOMPARE(port.chassis, i + 1);
        }
        QVERIFY(config->validate().isEmpty());
        QVERIFY(config->rng.enabled);
        QCOMPARE(config->rng.pci->bus, u"rp0"_s);
        QCOMPARE(config->serials.size(), 1);
        QVERIFY(config->cpu.model == CpuModel::Host);
    }

    void emulatedVmUsesMaxCpuModel()
    {
        NewVmOptions emulated = options();
        emulated.accel = Accel::Tcg;
        const Result<VmConfig> config = makeNewVm(emulated, QUuid::createUuid(), QDateTime::currentDateTimeUtc());
        QVERIFY(config.has_value());
        QVERIFY(config->cpu.model == CpuModel::Max);
    }

    void rejectsInvalidOptions()
    {
        NewVmOptions bad = options();
        bad.name = u"not valid"_s;
        QVERIFY(!makeNewVm(bad, QUuid::createUuid(), QDateTime::currentDateTimeUtc()).has_value());
        bad = options();
        bad.memoryMiB = 1;
        QVERIFY(!makeNewVm(bad, QUuid::createUuid(), QDateTime::currentDateTimeUtc()).has_value());
        bad = options();
        bad.cores = 0;
        QVERIFY(!makeNewVm(bad, QUuid::createUuid(), QDateTime::currentDateTimeUtc()).has_value());
    }

    void devicesTakeLowestFreePort()
    {
        VmConfig config = sampleConfig();
        // sampleConfig() used rp0 (rng), rp1 (disk) and rp2 (network card).
        QCOMPARE(config.disks.at(0).pci.bus, u"rp1"_s);
        QCOMPARE(config.nics.at(0).pci.bus, u"rp2"_s);
        QCOMPARE(Allocator::freePortAddress(config)->bus, u"rp3"_s);

        // A freed port is reused before higher ones.
        config.disks.clear();
        QCOMPARE(Allocator::freePortAddress(config)->bus, u"rp1"_s);
    }

    // When all ports are taken a second group appears on the next slot.
    void secondGroupWhenFull()
    {
        VmConfig config = sampleConfig();
        while (config.disks.size() < 6) {
            DiskConfig disk;
            disk.id = Allocator::nextDiskId(config);
            disk.file = u"disks/"_s + disk.id + u".qcow2"_s;
            disk.pci = *Allocator::freePortAddress(config);
            config.disks.append(disk);
        }
        QCOMPARE(config.machine.pciPorts.size(), 8);
        const Result<PciAddress> next = Allocator::freePortAddress(config);
        QVERIFY(next.has_value());
        QCOMPARE(config.machine.pciPorts.size(), 16);
        QCOMPARE(next->bus, u"rp8"_s);
        QCOMPARE(config.machine.pciPorts.at(8).slot, 3);
        QCOMPARE(config.machine.pciPorts.at(8).function, 0);
        QCOMPARE(config.machine.pciPorts.at(8).chassis, 9);
        QVERIFY(config.validate().isEmpty());
    }

    // CFG-27: older PCI cards share one bridge, which is added when the first one needs it.
    void bridgeForOlderCards()
    {
        VmConfig config = sampleConfig();
        QVERIFY(Allocator::changeNicModel(config, u"net0"_s, NicModel::E1000).has_value());
        // Its own port became free, and the bridge took the lowest free one.
        QCOMPARE(*config.machine.pciBridge, u"rp2"_s);
        QCOMPARE(config.nics.at(0).pci, (PciAddress{u"pci1"_s, 1, 0}));
        QVERIFY(Allocator::setSoundModel(config, SoundModel::Ac97).has_value());
        QCOMPARE(*config.sound.pci, (PciAddress{u"pci1"_s, 2, 0}));
        QVERIFY(Allocator::setSoundModel(config, SoundModel::Hda).has_value());
        QCOMPARE(*config.sound.pci, (PciAddress{u"pcie.0"_s, 0x1b, 0}));
        QCOMPARE(Allocator::freePortAddress(config)->bus, u"rp3"_s);
        QVERIFY(config.validate().isEmpty());
    }

    // CFG-27: everything on i440FX shares one bus.
    void i440fxAddresses()
    {
        NewVmOptions old = options();
        old.machineVersion = u"pc-i440fx-10.2"_s;
        old.hardware.chipset = Chipset::I440fx;
        old.hardware.sound = SoundModel::Ac97;
        old.hardware.floppies = 1;
        Result<VmConfig> config = makeNewVm(old, QUuid::createUuid(), QDateTime::currentDateTimeUtc());
        QVERIFY2(config.has_value(), qPrintable(config ? QString() : config.error().fullText()));
        QVERIFY(config->machine.pciPorts.isEmpty());
        QCOMPARE(*config->rng.pci, (PciAddress{u"pci.0"_s, 3, 0}));
        QCOMPARE(*config->sound.pci, (PciAddress{u"pci.0"_s, 4, 0}));
        QCOMPARE(config->floppies.size(), 1);
        int cards = 0;
        while (true) {
            NicConfig nic;
            nic.id = Allocator::nextNicId(*config);
            nic.mac = Allocator::generateMac({});
            nic.model = NicModel::E1000;
            if (!Allocator::placeNic(*config, nic)) {
                break;
            }
            config->nics.append(nic);
            QVERIFY(++cards < 100);
        }
        QCOMPARE(cards, 24);
        QVERIFY(config->validate().isEmpty());
    }

    // HW-1, HW-8: disks and CD drives share the ports of the chipset's controller.
    void controllerPorts()
    {
        VmConfig config = sampleConfig();
        QVERIFY(Allocator::changeDiskBus(config, u"disk0"_s, DiskBus::Sata).has_value());
        QCOMPARE(config.disks.at(0).unit, 0);
        config.cdroms.append(*Allocator::newCdrom(config));
        QCOMPARE(config.cdroms.at(0).unit, 1);
        QVERIFY(Allocator::changeChipset(config, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
        QVERIFY(config.disks.at(0).bus == DiskBus::Ide);
        QCOMPARE(config.disks.at(0).unit, 0);
        QCOMPARE(config.cdroms.at(0).unit, 2);
        for (int i = 0; i < 2; ++i) {
            config.cdroms.append(*Allocator::newCdrom(config));
        }
        QVERIFY(config.validate().isEmpty());
        QVERIFY(!Allocator::newCdrom(config).has_value());
        DiskConfig disk;
        disk.id = u"disk1"_s;
        disk.bus = DiskBus::Ide;
        QVERIFY(!Allocator::placeDisk(config, disk).has_value());
    }

    void scsiDisksShareOneController()
    {
        VmConfig config = sampleConfig();
        for (int i = 0; i < Limits::MaxScsiDisks; ++i) {
            DiskConfig disk;
            disk.id = Allocator::nextDiskId(config);
            disk.file = u"disks/"_s + disk.id + u".qcow2"_s;
            disk.bus = DiskBus::VirtioScsi;
            QVERIFY(Allocator::placeDisk(config, disk).has_value());
            QCOMPARE(disk.unit, i);
            config.disks.append(disk);
        }
        QCOMPARE(config.scsiController->bus, u"rp3"_s);
        QVERIFY(config.validate().isEmpty());
        DiskConfig extra;
        extra.bus = DiskBus::VirtioScsi;
        QVERIFY(!Allocator::placeDisk(config, extra).has_value());
    }

    // NIC-10: a new card comes last, also when a place before the others is free.
    void networkCardsKeepTheirOrder()
    {
        for (const Chipset chipset : {Chipset::Q35, Chipset::I440fx}) {
            VmConfig config = sampleConfig();
            if (chipset == Chipset::I440fx) {
                QVERIFY(Allocator::changeChipset(config, chipset, u"pc-i440fx-10.2"_s).has_value());
            }
            int cards = 0;
            const auto add = [&config, &cards](NicModel model) {
                NicConfig nic;
                nic.id = Allocator::nextNicId(config);
                nic.mac = u"52:54:00:00:01:%1"_s.arg(++cards, 2, 16, u'0');
                nic.model = model;
                const bool placed = Allocator::placeNic(config, nic).has_value();
                config.nics.append(nic);
                return placed;
            };
            const auto listed = [&config] {
                QStringList ids;
                for (const NicConfig &nic : std::as_const(config.nics)) {
                    ids.append(nic.id);
                }
                return ids;
            };
            for (int i = 0; i < 9; ++i) {
                QVERIFY(add(NicModel::VirtioNet));
                QCOMPARE(Hardware::guestNicOrder(config), listed());
            }
            // The places of the others do not change, and the hole is not used.
            const QList<NicConfig> before = config.nics;
            config.disks.clear();
            for (CdromConfig &cdrom : config.cdroms) {
                cdrom.bootIndex.reset();
            }
            config.nics.removeAt(2);
            QVERIFY(add(NicModel::VirtioNet));
            QCOMPARE(Hardware::guestNicOrder(config), listed());
            QCOMPARE(config.nics.at(2), before.at(3));
            const Status valid = config.check();
            QVERIFY2(valid.has_value(), qPrintable(valid ? QString() : valid.error().fullText()));

            // NIC-11: the card takes everything along but its place.
            const NicConfig last = config.nics.constLast();
            const PciAddress first = config.nics.constFirst().pci;
            QVERIFY(Allocator::moveNic(config, last.id, 0).has_value());
            QCOMPARE(config.nics.constFirst().mac, last.mac);
            QCOMPARE(config.nics.constFirst().pci, first);
            QCOMPARE(Hardware::guestNicOrder(config), listed());
            QVERIFY(config.validate().isEmpty());
            QVERIFY(!Allocator::moveNic(config, last.id, config.nics.size()).has_value());
            QVERIFY(!Allocator::moveNic(config, u"net99"_s, 0).has_value());

            // Another model of the same kind of card keeps the place.
            const PciAddress third = config.nics.at(2).pci;
            QVERIFY(Allocator::changeNicModel(config, config.nics.at(2).id, NicModel::Vmxnet3).has_value());
            QCOMPARE(config.nics.at(2).pci, third);

            // NIC-12: a card of the other kind is on another bus on Q35.
            QVERIFY(Allocator::changeNicModel(config, config.nics.at(2).id, NicModel::E1000).has_value());
            QVERIFY(config.validate().isEmpty());
            QCOMPARE(Hardware::guestNicOrder(config).size(), config.nics.size());
            QCOMPARE(Hardware::guestNicOrder(config) == listed(), chipset == Chipset::I440fx && config.nics.at(2).pci == third);
        }
    }

    // HW-1: an emulated SCSI card comes with its first disk and goes with its last one.
    void scsiCards_data()
    {
        QTest::addColumn<DiskBus>("bus");
        QTest::addColumn<int>("units");
        QTest::newRow("lsi-sas") << DiskBus::LsiSas << 8;
        QTest::newRow("lsi53c895a") << DiskBus::Lsi53c895a << 7;
        QTest::newRow("megasas") << DiskBus::MegaSas << 32;
        QTest::newRow("pvscsi") << DiskBus::Pvscsi << 16;
    }

    void scsiCards()
    {
        QFETCH(DiskBus, bus);
        QFETCH(int, units);
        for (const Chipset chipset : {Chipset::Q35, Chipset::I440fx}) {
            VmConfig config = sampleConfig();
            if (chipset == Chipset::I440fx) {
                QVERIFY(Allocator::changeChipset(config, chipset, u"pc-i440fx-10.2"_s).has_value());
            }
            const DiskBus before = config.disks.at(0).bus;
            QVERIFY(Hardware::diskBuses(chipset).contains(bus));
            for (int i = 0; i < units; ++i) {
                DiskConfig disk;
                disk.id = Allocator::nextDiskId(config);
                disk.file = u"disks/"_s + disk.id + u".qcow2"_s;
                disk.bus = bus;
                QVERIFY(Allocator::placeDisk(config, disk).has_value());
                QCOMPARE(disk.unit, i);
                config.disks.append(disk);
            }
            QCOMPARE(config.scsiCards.size(), 1);
            QVERIFY(config.scsiCards.at(0).model == bus);
            const QList<ConfigIssue> issues = config.validate();
            QVERIFY2(issues.isEmpty(), qPrintable(issues.isEmpty() ? QString() : issues.first().path + u' ' + issues.first().message));
            const Result<VmConfig> read = VmConfig::fromJson(config.toJson());
            QVERIFY(read.has_value());
            QVERIFY(*read == config);
            DiskConfig extra;
            extra.bus = bus;
            QVERIFY(!Allocator::placeDisk(config, extra).has_value());

            while (config.disks.size() > 2) {
                config.disks.removeLast();
            }
            QVERIFY(Allocator::changeDiskBus(config, config.disks.at(1).id, before).has_value());
            QVERIFY(config.scsiCards.isEmpty());
            QVERIFY(config.validate().isEmpty());
        }
    }

    // HW-1: a VM can have every kind of card at once.
    void differentScsiCards()
    {
        VmConfig config = sampleConfig();
        for (const DiskBus bus : {DiskBus::LsiSas, DiskBus::Lsi53c895a, DiskBus::MegaSas, DiskBus::Pvscsi, DiskBus::VirtioScsi}) {
            DiskConfig disk;
            disk.id = Allocator::nextDiskId(config);
            disk.file = u"disks/"_s + disk.id + u".qcow2"_s;
            disk.bus = bus;
            QVERIFY(Allocator::placeDisk(config, disk).has_value());
            QCOMPARE(disk.unit, 0);
            config.disks.append(disk);
        }
        QCOMPARE(config.scsiCards.size(), 4);
        QVERIFY(config.scsiController.has_value());
        QVERIFY(config.validate().isEmpty());
        // Another chipset has other places for the cards.
        QVERIFY(Allocator::changeChipset(config, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
        QCOMPARE(config.scsiCards.size(), 4);
        QVERIFY(config.validate().isEmpty());

        VmConfig broken = config;
        broken.scsiCards.removeFirst();
        QVERIFY(!broken.validate().isEmpty());
        broken = config;
        broken.scsiCards[1].model = broken.scsiCards.at(0).model;
        QVERIFY(!broken.validate().isEmpty());
        broken = config;
        broken.scsiCards[0].model = DiskBus::Sata;
        QVERIFY(!broken.validate().isEmpty());
    }

    // HW-1: which disks the firmware can start from.
    void startNotes()
    {
        QVERIFY(Hardware::startNote(DiskBus::MegaSas, Firmware::Bios).isEmpty());
        QVERIFY(Hardware::startNote(DiskBus::VirtioScsi, Firmware::Uefi).isEmpty());
        QVERIFY(Hardware::startNote(DiskBus::MegaSas, Firmware::Uefi).contains(u"UEFI"_s));
        QVERIFY(!Hardware::startNote(DiskBus::LsiSas, Firmware::Bios).isEmpty());
        VmConfig config = sampleConfig();
        QVERIFY(Hardware::startNote(config).isEmpty());
        QVERIFY(Allocator::changeDiskBus(config, u"disk0"_s, DiskBus::LsiSas).has_value());
        config.disks[0].bootIndex = 1;
        QVERIFY(!Hardware::startNote(config).isEmpty());
        config.disks[0].bootIndex.reset();
        QVERIFY(Hardware::startNote(config).isEmpty());
    }

    // HW-5: what the other chipset lacks becomes what resembles it most, and back is possible.
    void chipsetChange()
    {
        VmConfig config = sampleConfig();
        QVERIFY(Allocator::changeDiskBus(config, u"disk0"_s, DiskBus::Nvme).has_value());
        QVERIFY(Allocator::changeNicModel(config, u"net0"_s, NicModel::E1000e).has_value());
        const NicConfig before = config.nics.at(0);
        QVERIFY(Allocator::changeChipset(config, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
        QVERIFY(config.disks.at(0).bus == DiskBus::Ide);
        QVERIFY(config.nics.at(0).model == NicModel::E1000);
        QCOMPARE(config.nics.at(0).mac, before.mac);
        QCOMPARE(config.nics.at(0).forwards, before.forwards);
        QCOMPARE(*config.disks.at(0).bootIndex, 1);
        config.floppies.append(*Allocator::newFloppy(config));
        const VmConfig withFloppy = config;
        QVERIFY(!Allocator::changeChipset(config, Chipset::Q35, u"pc-q35-10.2"_s).has_value());
        QCOMPARE(config, withFloppy);
        config.floppies.clear();
        QVERIFY(Allocator::changeChipset(config, Chipset::Q35, u"pc-q35-10.2"_s).has_value());
        QVERIFY(config.disks.at(0).bus == DiskBus::Sata);
        QCOMPARE(config.machine.pciPorts.size(), 8);
        config.tpm.enabled = true;
        QVERIFY(!Allocator::changeChipset(config, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
    }

    // Stored addresses never move when other devices come and go.
    void existingAddressesAreStable()
    {
        VmConfig config = sampleConfig();
        const PciAddress nicBefore = config.nics.at(0).pci;
        config.disks.clear();
        DiskConfig disk;
        disk.id = Allocator::nextDiskId(config);
        disk.file = u"disks/new.qcow2"_s;
        disk.pci = *Allocator::freePortAddress(config);
        config.disks.append(disk);
        QCOMPARE(config.nics.at(0).pci, nicBefore);
    }

    void portLimit()
    {
        VmConfig config = sampleConfig();
        Status added;
        int groups = 1;
        while ((added = Allocator::addPortGroup(config)).has_value()) {
            ++groups;
            QVERIFY(groups <= 100);
        }
        // Slots 2 to 25 hold 24 groups.
        QCOMPARE(groups, 24);
        QCOMPARE(config.machine.pciPorts.size(), 192);
        QVERIFY(config.validate().isEmpty());
    }

    // CFG-23.
    void bootOrder()
    {
        VmConfig config = sampleConfig();
        config.cdroms.append(*Allocator::newCdrom(config));
        QCOMPARE(Allocator::bootOrder(config), QStringList{u"disk0"_s});
        QVERIFY(Allocator::setBootOrder(config, {u"cd0"_s, u"disk0"_s}).has_value());
        QCOMPARE(Allocator::bootOrder(config), (QStringList{u"cd0"_s, u"disk0"_s}));
        QVERIFY(config.validate().isEmpty());
        QVERIFY(!Allocator::setBootOrder(config, {u"cd0"_s, u"cd0"_s}).has_value());
        QVERIFY(!Allocator::setBootOrder(config, {u"net0"_s}).has_value());
        // A refused order changes nothing.
        QCOMPARE(Allocator::bootOrder(config), (QStringList{u"cd0"_s, u"disk0"_s}));
        QVERIFY(Allocator::setBootOrder(config, {}).has_value());
        QVERIFY(Allocator::bootOrder(config).isEmpty());
    }

    void identifiers()
    {
        VmConfig config = sampleConfig();
        QCOMPARE(Allocator::nextDiskId(config), u"disk1"_s);
        QCOMPARE(Allocator::nextNicId(config), u"net1"_s);
        config.disks.clear();
        QCOMPARE(Allocator::nextDiskId(config), u"disk0"_s);
    }

    // CFG-14.
    void macAddresses()
    {
        static const QRegularExpression expression(u"^52:54:00(:[0-9a-f]{2}){3}$"_s);
        QSet<QString> seen;
        for (int i = 0; i < 2000; ++i) {
            const QString mac = Allocator::generateMac(seen);
            QVERIFY2(expression.match(mac).hasMatch(), qPrintable(mac));
            QVERIFY(!seen.contains(mac));
            seen.insert(mac);
        }
    }
};

QTEST_GUILESS_MAIN(AllocatorTest)

#include "allocatortest.moc"
