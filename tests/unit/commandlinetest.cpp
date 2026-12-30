// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "testsupport.h"

#include "config/allocator.h"
#include "lifecycle/capture.h"

#include "qemu/commandline.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;

// Golden tests (GEN-1, GEN-2).
//
// Every `<name>.json` in tests/golden is a configuration; `<name>.args` holds the QEMU
// arguments it must produce, one per line, and `<name>.helpers` the helper commands.
// These files are kept in all later versions: a change that alters the command line of
// an existing configuration alters the hardware of existing virtual machines, and must
// fail here.
//
// To record the files for a NEW configuration, run this test once with
// PVM_UPDATE_GOLDEN=1 and review the result. Existing files are never rewritten.
class CommandLineTest : public QObject
{
    Q_OBJECT

private:
    static GenContext context()
    {
        GenContext golden{u"/vms/golden"_s,
                          u"/run/user/1000/plasma-virtual-machines/golden"_s,
                          false,
                          true,
                          u"/usr/share/firmware/code.qcow2"_s,
                          DiskFormat::Qcow2};
        golden.renderNode = u"/dev/dri/renderD128"_s;
        return golden;
    }

    static CommandLine::HelperPrograms programs()
    {
        return {u"/usr/bin/passt"_s, u"/usr/bin/swtpm"_s, u"/usr/libexec/plasma-vm-launch"_s, u"/usr/libexec/virtiofsd"_s};
    }

    static QString helperText(const QList<HelperCommand> &helpers)
    {
        QString text;
        for (const HelperCommand &helper : helpers) {
            text += u"# "_s + helper.name + u" daemonizes="_s + (helper.daemonizes ? u"yes"_s : u"no"_s) + u" ready="_s + helper.readySocket + u" log="_s
                + helper.logFile + u'\n';
            text += helper.program + u'\n';
            for (const QString &argument : helper.arguments) {
                text += argument + u'\n';
            }
        }
        return text;
    }

    /// One of the configurations next to the golden command lines.
    static Result<VmConfig> goldenConfig(const QString &name)
    {
        const Result<QByteArray> json = readFileLimited(QStringLiteral(PVM_GOLDEN_DIR) + u'/' + name + u".json"_s, MaxConfigBytes);
        return json ? VmConfig::fromJson(*json) : fail(json.error());
    }

private Q_SLOTS:
    void golden_data()
    {
        QTest::addColumn<QString>("name");
        const QDir dir(QStringLiteral(PVM_GOLDEN_DIR));
        const QStringList files = dir.entryList({u"*.json"_s}, QDir::Files, QDir::Name);
        QVERIFY2(!files.isEmpty(), "no golden configurations found");
        for (const QString &file : files) {
            const QString name = file.chopped(5);
            QTest::newRow(qPrintable(name)) << name;
        }
    }

    // HW-22: hidden only where the caller says so, and never against the choice of the user.
    void withoutMbec()
    {
        const auto processor = [](const VmConfig &config, bool without) {
            GenContext context = CommandLineTest::context();
            context.withoutMbec = without;
            const QStringList arguments = CommandLine::qemuArguments(config, context);
            return arguments.at(arguments.indexOf(u"-cpu"_s) + 1);
        };
        VmConfig config = *goldenConfig(u"format3-windows11"_s);
        config.cpu.features.clear();
        const QString usual = processor(config, false);
        QVERIFY(!usual.contains(u"mbec"_s));
        QCOMPARE(processor(config, true), usual + u",vmx-mbec=off"_s);
        config.cpu.features = {{u"vmx-mbec"_s, true}};
        QCOMPARE(processor(config, true), usual + u",vmx-mbec=on"_s);
        config.cpu.features = {{u"vmx"_s, false}};
        QCOMPARE(processor(config, true), usual + u",vmx-mbec=off,vmx=off"_s);
    }

    // THR-1, THR-2: in a start that keeps nothing, everything of the VM is only read, and the guest sees the
    // same hardware.
    void throwaway_data()
    {
        golden_data();
    }

    void throwaway()
    {
        QFETCH(QString, name);
        const Result<VmConfig> config = goldenConfig(name);
        QVERIFY(config.has_value());
        GenContext context = CommandLineTest::context();
        const QStringList usual = CommandLine::qemuArguments(*config, context);
        context.throwaway = true;
        const QStringList layered = CommandLine::qemuArguments(*config, context);

        const auto of = [](const QStringList &arguments, const QString &option) {
            QStringList values;
            for (qsizetype i = 0; i + 1 < arguments.size(); ++i) {
                if (arguments.at(i) == option) {
                    values.append(arguments.at(i + 1));
                }
            }
            return values;
        };
        QCOMPARE(of(layered, u"-device"_s), of(usual, u"-device"_s));
        QCOMPARE(of(layered, u"-machine"_s), of(usual, u"-machine"_s));

        const QString folder = u"/vms/golden/.throwaway/"_s;
        for (const DiskConfig &disk : config->disks) {
            const QStringList nodes = of(layered, u"-blockdev"_s);
            const auto node = [&nodes](const QString &id) {
                const auto found = std::ranges::find_if(nodes, [&id](const QString &text) {
                    return text.endsWith(u"node-name="_s + id) || text.contains(u"node-name="_s + id + u',');
                });
                return found == nodes.end() ? QString() : *found;
            };
            const bool expected = !disk.physical && !disk.readOnly;
            QCOMPARE(CommandLine::hasThrowawayLayer(disk), expected);
            if (!expected) {
                QVERIFY(node(disk.id + u"-kept"_s).isEmpty());
                continue;
            }
            QVERIFY2(node(disk.id + u"-kept"_s).contains(u"read-only=on"_s), qPrintable(node(disk.id + u"-kept"_s)));
            QVERIFY(node(disk.id + u"-kept-file"_s).contains(u"read-only=on"_s));
            QVERIFY(node(disk.id).contains(u"backing="_s + disk.id + u"-kept"_s));
            QVERIFY(node(disk.id).contains(u"driver=qcow2"_s));
            QVERIFY(node(disk.id + u"-file"_s).contains(folder + disk.id + u".qcow2"_s));
            // What the guest writes over an encrypted disk is encrypted too.
            QCOMPARE(node(disk.id + u"-luks"_s).contains(u"driver=luks"_s), disk.encrypted);
            QCOMPARE(node(disk.id + u"-kept-luks"_s).contains(u"read-only=on"_s), disk.encrypted);
        }
        if (config->uefi) {
            const QStringList variables = of(layered, u"-blockdev"_s).filter(u"node-name=uefi-vars-file"_s);
            QCOMPARE(variables.size(), 1);
            QVERIFY(variables.constFirst().contains(folder + u"uefi-vars"_s));
        }
        const QString helpers = helperText(CommandLine::helperCommands(*config, context, programs()));
        QCOMPARE(helpers.contains(u"/.throwaway/tpm,mode=0600"_s), config->tpm.enabled);
    }

    // GL-2.
    void acceleration()
    {
        VmConfig config = sampleConfig();
        config.video = {.model = VideoModel::Virtio, .screens = 1, .acceleration = true, .renderCard = {}};
        GenContext with = context();
        with.dbusDisplay = true;
        const QStringList arguments = CommandLine::qemuArguments(config, with);
        QVERIFY(arguments.contains(u"dbus,p2p=yes,gl=on,rendernode=/dev/dri/renderD128"_s));
        with.renderNode.clear();
        QVERIFY(CommandLine::qemuArguments(config, with).contains(u"dbus,p2p=yes,gl=on"_s));
        // QEMU refuses these two together.
        QVERIFY(config.validate().isEmpty());
        config.spiceScreen = true;
        QVERIFY(!config.validate().isEmpty());
    }

    // SND-5, SND-7.
    void streamProperties()
    {
        VmConfig config = sampleConfig();
        GenContext with = context();
        with.pipewire = true;
        QVERIFY(CommandLine::streamProperties(config, with).isEmpty());
        config.name = u"a \"name\" {with} = signs"_s;
        config.sound = {SoundModel::Sb16, SoundOutput::PipeWire, false, std::nullopt};
        const QJsonObject properties = QJsonDocument::fromJson(CommandLine::streamProperties(config, with).toUtf8()).object();
        QCOMPARE(properties.value(u"media.name"_s).toString(), config.name);
        QCOMPARE(properties.value(u"node.name"_s).toString(), QString(u"plasma-vm."_s + Paths::uuidText(config.uuid)));
        config.sound.output = SoundOutput::Off;
        QVERIFY(CommandLine::streamProperties(config, with).isEmpty());
    }

    void golden()
    {
        QFETCH(QString, name);
        const QDir dir(QStringLiteral(PVM_GOLDEN_DIR));
        const Result<QByteArray> json = readFileLimited(dir.filePath(name + u".json"_s), MaxConfigBytes);
        QVERIFY(json.has_value());
        const Result<VmConfig> config = VmConfig::fromJson(*json);
        QVERIFY2(config.has_value(), qPrintable(config ? QString() : config.error().fullText()));

        QString arguments = CommandLine::qemuArguments(*config, context()).join(u'\n') + u'\n';
        if (*VmConfig::storedFormatVersion(*json) < 12) {
            // Until 0.9.0 cards shared the socket of their network or VLAN. The guest sees nothing of that.
            for (const NicConfig &nic : config->nics) {
                const QString network = CommandLine::networkSocket(context().runtimeDir, nic.network);
                const QString before = nic.port.vlan == 0 ? network : network.chopped(4) + u"v%1.sock"_s.arg(nic.port.vlan);
                arguments.replace(CommandLine::cardSocket(context().runtimeDir, config->uuid, nic), before);
            }
        }
        const QString helpers = helperText(CommandLine::helperCommands(*config, context(), programs()));

        const QString argsPath = dir.filePath(name + u".args"_s);
        const QString helpersPath = dir.filePath(name + u".helpers"_s);
        if (qEnvironmentVariableIsSet("PVM_UPDATE_GOLDEN") && !QFile::exists(argsPath)) {
            QVERIFY(writeFileAtomic(argsPath, arguments.toUtf8()).has_value());
            QVERIFY(writeFileAtomic(helpersPath, helpers.toUtf8()).has_value());
            QSKIP("recorded new golden files; review them and run again");
        }
        const Result<QByteArray> expectedArgs = readFileLimited(argsPath, MaxConfigBytes);
        QVERIFY2(expectedArgs.has_value(), "missing .args file; record it with PVM_UPDATE_GOLDEN=1 and review it");
        const Result<QByteArray> expectedHelpers = readFileLimited(helpersPath, MaxConfigBytes);
        QVERIFY2(expectedHelpers.has_value(), "missing .helpers file");
        QCOMPARE(arguments, QString::fromUtf8(*expectedArgs));
        QCOMPARE(helpers, QString::fromUtf8(*expectedHelpers));
    }

    // NET-28, NET-29.
    void captureState()
    {
        const QTemporaryDir folder;
        QVERIFY(Capture::all(folder.path()).isEmpty());
        const Capture::State state{u"net0"_s, u"/a folder/net0.pcap"_s, 5 * Capture::MinBytes, QDateTime::fromSecsSinceEpoch(1'700'000'000)};
        const Result<Capture::State> read = Capture::State::fromJson(state.toJson());
        QVERIFY(read && read->started == state.started && read->toJson() == state.toJson());
        QVERIFY(!Capture::State::fromJson("{}") && !Capture::State::fromJson("[]") && !Capture::State::fromJson(""));
        QVERIFY(writeFileAtomic(folder.filePath(u"capture-net0.json"_s), state.toJson()).has_value());
        // The name of the file and what is in it do not agree.
        QVERIFY(writeFileAtomic(folder.filePath(u"capture-net1.json"_s), state.toJson()).has_value());
        QCOMPARE(Capture::all(folder.path()).size(), 1);

        QVERIFY(Capture::reasonToEnd(0, Capture::MinBytes, Capture::MinFreeBytes).isEmpty());
        QVERIFY(!Capture::reasonToEnd(Capture::MinBytes, Capture::MinBytes, Capture::MinFreeBytes).isEmpty());
        QVERIFY(!Capture::reasonToEnd(0, Capture::MinBytes, Capture::MinFreeBytes - 1).isEmpty());
        QCOMPARE(QFileInfo(Capture::defaultFile(folder.path(), u"net3"_s)).path(), QString(folder.path() + u"/captures"_s));
    }

    // NET-30: without vhost-net the kernel does not move the traffic of the card.
    void vhostOfOneCard()
    {
        VmConfig config = *goldenConfig(u"format4-networks"_s);
        GenContext accelerated = context();
        accelerated.vhostNet = true;
        const auto count = [&config, &accelerated] {
            return std::ranges::count_if(CommandLine::bridgePorts(config, accelerated), [](const BridgePort &port) {
                return port.vhostFd >= 0;
            });
        };
        QCOMPARE(count(), 1);
        for (NicConfig &nic : config.nics) {
            nic.vhost = nic.backend != NicBackend::Bridge;
        }
        QCOMPARE(count(), 0);
        const Result<VmConfig> again = VmConfig::fromJson(config.toJson());
        QVERIFY(again && *again == config);
    }

    // NET-33, NET-34: the text that the switch reads, and the number by which a mirror port finds a card.
    void cardRequests()
    {
        const QUuid vm = QUuid::fromString(u"6a3f8f0e-2a7e-4f52-9a64-1f0c5c1f7f11"_s);
        const QString number = CommandLine::cardNumber(vm, u"net0"_s);
        QCOMPARE(number.size(), 12);
        QVERIFY(number.endsWith(u"001"_s) && CommandLine::cardNumber(vm, u"net999"_s).endsWith(u"3e8"_s));
        QCOMPARE(CommandLine::cardNumber(vm, u"net999"_s).first(9), number.first(9));
        QVERIFY(CommandLine::cardNumber(QUuid::createUuid(), u"net0"_s) != number);

        NicConfig nic;
        nic.id = u"net0"_s;
        nic.network = u"lab"_s;
        QCOMPARE(CommandLine::cardRequestFile(u"/run/pvm/vm"_s, vm, nic), QString(u"/run/pvm/networks/lab.c"_s + number));
        QCOMPARE(CommandLine::cardSocket(u"/run/pvm/vm"_s, vm, nic), QString(u"/run/pvm/networks/lab.c"_s + number + u".sock"_s));
        QVERIFY(QDir::match(CommandLine::cardRequestPattern(vm), u"lab.c"_s + number));
        QVERIFY(!QDir::match(CommandLine::cardRequestPattern(QUuid::createUuid()), u"lab.c"_s + number));

        NetworkPort port;
        QCOMPARE(CommandLine::cardRequest(port), "open\n");
        port.use = PortUse::Vlan;
        port.vlan = 30;
        port.toGuest = {20, 5, 15, 10000};
        QCOMPARE(CommandLine::cardRequest(port), "access 30\nto-guest 20 5 15 10000\n");
        port = {.use = PortUse::Trunk, .vlan = 5, .trunk = u"10,20-30"_s};
        QCOMPARE(CommandLine::cardRequest(port), "trunk 10,20-30 5\n");
        port = {.use = PortUse::Mirror, .mirror = {0, vm, u"net0"_s}};
        QCOMPARE(CommandLine::cardRequest(port), QByteArray("mirror-card " + number.toLatin1() + '\n'));
        port.mirror = {30, {}, {}};
        QCOMPARE(CommandLine::cardRequest(port), "mirror-vlan 30\n");
    }

    // NET-11: with vhost-net each card on a bridge has a second file, and the numbers do not collide.
    void bridgePortsHaveTheirOwnFiles()
    {
        const VmConfig config = *goldenConfig(u"format4-networks"_s);
        GenContext accelerated = context();
        QList<BridgePort> ports = CommandLine::bridgePorts(config, accelerated);
        QCOMPARE(ports.size(), 2);
        QCOMPARE(ports.at(0).bridge, u"br0"_s);
        QCOMPARE(ports.at(1).nicId, u"net3"_s);
        QVERIFY(ports.at(0).vhostFd < 0 && ports.at(1).vhostFd < 0);
        accelerated.vhostNet = true;
        ports = CommandLine::bridgePorts(config, accelerated);
        const QStringList arguments = CommandLine::qemuArguments(config, accelerated);
        QSet<int> numbers;
        for (const BridgePort &port : std::as_const(ports)) {
            numbers << port.tapFd;
            QString netdev = u"tap,id=%1,fd=%2"_s.arg(port.nicId).arg(port.tapFd);
            if (port.vhostFd >= 0) {
                numbers << port.vhostFd;
                netdev += u",vhost=on,vhostfd=%1"_s.arg(port.vhostFd);
            }
            QVERIFY2(arguments.contains(netdev), qPrintable(netdev));
        }
        QVERIFY(ports.at(0).vhostFd >= 0);
        QCOMPARE(numbers.size(), 2 + (ports.at(1).vhostFd >= 0 ? 2 : 1));
        // A VM that shares no bridge has none.
        QVERIFY(CommandLine::bridgePorts(sampleConfig(), accelerated).isEmpty());
    }

    // CFG-22: with the D-Bus display only the -display argument differs.
    void dbusDisplayChangesOneArgument()
    {
        GenContext withDisplay = context();
        withDisplay.dbusDisplay = true;
        QStringList arguments = CommandLine::qemuArguments(sampleConfig(), withDisplay);
        const qsizetype index = arguments.indexOf(u"-display"_s);
        QVERIFY(index >= 0);
        QCOMPARE(arguments.at(index + 1), u"dbus,p2p=yes"_s);
        arguments[index + 1] = u"none"_s;
        QCOMPARE(arguments, CommandLine::qemuArguments(sampleConfig(), context()));
    }

    // CD-2: the arguments of a running VM follow a changed CD exactly.
    void replacedCd()
    {
        VmConfig config = sampleConfig();
        config.cdroms.append(*Allocator::newCdrom(config));
        config.cdroms.append(*Allocator::newCdrom(config));
        config.cdroms[0].file = u"/isos/a, b,node-name=cd1-file,read-only=on.iso"_s;
        config.cdroms[1].file = u"/isos/c.iso"_s;
        const QStringList before = CommandLine::qemuArguments(config, context());

        for (const QString &file : {QString(), u"/isos/new.iso"_s}) {
            VmConfig changed = config;
            changed.cdroms[1].file = file;
            QCOMPARE(CommandLine::withCdromReplaced(before, Chipset::Q35, changed.cdroms.at(1), context()), CommandLine::qemuArguments(changed, context()));
        }
    }

    // FLP-2: the same for floppies, whose boot order is a property of the controller.
    void replacedFloppy()
    {
        VmConfig config = *goldenConfig(u"format3-mixed-i440fx"_s);
        config.floppies.append(*Allocator::newFloppy(config));
        config.floppies[0].file = u"/images/a, b,node-name=fd1-file.img"_s;
        config.floppies[1].file = u"/images/second.img"_s;
        const QStringList before = CommandLine::qemuArguments(config, context());
        for (const int drive : {0, 1}) {
            for (const QString &file : {QString(), u"/images/new.img"_s}) {
                VmConfig changed = config;
                changed.floppies[drive].file = file;
                changed.floppies[drive].readOnly = !file.isEmpty();
                QCOMPARE(CommandLine::withFloppyReplaced(before, changed.floppies.at(drive), context()), CommandLine::qemuArguments(changed, context()));
            }
        }
    }

    // SND-2, SND-4: without PipeWire the guest keeps its card, and nothing else changes.
    void soundWithoutPipeWire()
    {
        const VmConfig config = *goldenConfig(u"format3-mixed-q35"_s);
        GenContext without = context();
        without.pipewire = false;
        QStringList arguments = CommandLine::qemuArguments(config, without);
        const qsizetype index = arguments.indexOf(u"none,id=audio0,in.voices=0"_s);
        QVERIFY(index > 0);
        arguments[index] = u"pipewire,id=audio0,in.voices=0"_s;
        QCOMPARE(arguments, CommandLine::qemuArguments(config, context()));
    }

    // HW-19: the parallel port has interrupt 7, and an NE2000 the addresses of that card.
    void ultrasoundLeavesOthersAlone()
    {
        VmConfig config = *goldenConfig(u"format13-i440fx"_s);
        config.sound.model = SoundModel::Gus;
        QVERIFY(!config.check().has_value());
        for (NicConfig &nic : config.nics) {
            if (nic.model == NicModel::Ne2000) {
                nic.model = NicModel::Ne2000Pci;
                nic.pci = PciAddress{u"pci.0"_s, 18, 0};
            }
        }
        const Status valid = config.check();
        QVERIFY2(valid.has_value(), qPrintable(valid ? QString() : valid.error().fullText()));
        QVERIFY(CommandLine::qemuArguments(config, context()).contains(u"gus,id=sound0,irq=5,audiodev=audio0"_s));
    }

    // TPM-1: swtpm splits its options at every comma, so no path of the user is in them.
    void tpmPathsAreFixed()
    {
        const VmConfig config = *goldenConfig(u"format3-windows11"_s);
        const QString folder = u"/vms/a, b=c"_s;
        const GenContext awkward{folder, u"/run/user/1000/x"_s, false, true, u"/fw/code.fd"_s, DiskFormat::Raw};
        const QList<HelperCommand> helpers = CommandLine::helperCommands(config, awkward, programs());
        const auto tpm = std::ranges::find(helpers, programs().swtpm, &HelperCommand::program);
        QVERIFY(tpm != helpers.end());
        QVERIFY(!tpm->daemonizes);
        for (const QString &argument : tpm->arguments) {
            QVERIFY2(!argument.contains(folder), qPrintable(argument));
        }
        QVERIFY(tpm->arguments.contains(u"dir=/run/user/1000/x/folder/tpm,mode=0600"_s));
    }

    // GEN-1: nothing but the three inputs matters.
    void deterministic()
    {
        const VmConfig config = sampleConfig();
        QCOMPARE(CommandLine::qemuArguments(config, context()), CommandLine::qemuArguments(config, context()));
    }

    // GEN-3: every device carries an identifier, and no default devices are created.
    void everyDeviceHasAnId()
    {
        const QStringList arguments = CommandLine::qemuArguments(sampleConfig(), context());
        QVERIFY(arguments.contains(u"-nodefaults"_s));
        QVERIFY(arguments.contains(u"-no-user-config"_s));
        for (qsizetype i = 0; i + 1 < arguments.size(); ++i) {
            if (arguments.at(i) == u"-device"_s && !arguments.at(i + 1).startsWith(u"usb-tablet,"_s)) {
                QVERIFY2(arguments.at(i + 1).contains(u",id="_s), qPrintable(arguments.at(i + 1)));
                QVERIFY2(arguments.at(i + 1).contains(u",bus="_s), qPrintable(arguments.at(i + 1)));
                QVERIFY2(arguments.at(i + 1).contains(u",addr="_s), qPrintable(arguments.at(i + 1)));
            }
        }
    }

    // GEN-5: the image format is always stated.
    void diskFormatIsExplicit()
    {
        VmConfig config = sampleConfig();
        config.disks[0].format = DiskFormat::Raw;
        const QStringList arguments = CommandLine::qemuArguments(config, context());
        QVERIFY(arguments.contains(u"driver=raw,file=disk0-file,node-name=disk0,read-only=off,discard=unmap"_s));
        for (const QString &argument : arguments) {
            QVERIFY2(!argument.startsWith(u"file="_s), "a drive without an explicit format");
        }
    }

    // GEN-6.
    void sandboxIsOn()
    {
        const QStringList arguments = CommandLine::qemuArguments(sampleConfig(), context());
        const qsizetype index = arguments.indexOf(u"-sandbox"_s);
        QVERIFY(index >= 0);
        QCOMPARE(arguments.at(index + 1), u"on,obsolete=deny,elevateprivileges=deny,spawn=deny,resourcecontrol=deny"_s);
    }

    // GEN-7.
    void twoMonitors()
    {
        const QStringList arguments = CommandLine::qemuArguments(sampleConfig(), context());
        QCOMPARE(arguments.count(u"-mon"_s), 2);
        QVERIFY(arguments.contains(u"socket,id=qmp0,path=/run/user/1000/plasma-virtual-machines/golden/qmp.sock,server=on,wait=off"_s));
        QVERIFY(arguments.contains(u"socket,id=qmp1,path=/run/user/1000/plasma-virtual-machines/golden/qmp-ctl.sock,server=on,wait=off"_s));
    }

    // GEN-4: an awkward folder name reaches QEMU intact.
    void pathsAreEscaped()
    {
        const GenContext awkward{u"/vms/a, b=c"_s, u"/run/x,y"_s, false, true, {}, DiskFormat::Raw};
        const QStringList arguments = CommandLine::qemuArguments(sampleConfig(), awkward);
        QVERIFY(arguments.contains(u"driver=file,filename=/vms/a,, b=c/disks/disk0.qcow2,node-name=disk0-file,read-only=off,discard=unmap"_s));
        QVERIFY(arguments.contains(u"socket,id=qmp0,path=/run/x,,y/qmp.sock,server=on,wait=off"_s));
    }

    // CFG-15: custom arguments come last and unchanged.
    void extraArgumentsComeLast()
    {
        VmConfig config = sampleConfig();
        config.extraArgs = {u"-snapshot"_s, u"-device"_s, u"a,b"_s};
        const QStringList arguments = CommandLine::qemuArguments(config, context());
        QCOMPARE(arguments.last(3), config.extraArgs);
    }

    void unpluggedCardHasNoBackend()
    {
        VmConfig config = sampleConfig();
        config.nics[0].backend = NicBackend::None;
        config.nics[0].forwards.clear();
        const QStringList arguments = CommandLine::qemuArguments(config, context());
        QVERIFY(!arguments.contains(u"-netdev"_s));
        QVERIFY(arguments.contains(u"virtio-net-pci,id=net0-dev,mac=52:54:00:4a:1c:9e,bus=rp2,addr=0x0.0x0"_s));
        QVERIFY(CommandLine::helperCommands(config, context(), programs()).isEmpty());
    }

    void helperForNatCard()
    {
        VmConfig config = sampleConfig();
        config.nics[0].forwards.append(PortForward{ForwardProtocol::Udp, u"::1"_s, 5353, 53});
        const QList<HelperCommand> helpers = CommandLine::helperCommands(config, context(), programs());
        QCOMPARE(helpers.size(), 1);
        const HelperCommand &helper = helpers.at(0);
        QCOMPARE(helper.program, u"/usr/bin/passt"_s);
        QVERIFY(helper.daemonizes);
        QCOMPARE(helper.readySocket, u"/run/user/1000/plasma-virtual-machines/golden/net0.sock"_s);
        QCOMPARE(helper.arguments,
                 (QStringList{u"--socket"_s,
                              u"/run/user/1000/plasma-virtual-machines/golden/net0.sock"_s,
                              u"--one-off"_s,
                              u"--quiet"_s,
                              u"--pid"_s,
                              u"/run/user/1000/plasma-virtual-machines/golden/net0.passt.pid"_s,
                              u"--log-file"_s,
                              u"/vms/golden/logs/net0.passt.log"_s,
                              u"-t"_s,
                              u"127.0.0.1/2222:22"_s,
                              u"-u"_s,
                              u"::1/5353:53"_s}));
    }

    void socketPathList()
    {
        const QStringList sockets = CommandLine::socketPaths(sampleConfig(), context());
        QCOMPARE(sockets.size(), 4);
        for (const QString &socket : sockets) {
            QVERIFY(socket.startsWith(context().runtimeDir + u'/'));
        }
    }
};

QTEST_GUILESS_MAIN(CommandLineTest)

#include "commandlinetest.moc"
