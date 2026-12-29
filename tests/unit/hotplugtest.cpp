// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/hotplug.h"
#include "config/allocator.h"
#include "qemu/plugcommands.h"
#include "testsupport.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>

using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;
using namespace Qt::StringLiterals;

using Kind = Hotplug::Step::Kind;

class HotplugTest : public QObject
{
    Q_OBJECT

private:
    static QJsonObject json(const char *text)
    {
        return QJsonDocument::fromJson(text).object();
    }

    static DiskConfig addDisk(VmConfig &config, DiskBus bus)
    {
        DiskConfig disk;
        disk.id = Allocator::nextDiskId(config);
        disk.bus = bus;
        disk.file = u"disks/"_s + disk.id + u".qcow2"_s;
        (void)Allocator::placeDisk(config, disk);
        config.disks.append(disk);
        return disk;
    }

    static NicConfig addNic(VmConfig &config, NicModel model)
    {
        NicConfig nic;
        nic.id = Allocator::nextNicId(config);
        nic.model = model;
        nic.mac = u"52:54:00:00:00:%1"_s.arg(config.nics.size(), 2, 10, u'0');
        (void)Allocator::placeNic(config, nic);
        config.nics.append(nic);
        return nic;
    }

    static QList<Kind> kinds(const Hotplug::Plan &plan)
    {
        QList<Kind> list;
        for (const Hotplug::Step &step : plan.steps) {
            list.append(step.kind);
        }
        return list;
    }

private Q_SLOTS:
    // USB-10: a stick comes and goes in any VM that has a USB controller.
    void usbSticks()
    {
        VmConfig before = sampleConfig();
        VmConfig after = before;
        addDisk(after, DiskBus::Usb);
        QCOMPARE(Hotplug::plan({before, {}, false}, after).waiting.size(), 1);
        before.input.tablet = true;
        after.input.tablet = true;
        Hotplug::Plan plan = Hotplug::plan({before, {}, false}, after);
        QCOMPARE(kinds(plan), QList<Kind>{Kind::AddDisk});
        QVERIFY(plan.waiting.isEmpty());
        QCOMPARE(kinds(Hotplug::plan({after, {}, false}, before)), QList<Kind>{Kind::RemoveDisk});
        // The running controller has fewer ports than this one needs.
        after.input.usbPorts = 15;
        after.disks.last().unit = 5;
        QVERIFY(Hotplug::plan({before, {}, false}, after).steps.isEmpty());
        // A physical disk waits for the password of the next start.
        after = before;
        addDisk(after, DiskBus::VirtioBlk);
        after.disks.last().physical = PhysicalDiskIdentity{1, {}};
        plan = Hotplug::plan({before, {}, false}, after);
        QVERIFY(plan.steps.isEmpty() && plan.waiting.size() == 1);
    }

    // SHR-9.
    void sharedFolders()
    {
        VmConfig before = sampleConfig();
        VmConfig after = before;
        const auto share = [](const QString &name, ShareWay way = ShareWay::Virtiofs) {
            return SharedFolderConfig{{}, name, u"/srv/"_s + name, false, way, {}};
        };
        QVERIFY(Allocator::addSharedFolder(after, share(u"a"_s)).has_value());
        Hotplug::Plan plan = Hotplug::plan({before, {}, false}, after);
        QVERIFY(plan.steps.isEmpty());
        QCOMPARE(plan.waiting.size(), 1);
        // The last folder went away while it runs. The memory is still right for a new one.
        QCOMPARE(kinds(Hotplug::plan({before, {}, true}, after)), QList<Kind>{Kind::AddFolder});

        before = after;
        QVERIFY(Allocator::addSharedFolder(after, share(u"b"_s)).has_value());
        plan = Hotplug::plan({before, {}, true}, after);
        QCOMPARE(plan.steps, (QList<Hotplug::Step>{{Kind::AddFolder, u"share1"_s}}));
        QVERIFY(plan.waiting.isEmpty());
        plan = Hotplug::plan({after, {}, true}, before);
        QCOMPARE(plan.steps, (QList<Hotplug::Step>{{Kind::RemoveFolder, u"share1"_s}}));

        // Another setting is another device in the same place, also for the only folder.
        VmConfig changed = before;
        changed.sharedFolders[0].readOnly = true;
        plan = Hotplug::plan({before, {}, true}, changed);
        QCOMPARE(kinds(plan), (QList<Kind>{Kind::RemoveFolder, Kind::AddFolder}));

        QVERIFY(Allocator::addSharedFolder(after, share(u"c"_s, ShareWay::NineP)).has_value());
        plan = Hotplug::plan({before, {}, true}, after);
        QCOMPARE(kinds(plan), QList<Kind>{Kind::AddFolder});
        QCOMPARE(plan.waiting.size(), 1);
    }

    // PLUG-1: the same text gives the same device, with the types that QMP expects.
    void commands()
    {
        const Result<QList<PlugCommand>> commands = PlugCommands::fromArguments({
            u"-object"_s,
            u"iothread,id=disk1-thread"_s,
            u"-blockdev"_s,
            u"driver=file,filename=/vms/a,,b=c/1234,node-name=disk1-file,read-only=off,cache.direct=on,discard=unmap"_s,
            u"-netdev"_s,
            u"stream,id=net1,server=off,addr.type=unix,addr.path=/run/net1.sock,reconnect-ms=1000"_s,
            u"-device"_s,
            u"virtio-blk-pci,id=disk1-dev,drive=disk1,bus=rp3,addr=0x0.0x0,write-cache=off,bootindex=2"_s,
        });
        QVERIFY(commands.has_value());
        QCOMPARE(commands->size(), 4);
        QCOMPARE(commands->at(0).command, u"object-add"_s);
        QCOMPARE(commands->at(0).arguments, json(R"({"qom-type":"iothread","id":"disk1-thread"})"));
        QCOMPARE(commands->at(1).command, u"blockdev-add"_s);
        QCOMPARE(
            commands->at(1).arguments,
            json(R"({"driver":"file","filename":"/vms/a,b=c/1234","node-name":"disk1-file","read-only":false,"cache":{"direct":true},"discard":"unmap"})"));
        QCOMPARE(commands->at(2).command, u"netdev_add"_s);
        QCOMPARE(commands->at(2).arguments,
                 json(R"({"type":"stream","id":"net1","server":false,"addr":{"type":"unix","path":"/run/net1.sock"},"reconnect-ms":1000})"));
        QCOMPARE(commands->at(3).command, u"device_add"_s);
        QCOMPARE(commands->at(3).arguments,
                 json(R"({"driver":"virtio-blk-pci","id":"disk1-dev","drive":"disk1","bus":"rp3","addr":"0x0.0x0","write-cache":"off","bootindex":2})"));
        QVERIFY(!PlugCommands::fromArguments({u"-machine"_s, u"q35"_s}).has_value());
        QVERIFY(!PlugCommands::fromArguments({u"-device"_s}).has_value());
        QVERIFY(!PlugCommands::fromArguments({u"-device"_s, u"a,b"_s}).has_value());
        // STO-10: a group of limits is written as JSON.
        const Result<QList<PlugCommand>> group =
            PlugCommands::fromArguments({u"-object"_s, uR"({"qom-type":"throttle-group","id":"a","limits":{"bps-total":1048576}})"_s});
        QVERIFY(group.has_value());
        QCOMPARE(group->at(0).command, u"object-add"_s);
        QCOMPARE(group->at(0).arguments, json(R"({"qom-type":"throttle-group","id":"a","limits":{"bps-total":1048576}})"));
        QVERIFY(!PlugCommands::fromArguments({u"-object"_s, u"{\"qom-type\":"_s}).has_value());
        QVERIFY(!PlugCommands::fromArguments({u"-object"_s, u"{}"_s}).has_value());
        // A name that looks like a number stays a name.
        QCOMPARE(PlugCommands::parseOption(u"file,filename=1234"_s, u"driver"_s)->value("filename"_L1).toString(), u"1234"_s);
    }

    void nothingToDo()
    {
        const RunningConfig running{sampleConfig(), {}};
        const Hotplug::Plan plan = Hotplug::plan(running, running.config);
        QVERIFY(plan.steps.isEmpty() && plan.waiting.isEmpty());
    }

    // PLUG-2.
    void disks()
    {
        const RunningConfig running{sampleConfig(), {}};
        VmConfig wanted = running.config;
        addDisk(wanted, DiskBus::VirtioBlk);
        addDisk(wanted, DiskBus::VirtioScsi);
        addDisk(wanted, DiskBus::VirtioScsi);
        addDisk(wanted, DiskBus::Nvme);
        Hotplug::Plan plan = Hotplug::plan(running, wanted);
        QVERIFY2(plan.waiting.isEmpty(), qPrintable(plan.waiting.join(u'\n')));
        QCOMPARE(kinds(plan), (QList{Kind::AddDisk, Kind::AddController, Kind::AddDisk, Kind::AddDisk, Kind::AddDisk}));

        // And back again. The controller stays, and is used again.
        plan = Hotplug::plan(RunningConfig{wanted, {}, false}, running.config);
        QVERIFY(plan.waiting.isEmpty());
        QCOMPARE(kinds(plan), (QList{Kind::RemoveDisk, Kind::RemoveDisk, Kind::RemoveDisk, Kind::RemoveDisk}));
        RunningConfig empty = running;
        empty.config.scsiController = wanted.scsiController;
        wanted = running.config;
        addDisk(wanted, DiskBus::VirtioScsi);
        wanted.scsiController = empty.config.scsiController;
        plan = Hotplug::plan(empty, wanted);
        QVERIFY(plan.waiting.isEmpty());
        QCOMPARE(kinds(plan), QList{Kind::AddDisk});

        wanted = running.config;
        addDisk(wanted, DiskBus::Sata);
        plan = Hotplug::plan(running, wanted);
        QVERIFY(plan.steps.isEmpty());
        QCOMPARE(plan.waiting.size(), 1);

        // The guest runs from this one.
        wanted = running.config;
        wanted.disks.clear();
        plan = Hotplug::plan(running, wanted);
        QVERIFY(plan.steps.isEmpty());
        QCOMPARE(plan.waiting.size(), 1);

        // Another option of a disk that is in use waits; another place in the boot order does not.
        wanted = running.config;
        wanted.disks[0].cache = DiskCache::Unsafe;
        QCOMPARE(Hotplug::plan(running, wanted).waiting.size(), 1);
        wanted = running.config;
        wanted.disks[0].bootIndex = 5;
        QVERIFY(Hotplug::plan(running, wanted).waiting.isEmpty());

        // STO-10: another speed limit counts at once, but not together with something that waits.
        for (const qint64 kib : {qint64{0}, qint64{4096}}) {
            RunningConfig limited = running;
            limited.config.disks[0].limits.totalKiB = kib;
            wanted = running.config;
            wanted.disks[0].limits.readOperations = 100;
            plan = Hotplug::plan(limited, wanted);
            QVERIFY(plan.waiting.isEmpty());
            QCOMPARE(kinds(plan), QList{Kind::SetLimits});
            wanted.disks[0].discard = !wanted.disks[0].discard;
            plan = Hotplug::plan(limited, wanted);
            QVERIFY(plan.steps.isEmpty());
            QCOMPARE(plan.waiting.size(), 1);
        }
    }

    void placesOfTheRunningVm()
    {
        // The port of the new disk does not exist in the running VM.
        RunningConfig running{sampleConfig(), {}};
        VmConfig wanted = running.config;
        while (wanted.machine.pciPorts.size() == running.config.machine.pciPorts.size()) {
            addDisk(wanted, DiskBus::VirtioBlk);
        }
        const Hotplug::Plan plan = Hotplug::plan(running, wanted);
        QCOMPARE(plan.waiting.size(), 1);
        QCOMPARE(plan.steps.size(), wanted.disks.size() - 2);

        // Something that is only going away at the next start still has its place.
        VmConfig present = sampleConfig();
        QVERIFY(Allocator::setBalloon(present, true).has_value());
        wanted = present;
        QVERIFY(Allocator::setBalloon(wanted, false).has_value());
        addDisk(wanted, DiskBus::VirtioBlk);
        QCOMPARE(Hotplug::plan(RunningConfig{present, {}, false}, wanted).waiting.size(), 1);
    }

    // PLUG-3, PLUG-4.
    void networkCards()
    {
        const RunningConfig running{sampleConfig(), {}};
        VmConfig wanted = running.config;
        addNic(wanted, NicModel::VirtioNet);
        addNic(wanted, NicModel::E1000);
        Hotplug::Plan plan = Hotplug::plan(running, wanted);
        QCOMPARE(kinds(plan), (QList{Kind::AddNic}));
        QCOMPARE(plan.waiting.size(), 1);

        wanted = running.config;
        wanted.nics[0].backend = NicBackend::Internal;
        wanted.nics[0].forwards.clear();
        wanted.nics[0].network = u"lab"_s;
        plan = Hotplug::plan(running, wanted);
        QVERIFY(plan.waiting.isEmpty());
        QCOMPARE(kinds(plan), (QList{Kind::RemoveNic, Kind::AddNic}));

        wanted = running.config;
        wanted.nics[0].cable = false;
        plan = Hotplug::plan(running, wanted);
        QCOMPARE(kinds(plan), (QList{Kind::SetCable}));

        QVERIFY(Allocator::changeNicModel(wanted, u"net0"_s, NicModel::E1000e).has_value());
        plan = Hotplug::plan(running, wanted);
        QVERIFY(plan.steps.isEmpty());
        QCOMPARE(plan.waiting.size(), 1);

        VmConfig old = running.config;
        QVERIFY(Allocator::changeChipset(old, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
        wanted = old;
        addNic(wanted, NicModel::E1000);
        QCOMPARE(kinds(Hotplug::plan(RunningConfig{old, {}, false}, wanted)), (QList{Kind::AddNic}));
        QCOMPARE(Hotplug::plan(running, wanted).waiting.size(), 1);
    }

    // PLUG-7, PLUG-8.
    void processorsAndMemory()
    {
        RunningConfig running{sampleConfig(), {}};
        VmConfig wanted = running.config;
        wanted.cpu.inUse = 1;
        QCOMPARE(Hotplug::plan(running, wanted).waiting.size(), 1);
        running.config.cpu.inUse = 2;
        QCOMPARE(kinds(Hotplug::plan(running, wanted)), (QList{Kind::SetProcessors}));

        wanted = running.config;
        wanted.memory.sizeMiB += 1024;
        QCOMPARE(Hotplug::plan(running, wanted).waiting.size(), 1);
        running.config.memory.maximumMiB = 4096;
        wanted.memory.maximumMiB = 4096;
        QCOMPARE(kinds(Hotplug::plan(running, wanted)), (QList{Kind::AddMemory}));
        for (const qint64 size : {1024, 2100, 8192}) {
            wanted.memory.sizeMiB = size;
            const Hotplug::Plan plan = Hotplug::plan(running, wanted);
            QVERIFY(plan.steps.isEmpty());
            QCOMPARE(plan.waiting.size(), 1);
        }

        running.config.cpu.numa = true;
        running.config.cpu.sockets = 2;
        running.modules = {MemoryModule{u"dimm0"_s, 128, 0}};
        QCOMPARE(Hotplug::modulesFor(running, 2048 + 512), (QList{MemoryModule{u"dimm1"_s, 256, 0}, MemoryModule{u"dimm2"_s, 256, 1}}));
        QCOMPARE(Hotplug::modulesFor(running, 2048 + 384), (QList{MemoryModule{u"dimm1"_s, 384, 0}}));
    }

    // PLUG-10.
    void runningConfiguration()
    {
        QTemporaryDir temp;
        RunningConfig running{sampleConfig(), {MemoryModule{u"dimm0"_s, 512, 0}}};
        running.config.memory.maximumMiB = 4096;
        QVERIFY(running.save(temp.path()).has_value());
        const Result<RunningConfig> loaded = RunningConfig::load(temp.path());
        QVERIFY2(loaded.has_value(), qPrintable(loaded ? QString() : loaded.error().fullText()));
        QCOMPARE(*loaded, running);

        const QJsonObject good = QJsonDocument::fromJson(running.toJson()).object();
        QVERIFY(!RunningConfig::fromJson("[]").has_value());
        QVERIFY(!RunningConfig::fromJson(toBytes(withValue(good, u"modules.0.id"_s, u"a,b"_s))).has_value());
        QVERIFY(!RunningConfig::fromJson(toBytes(withValue(good, u"modules.0.sizeMiB"_s, 2048))).has_value());
        QVERIFY(!RunningConfig::fromJson(toBytes(withValue(good, u"modules.0.node"_s, 9))).has_value());
        QVERIFY(!RunningConfig::fromJson(toBytes(withValue(good, u"config.name"_s, u"../x"_s))).has_value());
        QVERIFY(!RunningConfig::fromJson(toBytes(withValue(good, u"more"_s, 1))).has_value());
    }

    /// The command line of a VM with modules has the memory of before, and the modules.
    void modulesOnTheCommandLine()
    {
        VmConfig config = sampleConfig();
        config.memory.sizeMiB = 3072;
        config.memory.maximumMiB = 4096;
        GenContext context;
        context.modules = {MemoryModule{u"dimm0"_s, 1024, 0}};
        const QStringList arguments = CommandLine::qemuArguments(config, context);
        QCOMPARE(arguments.at(arguments.indexOf(u"-m"_s) + 1), u"2048M,slots=32,maxmem=4096M"_s);
        QVERIFY(arguments.contains(u"memory-backend-ram,id=dimm0-memory,size=1073741824"_s));
        QVERIFY(arguments.contains(u"pc-dimm,id=dimm0,memdev=dimm0-memory,node=0"_s));
        context.modules.clear();
        const QStringList next = CommandLine::qemuArguments(config, context);
        QCOMPARE(next.at(next.indexOf(u"-m"_s) + 1), u"3072M,slots=32,maxmem=4096M"_s);
    }
};

QTEST_GUILESS_MAIN(HotplugTest)

#include "hotplugtest.moc"
