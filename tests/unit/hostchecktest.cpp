// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "inventedhost.h"
#include "testsupport.h"

#include "config/allocator.h"
#include "config/vmstore.h"
#include "host/hostcheck.h"
#include "host/qemuprobe.h"
#include "host/hostnetwork.h"
#include "host/hostsetup.h"
#include "host/processor.h"
#include "util/paths.h"

#include <QFile>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;

class HostCheckTest : public QObject
{
    Q_OBJECT

private:
    static bool hasProblem(const QList<CheckResult> &problems, const QString &id)
    {
        return std::ranges::any_of(problems, [&id](const CheckResult &problem) {
            return problem.id == id;
        });
    }

    /// A VM folder with a real, empty image file as its disk.
    static KnownVm makeVm(const QString &folder, const VmConfig &config)
    {
        KnownVm vm;
        vm.folder = folder;
        vm.config = config;
        if (VmStore::create(folder, config).has_value()) {
            for (const DiskConfig &disk : config.disks) {
                QFile file(VmStore::resolvePath(folder, disk.file));
                if (file.open(QIODevice::WriteOnly)) {
                    file.close();
                }
            }
        }
        return vm;
    }

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("PLASMA_VM_LAUNCHER", PVM_LAUNCHER_BINARY);
        qputenv("PLASMA_VM_CLI", PVM_CLI_BINARY);
    }

    void cleanup()
    {
        qunsetenv("PLASMA_VM_KVM_DEVICE");
        qunsetenv("PLASMA_VM_PASST");
    }

    // CHK-2: a missing device and a device without access give different advice.
    void kvmMissing()
    {
        qputenv("PLASMA_VM_KVM_DEVICE", "/nonexistent/kvm");
        const CheckResult check = HostCheck::checkKvm();
        QCOMPARE(check.level, CheckLevel::Error);
        QVERIFY(check.message.contains(u"/nonexistent/kvm"_s));
        QVERIFY(check.fix.contains(u"kvm_intel"_s));
    }

    void kvmWithoutAccess()
    {
        if (::geteuid() == 0) {
            QSKIP("root can open any file, so missing access cannot be simulated");
        }
        QTemporaryDir temp;
        const QString device = temp.filePath(u"kvm"_s);
        QFile file(device);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QVERIFY(QFile::setPermissions(device, QFileDevice::Permissions()));
        qputenv("PLASMA_VM_KVM_DEVICE", QFile::encodeName(device));
        const CheckResult check = HostCheck::checkKvm();
        QCOMPARE(check.level, CheckLevel::Error);
        QVERIFY2(check.fix.contains(u"kvm group"_s), qPrintable(check.fix));
    }

    void kvmAccessible()
    {
        QTemporaryDir temp;
        const QString device = temp.filePath(u"kvm"_s);
        QFile file(device);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        qputenv("PLASMA_VM_KVM_DEVICE", QFile::encodeName(device));
        QCOMPARE(HostCheck::checkKvm().level, CheckLevel::Ok);
    }

    void missingPasstIsAWarningInDoctor()
    {
        qputenv("PLASMA_VM_PASST", "/nonexistent/passt");
        QCOMPARE(HostCheck::checkPasst().level, CheckLevel::Warning);
    }

    void levels()
    {
        QCOMPARE(HostCheck::levelName(CheckLevel::Ok), u"ok"_s);
        QCOMPARE(HostCheck::levelName(CheckLevel::Error), u"error"_s);
        QVERIFY(!HostCheck::hasErrors({CheckResult{u"a"_s, u"A"_s, CheckLevel::Warning, {}, {}}}));
        QVERIFY(HostCheck::hasErrors({CheckResult{u"a"_s, u"A"_s, CheckLevel::Ok, {}, {}}, CheckResult{u"b"_s, u"B"_s, CheckLevel::Error, {}, {}}}));
    }

    void doctorCoversEveryPrerequisite()
    {
        const QList<CheckResult> checks = HostCheck::runAll();
        for (const char *id : {"qemu", "qemu-img", "kvm", "runtime-dir", "systemd", "launcher", "passt", "vhost-net", "linger"}) {
            QVERIFY2(hasProblem(checks, QString::fromLatin1(id)), id);
        }
        for (const CheckResult &check : checks) {
            QVERIFY(!check.title.isEmpty());
            QVERIFY(!check.message.isEmpty());
            // Anything that is wrong comes with a way to fix it (CHK-1).
            if (check.level == CheckLevel::Error || check.level == CheckLevel::Warning) {
                QVERIFY2(!check.fix.isEmpty(), qPrintable(check.id));
            }
        }
    }

    // CHK-3.
    void preflightUnreadableConfig()
    {
        KnownVm vm;
        vm.folder = u"/nonexistent"_s;
        vm.error = Error{ErrorCode::InvalidConfig, u"broken"_s, {}};
        const QList<CheckResult> problems = HostCheck::preflight(vm, {});
        QCOMPARE(problems.size(), 1);
        QCOMPARE(problems.at(0).id, u"config"_s);
    }

    void preflightDuplicate()
    {
        QTemporaryDir temp;
        KnownVm vm = makeVm(temp.filePath(u"a"_s), sampleConfig());
        vm.duplicateUuid = true;
        const QList<CheckResult> problems = HostCheck::preflight(vm, {});
        QCOMPARE(problems.size(), 1);
        QCOMPARE(problems.at(0).id, u"duplicate"_s);
        QVERIFY(problems.at(0).fix.contains(u"new-identity"_s));
    }

    void preflightMissingDisk()
    {
        QTemporaryDir temp;
        const KnownVm vm = makeVm(temp.filePath(u"a"_s), sampleConfig());
        QVERIFY(!hasProblem(HostCheck::preflight(vm, {vm}), u"disk"_s));
        QVERIFY(QFile::remove(VmStore::resolvePath(vm.folder, vm.config->disks.at(0).file)));
        QVERIFY(hasProblem(HostCheck::preflight(vm, {vm}), u"disk"_s));
    }

    // CD-3.
    void preflightMissingIso()
    {
        QTemporaryDir temp;
        VmConfig config = sampleConfig();
        config.cdroms.append(*Allocator::newCdrom(config));
        KnownVm vm = makeVm(temp.filePath(u"a"_s), config);
        QVERIFY(!hasProblem(HostCheck::preflight(vm, {vm}), u"cdrom"_s));
        vm.config->cdroms[0].file = u"/nonexistent/installer.iso"_s;
        const QList<CheckResult> problems = HostCheck::preflight(vm, {vm});
        QVERIFY(hasProblem(problems, u"cdrom"_s));
        const auto problem = std::ranges::find(problems, u"cdrom"_s, &CheckResult::id);
        QVERIFY(problem->title.contains(u"cd0"_s));
        QVERIFY(problem->fix.contains(u"cd eject"_s));
    }

    void preflightSharedImage()
    {
        QTemporaryDir temp;
        const KnownVm first = makeVm(temp.filePath(u"a"_s), sampleConfig());
        VmConfig otherConfig = sampleConfig();
        otherConfig.uuid = QUuid::createUuid();
        otherConfig.name = u"other"_s;
        otherConfig.disks[0].file = VmStore::resolvePath(first.folder, first.config->disks.at(0).file);
        KnownVm second = makeVm(temp.filePath(u"b"_s), otherConfig);

        QVERIFY(hasProblem(HostCheck::preflight(second, {first, second}), u"disk-shared"_s));
        QVERIFY(hasProblem(HostCheck::preflight(first, {first, second}), u"disk-shared"_s));

        // Read-only on both sides is fine.
        KnownVm firstReadOnly = first;
        firstReadOnly.config->disks[0].readOnly = true;
        second.config->disks[0].readOnly = true;
        QVERIFY(!hasProblem(HostCheck::preflight(second, {firstReadOnly, second}), u"disk-shared"_s));
    }

    void preflightMissingPasst()
    {
        QTemporaryDir temp;
        const KnownVm vm = makeVm(temp.filePath(u"a"_s), sampleConfig());
        qputenv("PLASMA_VM_PASST", "/nonexistent/passt");
        QVERIFY(hasProblem(HostCheck::preflight(vm, {vm}), u"passt"_s));

        // A VM without a NAT card does not need it.
        KnownVm noNat = vm;
        noNat.config->nics.clear();
        QVERIFY(!hasProblem(HostCheck::preflight(noNat, {noNat}), u"passt"_s));
    }

    void preflightUnknownMachineType()
    {
        if (Paths::qemuBinary().isEmpty()) {
            QSKIP("QEMU is not installed");
        }
        QTemporaryDir temp;
        VmConfig config = sampleConfig();
        config.machine.version = u"pc-q35-1.0"_s;
        const KnownVm vm = makeVm(temp.filePath(u"a"_s), config);
        const QList<CheckResult> problems = HostCheck::preflight(vm, {vm});
        QVERIFY(hasProblem(problems, u"machine-type"_s));
    }

    /// TST-43. The stand-in never opens /dev/kvm itself, so this is safe also when it finds a fault.
    void probeKeepsAwayFromKvm()
    {
        const QString qemu = Paths::qemuBinary();
        if (qemu.isEmpty()) {
            QSKIP("QEMU is not installed");
        }
        const QTemporaryDir temp;
        const QString path = temp.filePath(u"qemu"_s);
        const QString log = temp.filePath(u"log"_s);
        QFile script(path);
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\necho \"$@\" >> '" + log.toLocal8Bit() + "'\ncase \"$*\" in *kvm*) exit 1;; esac\nexec '" + qemu.toLocal8Bit() + "' \"$@\"\n");
        script.close();
        QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        QVERIFY(qEnvironmentVariableIsSet("PLASMA_VM_NO_KVM_PROBE"));
        const Result<QemuInfo> info = QemuProbe::run(path);
        QVERIFY2(info.has_value(), qPrintable(info ? QString() : info.error().fullText()));
        QVERIFY(info->hypervFunctions.isEmpty());
        QFile lines(log);
        QVERIFY(lines.open(QIODevice::ReadOnly));
        const QByteArray arguments = lines.readAll();
        QVERIFY2(!arguments.isEmpty() && !arguments.contains("kvm"), arguments.constData());
    }

    // Some distributions have parts of QEMU in packages of their own.
    void partsOfQemuAreMissing()
    {
        const QString qemu = Paths::qemuBinary();
        if (qemu.isEmpty()) {
            QSKIP("QEMU is not installed");
        }
        const QTemporaryDir temp;
        QVERIFY(QDir(temp.path()).mkpath(u"bin"_s) && QDir(temp.path()).mkpath(u"lib/qemu"_s));
        const QString path = temp.filePath(u"bin/qemu"_s);
        QFile script(path);
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\n[ -e '" + temp.path().toLocal8Bit() + "/lib/qemu/part.so' ] && exec '" + qemu.toLocal8Bit() + "' \"$@\"\n'" + qemu.toLocal8Bit() + "' \"$@\" | sed -u -e '/^dbus$/d' -e 's/virtio-vga/other-vga/g'\n");
        script.close();
        QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        VmConfig config = sampleConfig();
        config.video.model = VideoModel::Virtio;
        const KnownVm vm = makeVm(temp.filePath(u"a"_s), config);
        QVERIFY(!hasProblem(HostCheck::preflight(vm, {vm}), u"video"_s));
        const QByteArray usual = qgetenv("PLASMA_VM_QEMU");
        const auto restore = qScopeGuard([&usual] { usual.isNull() ? qunsetenv("PLASMA_VM_QEMU") : qputenv("PLASMA_VM_QEMU", usual); });
        qputenv("PLASMA_VM_QEMU", path.toLocal8Bit());
        QVERIFY(hasProblem(HostCheck::preflight(vm, {vm}), u"video"_s));
        const auto display = [] {
            const QList<CheckResult> all = HostCheck::runAll();
            const auto found = std::ranges::find(all, u"display"_s, &CheckResult::id);
            return found != all.end() ? std::optional(found->level) : std::nullopt;
        };
        QCOMPARE(display(), CheckLevel::Error);
        // Installing the part is noticed, although the program itself stays the same.
        QTest::qWait(20);
        QFile part(temp.filePath(u"lib/qemu/part.so"_s));
        QVERIFY(part.open(QIODevice::WriteOnly));
        QCOMPARE(display(), CheckLevel::Ok);
        QVERIFY(!hasProblem(HostCheck::preflight(vm, {vm}), u"video"_s));
    }

    void emulatedVmDoesNotNeedKvm()
    {
        QTemporaryDir temp;
        qputenv("PLASMA_VM_KVM_DEVICE", "/nonexistent/kvm");
        const KnownVm withKvm = makeVm(temp.filePath(u"a"_s), sampleConfig());
        QVERIFY(hasProblem(HostCheck::preflight(withKvm, {withKvm}), u"kvm"_s));

        VmConfig emulated = sampleConfig();
        emulated.machine.accel = Accel::Tcg;
        emulated.cpu.model = CpuModel::Max;
        const KnownVm withoutKvm = makeVm(temp.filePath(u"b"_s), emulated);
        QVERIFY(!hasProblem(HostCheck::preflight(withoutKvm, {withoutKvm}), u"kvm"_s));
    }

    // CHK-4 and the shutdown timeout note.
    // FW-2, TPM-4, FLP-1: everything that is missing is named.
    void preflightFirmwareTpmAndFloppy()
    {
        QTemporaryDir dir;
        writeFirmware(dir.path());
        qputenv("PLASMA_VM_FIRMWARE_DIRS", dir.filePath(u"system"_s).toUtf8());
        VmConfig config = sampleConfig();
        config.machine.firmware = Firmware::Uefi;
        config.uefi = UefiConfig{false, u"uefi/variables.fd"_s, DiskFormat::Raw, 128 * 1024};
        config.tpm.enabled = true;
        const KnownVm vm = makeVm(dir.filePath(u"vm"_s), config);

        qputenv("PLASMA_VM_SWTPM", "/nonexistent/swtpm");
        QList<CheckResult> problems = HostCheck::preflight(vm, {vm});
        QVERIFY(hasProblem(problems, u"swtpm"_s));
        QVERIFY(hasProblem(problems, u"uefi-variables"_s));
        QVERIFY(!hasProblem(problems, u"uefi"_s));
        writeTestFile(vm.folder + u"/uefi/variables.fd"_s, QByteArray(128 * 1024, 'v'));
        qputenv("PLASMA_VM_SWTPM", QByteArray(PVM_LAUNCHER_BINARY));
        problems = HostCheck::preflight(vm, {vm});
        QVERIFY(!hasProblem(problems, u"swtpm"_s));
        QVERIFY(!hasProblem(problems, u"uefi"_s) && !hasProblem(problems, u"uefi-variables"_s));
        // The distribution no longer has an image that fits the store.
        qputenv("PLASMA_VM_FIRMWARE_DIRS", dir.filePath(u"nothing"_s).toUtf8());
        QVERIFY(hasProblem(HostCheck::preflight(vm, {vm}), u"uefi"_s));
        qunsetenv("PLASMA_VM_FIRMWARE_DIRS");
        qunsetenv("PLASMA_VM_SWTPM");
    }

    // NET-12: the rules as the helper of QEMU reads them.
    void bridgeRules()
    {
        const auto allowed = [](const char *text) {
            return HostNetwork::isAllowed(QString::fromLatin1(text), u"br0"_s);
        };
        QVERIFY(allowed("allow br0\n") == true);
        QVERIFY(allowed("  allow \t br0  # mine") == true);
        QVERIFY(allowed("allow all\n") == true);
        QVERIFY(allowed("") == false);
        QVERIFY(allowed("# allow br0\n") == false);
        QVERIFY(allowed("allow br01\nallow br\n") == false);
        QVERIFY(allowed("allow all\ndeny br0\n") == false);
        QVERIFY(allowed("deny all\nallow br0\n") == false);
        QVERIFY(!allowed("include /etc/qemu/more.conf\n").has_value());
        QVERIFY(allowed("include /etc/qemu/more.conf\ndeny br0\n") == false);
        QCOMPARE(HostNetwork::allowCommand(u"br0"_s), u"echo \"allow br0\" >> /etc/qemu/bridge.conf"_s);
    }

    // NET-22: the proposed address is not one that the computer uses already.
    void hostInterfaceAddress()
    {
        const QString proposed = HostNetwork::freeAddress();
        QVERIFY2(HostSetup::checkAddress(proposed).has_value(), qPrintable(proposed));
        const QHostAddress network(proposed.section(u'/', 0, 0));
        for (const QHostAddress &used : QNetworkInterface::allAddresses()) {
            QVERIFY(!used.isInSubnet(network, 24));
        }
        for (const char *wrong : {"", "192.168.250.1", "192.168.250.1/", "192.168.250.1/31", "192.168.250.1/7", "192.168.250.0/24", "192.168.250.255/24", "192.168.256.1/24", "127.0.1.1/24", "127.0.0.0/8",
                                  "224.0.0.1/24", "0.0.0.1/24", "fd00::1/64", "192.168.250.1/24 gw", "-h"}) {
            QVERIFY2(!HostSetup::checkAddress(QString::fromLatin1(wrong)).has_value(), wrong);
        }
        for (const QNetworkInterface &interface : QNetworkInterface::allInterfaces()) {
            for (const QNetworkAddressEntry &entry : interface.addressEntries()) {
                if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && !entry.ip().isLoopback()) {
                    QVERIFY(!HostSetup::checkAddress(entry.ip().toString() + u"/24"_s).has_value());
                }
            }
        }
        const QStringList arguments = HostNetwork::tapArguments(u"vmhost0"_s, proposed);
        QCOMPARE(arguments.at(arguments.indexOf(u"owner"_s) + 1), QString::number(::geteuid()));
        QCOMPARE(arguments.at(arguments.indexOf(u"ifname"_s) + 1), u"vmhost0"_s);
        QCOMPARE(arguments.at(arguments.indexOf(u"ipv4.addresses"_s) + 1), proposed);
    }

    // NET-22, NET-25: with stand-ins for nmcli and pkexec, so nothing happens to the computer.
    void hostSetupReportsFailures()
    {
        const QTemporaryDir dir;
        const QString log = dir.filePath(u"called"_s);
        const auto standIn = [&dir, &log](const char *variable, const QByteArray &ending) {
            const QString path = dir.filePath(QString::fromLatin1(variable));
            writeTestFile(path, "#!/bin/sh\necho \"$@\" >> '" + log.toUtf8() + "'\n" + ending);
            QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            qputenv(variable, path.toUtf8());
        };
        standIn("PLASMA_VM_NMCLI", "echo 'Error: not today' >&2\nexit 4\n");
        standIn("PLASMA_VM_PKEXEC", "exit 126\n");
        Status done = HostSetup::createHostInterface(u"pvmnotthere"_s, HostNetwork::freeAddress());
        QVERIFY(!done && done.error().fullText().contains(u"not today"_s));
        QVERIFY(QFile::exists(log));
        QVERIFY(QFile::remove(log));
        // Refused before anything is called.
        QVERIFY(!HostSetup::createHostInterface(u"lo"_s, HostNetwork::freeAddress()).has_value());
        QVERIFY(!HostSetup::createHostInterface(u"--help"_s, HostNetwork::freeAddress()).has_value());
        QVERIFY(!HostSetup::createHostInterface(u"pvmnotthere"_s, u"nonsense"_s).has_value());
        QVERIFY(!HostSetup::allowBridge(u"pvmnotthere"_s).has_value());
        QVERIFY(!HostSetup::allowBridge(u"lo"_s).has_value());
        QVERIFY(!QFile::exists(log));
        // Without NetworkManager the message has a command that does it.
        qputenv("PLASMA_VM_NMCLI", "");
        done = HostSetup::createHostInterface(u"pvmnotthere"_s, HostNetwork::freeAddress());
        QVERIFY(!done && done.error().fullText().contains(u"ip tuntap add pvmnotthere"_s));
        qunsetenv("PLASMA_VM_NMCLI");
        qunsetenv("PLASMA_VM_PKEXEC");
    }

    // NET-25: the program that runs as root does nothing for anyone else.
    void setupProgramRefuses()
    {
        const auto run = [](const QStringList &arguments) {
            QProcess process;
            process.start(QStringLiteral(PVM_SETUP_BINARY), arguments);
            process.waitForFinished(5000);
            return process.exitCode();
        };
        QCOMPARE(run({}), 64);
        QCOMPARE(run({u"allow-bridge"_s}), 64);
        QCOMPARE(run({u"other"_s, u"br0"_s}), 64);
        if (::geteuid() != 0) {
            QCOMPARE(run({u"allow-bridge"_s, u"br0"_s}), 77);
        }
    }

    // NET-12, NET-21, NET-22, SER-13: what is missing is named, with the remedy.
    void preflightNetworksAndSerialPorts()
    {
        qputenv("PLASMA_VM_SWITCH", PVM_CLI_BINARY);
        QTemporaryDir temp;
        VmConfig config = sampleConfig();
        const auto check = [&temp, &config](const QList<KnownVm> &others = {}) {
            KnownVm vm;
            vm.folder = temp.filePath(u"one"_s);
            vm.config = config;
            return HostCheck::preflight(vm, others);
        };
        const auto text = [](const QList<CheckResult> &problems, const QString &id) {
            const auto found = std::ranges::find(problems, id, &CheckResult::id);
            return found == problems.end() ? QString() : found->message + u" | "_s + found->fix;
        };
        NicConfig &nic = config.nics.first();
        nic.forwards.clear();
        nic.backend = NicBackend::Bridge;
        nic.bridge = u"pvm-none0"_s;
        QVERIFY(text(check(), u"bridge"_s).contains(u"no bridge named pvm-none0"_s));
        nic.bridge = u"lo"_s;
        QVERIFY(text(check(), u"bridge"_s).contains(u"lo is not a bridge"_s));

        nic.backend = NicBackend::Internal;
        nic.bridge.clear();
        nic.network = u"lab"_s;
        QCOMPARE(text(check(), u"internal-network"_s), QString());
        KnownVm other;
        other.folder = temp.filePath(u"two"_s);
        other.config = config;
        other.config->name = u"neighbour"_s;
        other.config->uuid = QUuid::createUuid();
        QCOMPARE(text(check({other}), u"internal-network"_s), QString());
        // Not through "nic" any more: it would change the copy as well.
        QString &hostInterface = config.nics.first().hostInterface;
        hostInterface = u"pvm-none1"_s;
        QVERIFY(text(check({other}), u"internal-network"_s).contains(u"neighbour"_s));
        QVERIFY(text(check(), u"internal-network"_s).contains(u"network create-interface"_s));
        hostInterface = u"lo"_s;
        QVERIFY(text(check(), u"internal-network"_s).contains(u"not a TAP interface"_s));

        config.serials.first().backend = SerialBackend::Host;
        config.serials.first().device = u"/dev/pvm-none2"_s;
        QVERIFY(text(check(), u"serial-port"_s).contains(u"does not exist"_s));
        // A device that only root may open.
        if (::geteuid() != 0 && QFile::exists(u"/dev/mem"_s)) {
            config.serials.first().device = u"/dev/mem"_s;
            QVERIFY(text(check(), u"serial-port"_s).contains(u"belongs to the group "_s));
        }
        qunsetenv("PLASMA_VM_SWITCH");
    }

    void soundIsOnlyAWarning()
    {
        VmConfig config = sampleConfig();
        QVERIFY(HostCheck::soundWarning(config).isEmpty());
        QVERIFY(Allocator::setSoundModel(config, SoundModel::Hda).has_value());
        QVERIFY(HostCheck::soundWarning(config).isEmpty());
        config.sound.output = SoundOutput::PipeWire;
        qputenv("PIPEWIRE_RUNTIME_DIR", "/nonexistent");
        QVERIFY(!HostCheck::soundWarning(config).isEmpty());
        qunsetenv("PIPEWIRE_RUNTIME_DIR");
    }

    // ADV-4, ADV-6.
    void processors()
    {
        const QTemporaryDir root;
        const InventedHost host(root.path());
        host.write(u"proc/cpuinfo"_s, "processor : 0\nflags\t\t: fpu sse4_1 aes svm lahf_lm avx512_vnni ibrs\n\nprocessor : 1\nflags : vmx\n");
        host.write(u"sys/devices/system/cpu/online"_s, "0-3,6\n");
        QCOMPARE(Processor::online(root.path()), (QList<int>{0, 1, 2, 3, 6}));
        QCOMPARE(Processor::knownFunctions(root.path()).constFirst().name, u"svm"_s);
        CpuConfig cpu;
        cpu.features = {{u"sse4.1"_s, true}, {u"lahf-lm"_s, true}, {u"avx512vnni"_s, true}, {u"spec-ctrl"_s, true}, {u"svm"_s, true},
                        {u"vmx"_s, true}, {u"pcid"_s, true}, {u"tsc-deadline"_s, true}, {u"avx2"_s, false}, {u"kvm-hint-dedicated"_s, true}};
        QCOMPARE(Processor::missingFunctions(cpu, root.path()), (QStringList{u"vmx"_s, u"pcid"_s}));
        QVERIFY(Processor::missingFunctions(cpu, u"/nonexistent"_s).isEmpty());

        qputenv("PLASMA_VM_HOST_ROOT", root.path().toLocal8Bit());
        const auto restore = qScopeGuard([] { qunsetenv("PLASMA_VM_HOST_ROOT"); });
        VmConfig config = sampleConfig();
        config.machine.accel = Accel::Kvm;
        config.cpu.features = cpu.features;
        config.hostShare.cpus = {3, 4, 5};
        const QString texts = HostCheck::warnings(config, std::nullopt).join(u'\n');
        QVERIFY2(texts.contains(u"vmx, pcid"_s) && texts.contains(u"4-5"_s), qPrintable(texts));
        // They stop the start only when none is left.
        KnownVm vm;
        vm.folder = root.path();
        vm.config = config;
        const auto stops = [&vm](const QString &id) {
            return std::ranges::contains(HostCheck::preflight(vm, {}), id, &CheckResult::id);
        };
        QVERIFY(!stops(u"processors"_s) && !stops(u"processor-function"_s));
        vm.config->hostShare.cpus = {4, 5};
        vm.config->cpu.features.append({u"nonsense"_s, false});
        QVERIFY(stops(u"processors"_s) && stops(u"processor-function"_s));
    }

    void processorLists()
    {
        QCOMPARE(Processor::parseList(u" 8, 0-2,1"_s), (QList<int>{0, 1, 2, 8}));
        QCOMPARE(Processor::listText({0, 1, 2, 8, 10, 11}), u"0-2,8,10-11"_s);
        for (const QString &text : {QString(), u"a"_s, u"1-"_s, u"-1"_s, u"3-1"_s, u"1,,2"_s, u"1;2"_s, u"0-9999999"_s, u"+1"_s}) {
            QVERIFY2(Processor::parseList(text).isEmpty(), qPrintable(text));
        }
        QCOMPARE(*Processor::parseLimit(u"1.5"_s), 150);
        QCOMPARE(*Processor::parseLimit(u"0,29"_s), 29);
        for (const QString &text : {u"0"_s, u"0.01"_s, u"-1"_s, u"nan"_s, u"inf"_s, u"1000"_s, u"x"_s, QString()}) {
            QVERIFY2(!Processor::parseLimit(text).has_value(), qPrintable(text));
        }
        const QStringList names{u"aes"_s, u"sse4.1"_s};
        const Result<QList<CpuFeature>> features = Processor::parseFunctions(u"aes, sse4.1=off"_s, names);
        QVERIFY(features.has_value());
        QCOMPARE(*features, (QList<CpuFeature>{{u"aes"_s, true}, {u"sse4.1"_s, false}}));
        QCOMPARE(Processor::functionsText(*features), u"aes=on, sse4.1=off"_s);
        QVERIFY(Processor::parseFunctions({}, names)->isEmpty());
        for (const QString &text : {u"vmx"_s, u"aes=1"_s, u"aes,aes=off"_s, u"=on"_s, u"aes="_s}) {
            QVERIFY2(!Processor::parseFunctions(text, names).has_value(), qPrintable(text));
        }
    }

    void warnings()
    {
        VmConfig config = sampleConfig();
        QVERIFY(HostCheck::warnings(config, std::nullopt).isEmpty());

        QemuInfo qemu;
        qemu.machines = {{config.machine.version, true}};
        QCOMPARE(HostCheck::warnings(config, qemu).size(), 1);

        config.lifecycle.shutdownTimeoutSec = 600;
        config.extraArgs = {u"-snapshot"_s};
        QCOMPARE(HostCheck::warnings(config, std::nullopt).size(), 2);
    }
};

QTEST_GUILESS_MAIN(HostCheckTest)

#include "hostchecktest.moc"
