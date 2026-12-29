// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "profile/profile.h"
#include "profile/appliances.h"

#include "config/allocator.h"
#include "testsupport.h"

#include <QBuffer>
#include <QTest>

using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;
using namespace Qt::StringLiterals;

class ProfileTest : public QObject
{
    Q_OBJECT

private:
    static constexpr qint64 GiB = 1024LL * 1024 * 1024;

    static OsEntry windows(const QString &id)
    {
        OsEntry os;
        os.id = id;
        os.name = id;
        os.family = OsFamily::Windows;
        return os;
    }

private Q_SLOTS:
    // PRO-1: one row for each line of the table in the specification.
    void table_data()
    {
        QTest::addColumn<QStringList>("systems");
        QTest::addColumn<bool>("driversCd");
        QTest::addColumn<QString>("expected");
        QTest::addColumn<qint64>("memoryMiB");
        QTest::addColumn<qint64>("diskGiB");
        const auto row = [](const char *name, const QStringList &systems, bool driversCd, const QString &expected, qint64 memory, qint64 disk) {
            QTest::newRow(name) << systems << driversCd << expected << memory << disk;
        };
        const QStringList newest{u"win11"_s, u"win2k25"_s, u"win12"_s, u"win2k28"_s};
        const QStringList ten{u"win10"_s, u"win2k16"_s, u"win2k19"_s, u"win2k22"_s, u"windows"_s};
        row("11", newest, false, u"q35 uefi+sb+tpm sata e1000 vga hda xhci host hv tablet agents"_s, 8192, 80);
        row("11 with drivers", newest, true, u"q35 uefi+sb+tpm virtio-scsi virtio-net vga hda xhci host hv tablet rng agents"_s, 8192, 80);
        row("10", ten, false, u"q35 uefi+sb sata e1000 vga hda xhci host hv tablet agents"_s, 4096, 50);
        row("10 with drivers", ten, true, u"q35 uefi+sb virtio-scsi virtio-net vga hda xhci host hv tablet rng agents"_s, 4096, 50);
        // Here the drivers CD does not decide: SATA and E1000 stay the default (D37).
        const QStringList eight{u"win8"_s, u"win8.1"_s, u"win2k12"_s, u"win2k12r2"_s};
        row("8", eight, false, u"q35 uefi+sb sata e1000 vga hda xhci host hv tablet agents"_s, 2048, 40);
        row("8 with drivers", eight, true, u"q35 uefi+sb sata e1000 vga hda xhci host hv tablet agents"_s, 2048, 40);
        row("vista", {u"winvista"_s, u"win2k8"_s}, false, u"q35 bios sata e1000 vga hda ehci host hv tablet"_s, 2048, 40);
        row("7", {u"win7"_s, u"win2k8r2"_s}, false, u"q35 bios sata e1000 vga hda ehci host hv tablet agents"_s, 2048, 40);
        row("xp", {u"winxp"_s, u"win2k3"_s, u"win2k3r2"_s}, false, u"i440fx bios ide rtl8139 vga ac97 uhci host tablet"_s, 512, 10);
        row("2000", {u"win2k"_s}, false, u"i440fx bios ide rtl8139 cirrus ac97 uhci host tablet"_s, 512, 10);
        row("98", {u"win98"_s}, false, u"i440fx bios ide pcnet cirrus sb16 uhci pentium tablet floppy floppy-first"_s, 128, 2);
        row("me", {u"winme"_s}, false, u"i440fx bios ide pcnet cirrus ac97 uhci pentium tablet floppy floppy-first"_s, 128, 2);
        row("95", {u"win95"_s}, false, u"i440fx bios ide pcnet cirrus sb16 uhci pentium floppy floppy-first"_s, 128, 2);
        row("nt", {u"winnt4.0"_s, u"winnt3.51"_s}, false, u"i440fx bios ide pcnet cirrus sb16 uhci pentium floppy"_s, 128, 2);
        row("dos",
            {u"msdos6.22"_s, u"freedos1.3"_s, u"win1.0"_s, u"win2.1"_s, u"win3.1"_s},
            false,
            u"i440fx bios ide pcnet cirrus sb16 uhci pentium floppy floppy-first"_s,
            32,
            1);
    }

    void table()
    {
        QFETCH(QStringList, systems);
        QFETCH(bool, driversCd);
        QFETCH(QString, expected);
        QFETCH(qint64, memoryMiB);
        QFETCH(qint64, diskGiB);
        for (const QString &id : std::as_const(systems)) {
            const OsEntry os = windows(id);
            const HardwareProfile hardware = Profiles::hardware(os, driversCd);
            QString firmware = toString(hardware.firmware);
            firmware += hardware.secureBoot ? u"+sb"_s : QString();
            firmware += hardware.tpm ? u"+tpm"_s : QString();
            QStringList words{toString(hardware.chipset),
                              firmware,
                              toString(hardware.disk),
                              toString(hardware.nic),
                              toString(hardware.video),
                              toString(hardware.sound),
                              toString(hardware.usbController),
                              toString(hardware.cpu)};
            const QList<std::pair<bool, QString>> flags{{hardware.hyperv, u"hv"_s},
                                                        {hardware.tablet, u"tablet"_s},
                                                        {hardware.rng, u"rng"_s},
                                                        {hardware.agents, u"agents"_s},
                                                        {hardware.floppies == 1, u"floppy"_s},
                                                        {hardware.removableFirst, u"floppy-first"_s}};
            for (const auto &[isSet, word] : flags) {
                if (isSet) {
                    words.append(word);
                }
            }
            QCOMPARE(words.join(u' '), expected);
            QVERIFY(hardware.clock == ClockBase::LocalTime);
            // ADV-10: Windows 8 and Server 2012 are the first that look at it.
            static const QRegularExpression without(u"^(win(vista|7|xp|me|nt.*|2k|2k3|2k8|2k8r2|2k3r2|95|98|[123]\\..*)|msdos.*|freedos.*)$"_s);
            QCOMPARE(hardware.generationId, !without.match(id).hasMatch());
            // SND-2: always off until the owner of the VM switches it on.
            QVERIFY(hardware.soundOutput == SoundOutput::Off);
            const ResourceDefaults resources = Profiles::resources(os, 65536, 16);
            QCOMPARE(resources.memoryMiB, memoryMiB);
            QCOMPARE(resources.diskBytes, diskGiB * GiB);
        }
    }

    // PRO-6: the UEFI firmware is a 64-bit one.
    void windowsOf32Bits()
    {
        for (const QString &id : {u"win8"_s, u"win8.1"_s, u"win10"_s}) {
            OsEntry os;
            os.id = id;
            os.family = OsFamily::Windows;
            HardwareProfile expected = Profiles::hardware(os, true);
            QVERIFY(expected.firmware == Firmware::Uefi && expected.secureBoot);
            expected.firmware = Firmware::Bios;
            expected.secureBoot = false;
            os.image32Bit = true;
            QVERIFY(Profiles::hardware(os, true) == expected);
            const QList<Profiles::DriverNote> notes = Profiles::driverNotes(os, DiskBus::VirtioScsi, NicModel::E1000, true);
            QCOMPARE(notes.size(), 1);
            QVERIFY2(notes.at(0).text.contains(u"\\x86 "_s), qPrintable(notes.at(0).text));
        }
    }

    void freeSystems()
    {
        OsEntry modern;
        modern.id = u"debian13"_s;
        modern.family = OsFamily::Linux;
        modern.virtioDisk = true;
        modern.virtioVideo = true;
        HardwareProfile hardware = Profiles::hardware(modern);
        QVERIFY(hardware.chipset == Chipset::Q35 && hardware.firmware == Firmware::Bios);
        QVERIFY(hardware.disk == DiskBus::VirtioBlk && hardware.nic == NicModel::VirtioNet);
        QVERIFY(hardware.video == VideoModel::Virtio && hardware.sound == SoundModel::Hda);
        QVERIFY(hardware.clock == ClockBase::Utc && !hardware.hyperv && hardware.rng && hardware.agents);

        modern.virtioDisk = false;
        hardware = Profiles::hardware(modern);
        QVERIFY(hardware.chipset == Chipset::I440fx && hardware.disk == DiskBus::Ide && hardware.nic == NicModel::E1000);
        QVERIFY(hardware.video == VideoModel::Vga && hardware.sound == SoundModel::Ac97 && !hardware.rng && !hardware.agents);
    }

    // PRO-2: a recommendation of the database can only raise the table; a minimum counts not at all.
    void recommendedSizes()
    {
        OsEntry os = windows(u"win2k25"_s);
        os.memoryMiB = 4096;
        os.diskBytes = 200 * GiB;
        QCOMPARE(Profiles::resources(os, 65536, 16), (ResourceDefaults{8192, 2, 80 * GiB}));
        os.memoryIsRecommended = true;
        os.diskIsRecommended = true;
        QCOMPARE(Profiles::resources(os, 65536, 16), (ResourceDefaults{8192, 2, 200 * GiB}));
        // OS-3: never more than half of this computer.
        QCOMPARE(Profiles::resources(os, 8192, 16).memoryMiB, 4096);
    }

    // Every profile makes a VM that is valid, on both chipsets (HW-5).
    void everyProfileIsPossible()
    {
        QList<OsEntry> systems = OsList::all();
        for (const QString &id : {u"win12"_s, u"winnt3.1"_s}) {
            systems.append(windows(id));
        }
        for (const OsEntry &os : std::as_const(systems)) {
            for (const bool driversCd : {false, true}) {
                HardwareProfile hardware = Profiles::hardware(os, driversCd);
                const Chipset own = hardware.chipset;
                for (const Chipset chipset : {own, Chipset::I440fx, Chipset::Q35}) {
                    Hardware::fitTo(hardware, chipset);
                    NewVmOptions options;
                    options.name = u"profile"_s;
                    options.os = os.id;
                    options.machineVersion = chipset == Chipset::Q35 ? u"pc-q35-10.2"_s : u"pc-i440fx-10.2"_s;
                    options.hardware = hardware;
                    const Result<VmConfig> config = makeNewVm(options, QUuid::createUuid(), QDateTime::currentDateTimeUtc());
                    QVERIFY2(config.has_value(), qPrintable(os.id + u": "_s + (config ? QString() : config.error().fullText())));
                    QVERIFY(Hardware::diskBuses(chipset).contains(hardware.disk));
                    QVERIFY(Hardware::nicModels(chipset).contains(hardware.nic));
                }
            }
        }
    }

    // SET-7.
    void appliances()
    {
        for (const Appliance &appliance : Appliances::all()) {
            const std::optional<OsEntry> os = OsList::find(appliance.os.id);
            QVERIFY2(os.has_value(), qPrintable(appliance.os.id));
            const HardwareProfile hardware = Profiles::hardware(*os, false);
            QVERIFY(hardware.nic == NicModel::VirtioNet);
            QVERIFY(hardware.sound == SoundModel::None && !hardware.secureBoot && !hardware.tpm);
            QCOMPARE(hardware.agents, appliance.isCloudImage);
            QVERIFY(appliance.nics >= 2);
            const ResourceDefaults resources = Profiles::resources(*os);
            QCOMPARE(resources.memoryMiB, appliance.os.memoryMiB);
            QCOMPARE(resources.cpus, appliance.os.cpus);
            const QList<Profiles::DriverNote> notes = Profiles::driverNotes(*os, hardware.disk, hardware.nic, false);
            QCOMPARE(notes.size(), 1);
            QVERIFY(!notes.constFirst().text.isEmpty());
        }
        QVERIFY(Appliances::find(u"debian13"_s) == nullptr);

        // By the name of the disc.
        const auto labelled = [](const QByteArray &label) {
            QByteArray volume(17 * 2048, '\0');
            volume.replace(16 * 2048, 6, QByteArray("\1CD001", 6));
            volume.replace((16 * 2048) + 40, 32, label.leftJustified(32, ' '));
            QBuffer buffer(&volume);
            return buffer.open(QIODevice::ReadOnly) ? Appliances::detect(&buffer) : QString();
        };
        QCOMPARE(labelled("OPNSENSE_INSTALL"), u"opnsense"_s);
        QCOMPARE(labelled("VyOS"), u"vyos"_s);
        QCOMPARE(labelled("Debian 13"), QString());
        QCOMPARE(Appliances::detect(u"/nonexistent"_s), QString());
    }

    // APL-2: what FortiOS reads at its first start.
    void fortiGateDisc()
    {
        const QByteArray config = "config system global\n    set hostname \"lab\"\nend\n";
        const QByteArray licence = "-----BEGIN FGT VM LICENSE-----\nAAAA\n-----END FGT VM LICENSE-----\n";
        const Result<QByteArray> disc = FortiGateStart{.config = config, .licence = licence}.disc();
        QVERIFY2(disc.has_value(), qPrintable(disc ? QString() : disc.error().fullText()));
        QVERIFY(disc->contains("config-2") && disc->contains(config) && disc->contains(licence));
        QVERIFY((FortiGateStart{.config = config, .licence = {}}.disc().has_value()));
        QVERIFY((FortiGateStart{.config = {}, .licence = licence}.disc().has_value()));
        QVERIFY(!FortiGateStart{}.disc().has_value());
        QVERIFY(!(FortiGateStart{.config = "hostname lab", .licence = {}}.disc().has_value()));
        QVERIFY(!(FortiGateStart{.config = config + '\0', .licence = {}}.disc().has_value()));
        QVERIFY(!(FortiGateStart{.config = config, .licence = "something else"}.disc().has_value()));
        QVERIFY(!(FortiGateStart{.config = config.repeated(200000), .licence = {}}.disc().has_value()));
    }

    void addedDevices()
    {
        VmConfig config = sampleConfig();
        QVERIFY(Profiles::diskBusFor(config) == DiskBus::VirtioBlk);
        QVERIFY(Allocator::changeDiskBus(config, u"disk0"_s, DiskBus::Nvme).has_value());
        QVERIFY(Profiles::diskBusFor(config) == DiskBus::Nvme);
        config.disks.clear();
        config.nics.clear();
        config.os.clear();
        QVERIFY(Profiles::diskBusFor(config) == DiskBus::VirtioBlk);
        QVERIFY(Profiles::nicModelFor(config) == NicModel::VirtioNet);
        if (OsList::hasDatabase()) {
            config.os = u"win10"_s;
            QVERIFY(Profiles::diskBusFor(config) == DiskBus::Sata);
            QVERIFY(Profiles::nicModelFor(config) == NicModel::E1000);
            QVERIFY(Allocator::changeChipset(config, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
            QVERIFY(Profiles::diskBusFor(config) == DiskBus::Ide);
        }
    }

    // WIZ-10: the names are those of the folders on the CD of the virtio-win project.
    void driverFolders()
    {
        QCOMPARE(Profiles::driverFolder(windows(u"win11"_s)), u"w11"_s);
        QCOMPARE(Profiles::driverFolder(windows(u"win2k25"_s)), u"2k25"_s);
        QCOMPARE(Profiles::driverFolder(windows(u"win2k8r2"_s)), u"2k8R2"_s);
        QCOMPARE(Profiles::driverFolder(windows(u"win2k12r2"_s)), u"2k12R2"_s);
        QCOMPARE(Profiles::driverFolder(windows(u"winvista"_s)), u"2k8"_s);
        QCOMPARE(Profiles::driverFolder(windows(u"win98"_s)), QString());
        QVERIFY(Profiles::driverSource(windows(u"win11"_s)) == Profiles::DriverSource::Cd);
        QVERIFY(Profiles::driverSource(windows(u"win7"_s)) == Profiles::DriverSource::CdByChoice);
        QVERIFY(Profiles::driverSource(windows(u"winxp"_s)) == Profiles::DriverSource::Floppy);
        QVERIFY(Profiles::driverSource(windows(u"win98"_s)) == Profiles::DriverSource::None);
        QVERIFY(Profiles::driverSource(windows(u"msdos6.22"_s)) == Profiles::DriverSource::None);
    }
};

QTEST_GUILESS_MAIN(ProfileTest)

#include "profiletest.moc"
