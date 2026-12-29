// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Bridges, a host interface in an internal network, and a serial port of the computer (TST-18).
//
// This program starts itself again in a user, network and mount namespace of its own. It is root
// only in there: it can make bridges and interfaces and allow them for QEMU without touching the
// computer. The user manager of systemd is outside, so the test runs the launcher and the switch
// itself, with the plan that the application makes.

#include "itestsupport.h"

#include "config/hardware.h"
#include "config/vmstore.h"
#include "host/hostcheck.h"
#include "host/hostnetwork.h"
#include "host/hostsetup.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/vmcontrol.h"
#include "qemu/commandline.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <array>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <sys/prctl.h>
#include <termios.h>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

constexpr const char *InsideVariable = "PVM_ITEST_PRIVATE_NETWORK";

bool command(const QString &program, const QStringList &arguments)
{
    return QProcess::execute(program, arguments) == 0;
}

bool ip(const QString &arguments)
{
    return command(u"ip"_s, arguments.split(u' '));
}

bool answers(const QString &address)
{
    return command(u"ping"_s, {u"-q"_s, u"-c"_s, u"3"_s, u"-i"_s, u"0.3"_s, u"-W"_s, u"2"_s, address});
}

/// A program that ends with this test, whatever happens to the test.
void startChild(QProcess &process, const QString &program, const QStringList &arguments)
{
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    process.setChildProcessModifier([] {
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
    });
    process.start(program, arguments);
}

bool hasProblem(const KnownVm &vm, const QString &id)
{
    const QList<CheckResult> problems = HostCheck::preflight(vm, {});
    return std::ranges::contains(problems, id, &CheckResult::id);
}

} // namespace

class BridgeITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();
    QTemporaryDir m_rules;

    [[nodiscard]] bool allow(const QByteArray &rules) const
    {
        return writeFileAtomic(m_rules.filePath(u"bridge.conf"_s), rules).has_value();
    }

    [[nodiscard]] QByteArray rules() const
    {
        QFile file(m_rules.filePath(u"bridge.conf"_s));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    static KnownVm vmIn(const QString &folder)
    {
        KnownVm vm;
        vm.folder = folder;
        if (const Result<VmConfig> config = VmStore::load(folder)) {
            vm.config = *config;
        }
        return vm;
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
        QVERIFY(allow("# nothing yet\n"));
        QVERIFY(command(u"mount"_s, {u"--bind"_s, m_rules.path(), u"/etc/qemu"_s}));
        // The one that is mounted shows the network of the computer.
        QVERIFY(command(u"mount"_s, {u"-t"_s, u"sysfs"_s, u"sysfs"_s, u"/sys"_s}));
        QVERIFY(ip(u"link set lo up"_s));
        QVERIFY(ip(u"link add vbr0 type bridge"_s) && ip(u"addr add 10.98.0.1/24 dev vbr0"_s) && ip(u"link set vbr0 up"_s));
        QVERIFY(ip(u"tuntap add vmhost0 mode tap user 0"_s) && ip(u"addr add 10.97.0.1/24 dev vmhost0"_s) && ip(u"link set vmhost0 up"_s));
        qputenv("PLASMA_VM_LAUNCHER", PVM_LAUNCHER_BINARY);
        qputenv("PLASMA_VM_SWITCH", PVM_SWITCH_BINARY);
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // NET-13, NET-22.
    void interfacesOfTheComputer()
    {
        QCOMPARE(HostNetwork::bridges(), QStringList{u"vbr0"_s});
        QCOMPARE(HostNetwork::isBridge(u"vmhost0"_s), false);
        QVERIFY(HostNetwork::isOwnTap(u"vmhost0"_s));
        QVERIFY(!HostNetwork::isOwnTap(u"vbr0"_s));
        QVERIFY(!HostNetwork::isOwnTap(u"lo"_s));
        QCOMPARE(HostNetwork::tapInterfaces().contains(u"vmhost0"_s), true);
    }

    // NET-25: the program that runs as root, with the rules of this namespace.
    void setupProgram()
    {
        const auto run = [](const QString &bridge) {
            QProcess process;
            process.start(QStringLiteral(PVM_SETUP_BINARY), {u"allow-bridge"_s, bridge});
            process.waitForFinished(5000);
            return process.exitCode();
        };
        for (const QString &wrong : {u""_s, u"all"_s, u".."_s, u"../lo"_s, u"vbr0 all"_s, u"vbr0\nallow all"_s, u"#"_s, QString(16, u'a')}) {
            QCOMPARE(run(wrong), 64);
        }
        QCOMPARE(run(u"vbr1"_s), 66);
        QCOMPARE(run(u"vmhost0"_s), 66);
        QCOMPARE(rules(), "# nothing yet\n");
        // A last line without an end, a rule that is there already, and one that forbids it.
        QVERIFY(allow("allow other"));
        QCOMPARE(run(u"vbr0"_s), 0);
        QCOMPARE(run(u"vbr0"_s), 0);
        QCOMPARE(rules(), "allow other\nallow vbr0\n");
        QVERIFY(allow("deny vbr0 # no\n"));
        QCOMPARE(run(u"vbr0"_s), 78);
        QCOMPARE(rules(), "deny vbr0 # no\n");
        // It does not follow a link to another file.
        const QString path = m_rules.filePath(u"bridge.conf"_s);
        const QString target = m_rules.filePath(u"target"_s);
        QVERIFY(QFile::rename(path, target) && QFile::link(target, path));
        QCOMPARE(run(u"vbr0"_s), 73);
        QVERIFY(QFile::remove(path) && QFile::remove(target));
        // Without the file it makes one that everybody can read.
        QCOMPARE(run(u"vbr0"_s), 0);
        QCOMPARE(rules(), "allow vbr0\n");
        QVERIFY(QFile::permissions(path) & QFile::ReadOther);
        QVERIFY(!(QFile::permissions(path) & QFile::WriteOther));
        QVERIFY(allow("# nothing yet\n"));
    }

    // NET-22: "ip" does here what NetworkManager does on the computer.
    void createsHostInterface()
    {
        const QTemporaryDir folder;
        QFile tool(folder.filePath(u"nmcli"_s));
        QVERIFY(tool.open(QIODevice::WriteOnly) && tool.write("#!/bin/sh\nexec ip tuntap add \"${10}\" mode tap user \"$8\"\n") > 0);
        tool.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        tool.close();
        qputenv("PLASMA_VM_NMCLI", tool.fileName().toUtf8());
        const Status created = HostSetup::createHostInterface(u"vmhost1"_s, u"10.96.0.1/24"_s);
        qunsetenv("PLASMA_VM_NMCLI");
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QVERIFY(HostNetwork::isOwnTap(u"vmhost1"_s));
        QVERIFY(ip(u"tuntap del vmhost1 mode tap"_s));
    }

    // NET-10 to NET-12, NET-21, NIC-10, SER-11, SER-13.
    void guestOnTheNetworkOfTheComputer()
    {
        // The other end of the serial port, as a switch on an adapter would be.
        const int port = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
        QVERIFY(port >= 0 && ::grantpt(port) == 0 && ::unlockpt(port) == 0);
        std::array<char, 128> portName{};
        QCOMPARE(::ptsname_r(port, portName.data(), portName.size()), 0);
        const int otherSide = ::open(portName.data(), O_RDWR | O_NOCTTY | O_CLOEXEC);
        QVERIFY(otherSide >= 0);
        termios raw{};
        QCOMPARE(::tcgetattr(otherSide, &raw), 0);
        ::cfmakeraw(&raw);
        QCOMPARE(::tcsetattr(otherSide, TCSANOW, &raw), 0);

        QVERIFY(env.createVm(u"bridged"_s, {u"--bridge"_s, u"vbr0"_s}).has_value());
        const QString folder = env.folderOf(u"bridged"_s);
        QCOMPARE(env.tool({u"nic"_s, u"add"_s, u"bridged"_s, u"--network"_s, u"lab"_s, u"--host-interface"_s, u"vmhost0"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"nic"_s, u"add"_s, u"bridged"_s, u"--bridge"_s, u"vbr0"_s, u"--model"_s, u"e1000e"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"nic"_s, u"move"_s, u"bridged"_s, u"net2"_s, u"1"_s}).exitCode, 0);
        Result<VmConfig> config = VmStore::load(folder);
        QVERIFY(config.has_value());
        SerialConfig serial;
        serial.id = u"serial1"_s;
        serial.backend = SerialBackend::Host;
        serial.device = QString::fromLocal8Bit(portName.data());
        serial.log = false;
        config->serials.append(serial);
        const Status saved = VmStore::save(folder, *config);
        QVERIFY2(saved.has_value(), qPrintable(saved ? QString() : saved.error().fullText()));

        // The start is refused with the reason until QEMU may use the bridge.
        const KnownVm vm = vmIn(folder);
        QVERIFY(vm.config.has_value());
        QVERIFY(hasProblem(vm, u"bridge"_s));
        // NET-25: "env" stands in for pkexec, because this program is root in its own namespace.
        qputenv("PLASMA_VM_PKEXEC", "env");
        qputenv("PLASMA_VM_SETUP", PVM_SETUP_BINARY);
        const Status allowedNow = HostSetup::allowBridge(u"vbr0"_s);
        QVERIFY2(allowedNow.has_value(), qPrintable(allowedNow ? QString() : allowedNow.error().fullText()));
        QCOMPARE(rules(), "# nothing yet\nallow vbr0\n");
        QVERIFY(!hasProblem(vm, u"bridge"_s));
        QVERIFY(!hasProblem(vm, u"internal-network"_s));
        QVERIFY(!hasProblem(vm, u"serial-port"_s));

        const QString runtimeDir = Paths::runtimeDir(vm.config->uuid).value();
        const QString network = CommandLine::networkSocket(runtimeDir, u"lab"_s);
        QVERIFY(QDir().mkpath(runtimeDir) && QDir().mkpath(QFileInfo(network).path()) && QDir(folder).mkpath(u"logs"_s));
        QProcess networkSwitch;
        startChild(networkSwitch, Paths::switchBinary(), {network, u"--tap"_s, u"vmhost0"_s});
        QTRY_VERIFY(QFileInfo::exists(network));

        // As at a start: the switch makes a socket for each card that asks for one.
        for (const NicConfig &nic : vm.config->nics) {
            if (nic.backend == NicBackend::Internal) {
                QVERIFY(writeFileAtomic(CommandLine::cardRequestFile(runtimeDir, vm.config->uuid, nic), CommandLine::cardRequest(nic.port)).has_value());
                QTRY_VERIFY(QFileInfo::exists(CommandLine::cardSocket(runtimeDir, vm.config->uuid, nic)));
            }
        }

        const LaunchPlan plan = VmControl::launchPlan(vm, runtimeDir);
        QCOMPARE(plan.bridgePorts.size(), 2);
        QVERIFY(writeFileAtomic(LaunchPlan::filePath(runtimeDir), plan.toJson()).has_value());
        QProcess launcher;
        startChild(launcher, Paths::launcherBinary(), {LaunchPlan::filePath(runtimeDir)});
        const QRegularExpression prompt(u"login: "_s);
        QVERIFY(env.waitForLog(u"bridged"_s, prompt, env.bootTimeoutMs()));
        Result<SerialSession> shell = SerialSession::openSocket(runtimeDir + u"/serial0.sock"_s);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        const auto run = [&shell](const QString &text) {
            return shell->run(text).value_or(-1) == 0;
        };

        // The guest finds the cards in the order of the list.
        QString found;
        QCOMPARE(shell->run(u"systemctl stop systemd-networkd.socket systemd-networkd; for d in /sys/bus/pci/devices/*; do cat $d/net/*/address $d/virtio*/net/*/address 2>/dev/null; done"_s, &found).value_or(-1) >= 0, true);
        QStringList macs;
        static const QRegularExpression mac(u"52:54:00(:[0-9a-f]{2}){3}"_s);
        for (const QRegularExpressionMatch &match : mac.globalMatch(found)) {
            macs.append(match.captured());
        }
        QStringList wanted;
        for (const NicConfig &nic : vm.config->nics) {
            wanted.append(nic.mac);
        }
        QCOMPARE(macs, wanted);

        const auto configure = [&](int nic, const QString &name, const QString &address) {
            return run(u"n=$(basename $(dirname $(grep -l %1 /sys/class/net/*/address))); ip link set $n down; ip link set $n name %2; ip addr add %3 dev %2; ip link set %2 up"_s.arg(wanted.at(nic), name, address));
        };
        // Only one card in each subnet, so that every answer went through the card that is meant.
        QVERIFY(configure(1, u"fast"_s, u"10.98.0.2/24"_s));
        QVERIFY(configure(2, u"lab"_s, u"10.97.0.2/24"_s));
        const QString ping = u"ping -c 3 -i 0.3 -W 2 "_s;
        QVERIFY(run(ping + u"10.98.0.1"_s));
        QVERIFY(run(ping + u"10.97.0.1"_s));
        QVERIFY(answers(u"10.98.0.2"_s));
        QVERIFY(answers(u"10.97.0.2"_s));
        QVERIFY(run(u"ip link set fast down"_s) && configure(0, u"intel"_s, u"10.98.0.3/24"_s));
        QVERIFY(run(ping + u"10.98.0.1"_s));
        QVERIFY(answers(u"10.98.0.3"_s));

        // Both directions of the serial port.
        QVERIFY(run(u"stty -F /dev/ttyS1 9600 raw -echo && echo to-the-switch > /dev/ttyS1"_s));
        QByteArray received;
        QVERIFY(::fcntl(port, F_SETFL, O_NONBLOCK) == 0);
        const auto arrived = [&received, port] {
            std::array<char, 64> buffer{};
            const ssize_t count = ::read(port, buffer.data(), buffer.size());
            received.append(buffer.data(), std::max<ssize_t>(count, 0));
            return received.contains("to-the-switch");
        };
        QTRY_VERIFY(arrived());
        QVERIFY(shell->send(u"timeout 20 head -n 1 /dev/ttyS1 > /tmp/line &\n"_s).has_value());
        QVERIFY(run(u"sleep 1"_s));
        const QByteArray line("from-the-switch\n");
        QCOMPARE(::write(port, line.constData(), static_cast<size_t>(line.size())), static_cast<ssize_t>(line.size()));
        QVERIFY(run(u"for i in $(seq 20); do grep -q from-the-switch /tmp/line && break; sleep 0.2; done; grep -q from-the-switch /tmp/line"_s));

        shell->close();
        launcher.terminate();
        QVERIFY(launcher.waitForFinished(20000));
        networkSwitch.terminate();
        QVERIFY(networkSwitch.waitForFinished(5000));
        ::close(otherSide);
        ::close(port);
        // The interfaces of the guest are gone.
        QCOMPARE(QDir(u"/sys/class/net/vbr0/brif"_s).entryList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::System), QStringList());
    }
};

int main(int argc, char *argv[])
{
    if (!qEnvironmentVariableIsSet(InsideVariable) && qEnvironmentVariableIsSet("PVM_TEST_DIR")) {
        // A runtime directory of its own, short enough for the names of sockets.
        QByteArray runtime = qgetenv("XDG_RUNTIME_DIR") + "/pvm-itest-XXXXXX";
        if (::mkdtemp(runtime.data()) == nullptr) {
            return EXIT_FAILURE;
        }
        ::setenv(InsideVariable, runtime.constData(), 1);
        std::vector<char *> arguments;
        for (const char *word : {"unshare", "-U", "-r", "-n", "-m", "/proc/self/exe"}) {
            arguments.push_back(const_cast<char *>(word));
        }
        const QByteArray self = QFile::symLinkTarget(u"/proc/self/exe"_s).toLocal8Bit();
        arguments.back() = const_cast<char *>(self.constData());
        arguments.insert(arguments.end(), argv + 1, argv + argc);
        arguments.push_back(nullptr);
        ::execvp("unshare", arguments.data());
        return EXIT_FAILURE;
    }
    const QString runtime = qEnvironmentVariable(InsideVariable);
    if (!runtime.isEmpty()) {
        qputenv("XDG_RUNTIME_DIR", runtime.toLocal8Bit());
    }
    QCoreApplication app(argc, argv);
    BridgeITest test;
    const int result = QTest::qExec(&test, argc, argv);
    if (!runtime.isEmpty()) {
        QDir(runtime).removeRecursively();
    }
    return result;
}

#include "bridgeitest.moc"
