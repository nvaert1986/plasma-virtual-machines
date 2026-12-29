// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests for networking and storage (plan section 8, scenarios 10 to 12).

#include "itestsupport.h"
#include "lifecycle/usage.h"
#include "qemu/commandline.h"
#include "qmp/qmpclient.h"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QNetworkInterface>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

#include <vector>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

const QRegularExpression LoginPrompt(u"login: "_s);

/// A free TCP port on the loopback interface. The port is released again, so another
/// program could take it before it is used; the tests run serially to keep that unlikely.
quint16 freeLoopbackPort()
{
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) {
        return 0;
    }
    return server.serverPort();
}

/// Snapshot of the host's interfaces, addresses and routes-relevant state.
QString hostNetworkState()
{
    QString text;
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &interface : interfaces) {
        text += interface.name() + u' ' + QString::number((interface.flags() & ~QNetworkInterface::InterfaceFlags(QNetworkInterface::IsRunning)).toInt()) + u'\n';
        const QList<QNetworkAddressEntry> entries = interface.addressEntries();
        for (const QNetworkAddressEntry &entry : entries) {
            // Temporary IPv6 addresses come and go on their own.
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol) {
                text += u"  "_s + entry.ip().toString() + u'/' + QString::number(entry.prefixLength()) + u'\n';
            }
        }
    }
    return text;
}

} // namespace

class NetworkITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();
    quint16 m_forwardPort = 0;
    QString m_hostStateBefore;

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
        m_hostStateBefore = hostNetworkState();
        m_forwardPort = freeLoopbackPort();
        QVERIFY(m_forwardPort != 0);
        QVERIFY(env.createVm(u"net"_s).has_value());
        QCOMPARE(env.tool({u"nic"_s, u"forward"_s, u"add"_s, u"net"_s, u"net0"_s, u"tcp:%1:7777"_s.arg(m_forwardPort)}).exitCode, 0);
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // Scenario 10 (NET-2, NET-3).
    void natNetworking()
    {
        const Outcome started = env.tool({u"start"_s, u"net"_s});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(env.waitForLog(u"net"_s, LoginPrompt, env.bootTimeoutMs()));
        Result<SerialSession> session = SerialSession::open(u"net"_s);
        QVERIFY2(session.has_value(), qPrintable(session ? QString() : session.error().fullText()));
        QString output;

        // The guest got an address and a default route by DHCP.
        const QDeadlineTimer dhcpDeadline(60000);
        int haveRoute = 1;
        while (haveRoute != 0 && !dhcpDeadline.hasExpired()) {
            haveRoute = session->run(u"ip -4 route show default | grep -q via"_s).value_or(1);
            if (haveRoute != 0) {
                QTest::qWait(1000);
            }
        }
        QCOMPARE(haveRoute, 0);
        QCOMPARE(session->run(u"ip -4 -o addr show scope global | grep -q inet"_s).value_or(-1), 0);

        // Guest to host: a listener on the host's loopback is reached through the
        // guest's gateway address.
        QTcpServer hostServer;
        QVERIFY(hostServer.listen(QHostAddress::LocalHost, 0));
        const QString connectCommand =
            u"GW=$(ip -4 route show default | awk '{print $3; exit}'); exec 3<>/dev/tcp/$GW/%1 && echo from-guest >&3 && exec 3>&-"_s.arg(hostServer.serverPort());
        QVERIFY(session->send(connectCommand + u"\n"_s).has_value());
        QVERIFY2(hostServer.waitForNewConnection(30000), "the guest could not reach a service on the host");
        QTcpSocket *fromGuest = hostServer.nextPendingConnection();
        QVERIFY(fromGuest != nullptr);
        QVERIFY(fromGuest->waitForReadyRead(10000) || fromGuest->bytesAvailable() > 0);
        QCOMPARE(fromGuest->readAll().trimmed(), QByteArray("from-guest"));
        QCOMPARE(session->run(u"true"_s).value_or(-1), 0);

        // Host to guest: the forwarded port reaches a listener in the guest.
        QCOMPARE(session->run(u"command -v systemd-socket-activate >/dev/null"_s, &output).value_or(-1), 0);
        QVERIFY(session->send(u"systemd-socket-activate -l 7777 --inetd -a /bin/cat >/dev/null 2>&1 &\n"_s).has_value());
        QCOMPARE(session->run(u"sleep 2"_s).value_or(-1), 0);
        QTcpSocket toGuest;
        toGuest.connectToHost(QHostAddress::LocalHost, m_forwardPort);
        QVERIFY2(toGuest.waitForConnected(10000), "the forwarded port does not accept connections");
        toGuest.write("through-the-forward\n");
        QVERIFY(toGuest.waitForBytesWritten(5000));
        QByteArray echoed;
        const QDeadlineTimer echoDeadline(15000);
        while (!echoed.contains('\n') && !echoDeadline.hasExpired()) {
            if (toGuest.waitForReadyRead(1000)) {
                echoed += toGuest.readAll();
            }
        }
        QCOMPARE(echoed.trimmed(), QByteArray("through-the-forward"));

        // NET-2: the host's interfaces and addresses are exactly as they were.
        QCOMPARE(hostNetworkState(), m_hostStateBefore);

        session->close();
        QCOMPARE(env.tool({u"stop"_s, u"net"_s}).exitCode, 0);
        QCOMPARE(hostNetworkState(), m_hostStateBefore);
    }

    // Scenario 11 (NET-3, NET-4, LIFE-4).
    void forwardPortInUse()
    {
        QTcpServer blocker;
        QVERIFY(blocker.listen(QHostAddress::LocalHost, m_forwardPort));
        const Outcome started = env.tool({u"start"_s, u"net"_s});
        QVERIFY(started.exitCode != 0);
        // The message names the helper and carries its reason.
        QVERIFY2(started.err.contains(u"passt"_s), qPrintable(started.err));
        QVERIFY2(started.err.contains(QString::number(m_forwardPort)), qPrintable(started.err));
        QCOMPARE(env.state(u"net"_s), u"stopped"_s);
        // Nothing is left behind by the failed start.
        QVERIFY(!QFile::exists(env.runtimeDir(u"net"_s)));
    }

    void passtMissing()
    {
        const Outcome started = env.tool({u"start"_s, u"net"_s}, 60000, {{u"PLASMA_VM_PASST"_s, u"/nonexistent/passt"_s}});
        QCOMPARE(started.exitCode, 5);
        QVERIFY2(started.err.contains(u"passt"_s), qPrintable(started.err));
        QCOMPARE(env.state(u"net"_s), u"stopped"_s);
    }

    // Scenario 12 (CHK-3): two VMs must not write one image.
    void sharedImageIsRefused()
    {
        QVERIFY(env.createVm(u"twin"_s).has_value());
        QCOMPARE(env.tool({u"disk"_s, u"add"_s, u"twin"_s, u"--file"_s, env.overlayOf(u"net"_s)}).exitCode, 0);
        const Outcome started = env.tool({u"start"_s, u"twin"_s});
        QCOMPARE(started.exitCode, 5);
        QVERIFY2(started.err.contains(u"net"_s), qPrintable(started.err));
        QCOMPARE(env.tool({u"start"_s, u"net"_s}).exitCode, 5);

        // QEMU's own lock is the second line of defence: with the configuration check
        // out of the way (read-only on one side only is still refused by the check, so
        // remove the disk and run two VMs normally).
        QCOMPARE(env.tool({u"disk"_s, u"remove"_s, u"twin"_s, u"disk1"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"start"_s, u"net"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"start"_s, u"twin"_s}).exitCode, 0);
        QCOMPARE(env.state(u"net"_s), u"running"_s);
        QCOMPARE(env.state(u"twin"_s), u"running"_s);
        QCOMPARE(env.tool({u"stop"_s, u"net"_s, u"--force"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"stop"_s, u"twin"_s, u"--force"_s}).exitCode, 0);
    }

    // NET-28, NET-29: a capture starts and stops while the VM runs, and ends at its largest size.
    void capture()
    {
        const QString name = u"captured"_s;
        const Status created = env.createVm(name, {});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QVERIFY(env.tool({u"capture"_s, u"start"_s, name, u"net0"_s}).exitCode != 0);
        const Outcome started = env.tool({u"start"_s, name});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(env.waitForLog(name, LoginPrompt, env.bootTimeoutMs()));
        Result<SerialSession> shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        const auto send = [&shell](int kib) {
            // To the discard port of the gateway. Nobody has to answer.
            const QString command = u"g=$(ip route | sed -n 's/^default via \\([^ ]*\\).*/\\1/p' | head -1); bash -c \"for i in \\$(seq %1); do head -c 1024 /dev/zero > /dev/udp/$g/9; done\" 2>/dev/null; true"_s;
            return shell->run(command.arg(kib)).value_or(-1) == 0;
        };
        const auto captures = [this, &name] {
            return env.tool({u"capture"_s, u"list"_s, name, u"--json"_s}).json().value("captures"_L1).toArray();
        };

        const QString file = env.folderOf(name) + u"/my captures, all/one.pcap"_s;
        const Outcome first = env.tool({u"capture"_s, u"start"_s, name, u"net0"_s, u"--file"_s, file});
        QVERIFY2(first.exitCode == 0, qPrintable(first.err));
        QVERIFY(env.tool({u"capture"_s, u"start"_s, name, u"net0"_s}).exitCode != 0);
        QCOMPARE(captures().size(), 1);
        QVERIFY(captures().at(0).toObject().value("active"_L1).toBool());
        QVERIFY(send(50));
        QTRY_VERIFY(QFileInfo(file).size() > 50LL * 1024);
        QVERIFY(!(QFile::permissions(file) & (QFile::ReadGroup | QFile::ReadOther)));
        QFile content(file);
        QVERIFY(content.open(QIODevice::ReadOnly));
        QCOMPARE(content.read(4).toHex(), "d4c3b2a1");
        QCOMPARE(env.tool({u"capture"_s, u"stop"_s, name}).exitCode, 0);
        QVERIFY(captures().isEmpty());
        const qint64 size = QFileInfo(file).size();
        QVERIFY(send(20));
        QTest::qWait(500);
        QCOMPARE(QFileInfo(file).size(), size);
        // A file that is there is never written over.
        QVERIFY(env.tool({u"capture"_s, u"start"_s, name, u"net0"_s, u"--file"_s, file}).exitCode != 0);
        QCOMPARE(QFileInfo(file).size(), size);

        QCOMPARE(env.tool({u"capture"_s, u"start"_s, name, u"net0"_s, u"--max-size"_s, u"1M"_s}).exitCode, 0);
        QVERIFY(send(1200));
        QTRY_VERIFY(!captures().at(0).toObject().value("active"_L1).toBool());
        QVERIFY(!captures().at(0).toObject().value("ended"_L1).toString().isEmpty());
        const QString second = captures().at(0).toObject().value("file"_L1).toString();
        const qint64 atEnd = QFileInfo(second).size();
        QVERIFY(atEnd >= 1024LL * 1024);
        QVERIFY(send(20));
        QTest::qWait(500);
        QCOMPARE(QFileInfo(second).size(), atEnd);

        // Something else keeps QEMU busy for longer than the tool waits, such as a snapshot: the capture is not
        // called ended while it goes on, and it does end after that.
        QCOMPARE(env.tool({u"capture"_s, u"start"_s, name, u"net0"_s}).exitCode, 0);
        {
            const Result<QmpClient> busy = QmpClient::connectLocked(CommandLine::controlMonitorSocket(env.runtimeDir(name)), 10000);
            QVERIFY(busy.has_value());
            QVERIFY(env.tool({u"capture"_s, u"stop"_s, name}).exitCode != 0);
            QCOMPARE(captures().size(), 1);
        }
        QCOMPARE(env.tool({u"capture"_s, u"stop"_s, name}).exitCode, 0);
        QVERIFY(captures().isEmpty());

        // It does not go on in a new start.
        QCOMPARE(env.tool({u"capture"_s, u"start"_s, name, u"net0"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"start"_s, name}).exitCode, 0);
        QVERIFY(captures().isEmpty());
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
    }

    // NET-15 to NET-19, NIC-13, TST-19: two guests in an internal network that nothing else uses.
    void internalNetwork()
    {
        const QString network = u"itest%1"_s.arg(QCoreApplication::applicationPid());
        const QStringList names{u"lab-a"_s, u"lab-b"_s};
        std::vector<SerialSession> shells;
        for (const QString &name : names) {
            const Status created = env.createVm(name, {u"--network"_s, network});
            QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
            if (name == names.at(1)) {
                QCOMPARE(env.tool({u"nic"_s, u"add"_s, name, u"--network"_s, network, u"--vlan"_s, u"30"_s}).exitCode, 0);
            }
            const Outcome started = env.tool({u"start"_s, name});
            QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        }
        const auto networks = [this] {
            return env.tool({u"network"_s, u"list"_s, u"--json"_s}).json().value("networks"_L1).toArray().at(0).toObject();
        };
        QCOMPARE(networks().value("name"_L1).toString(), network);
        QVERIFY(networks().value("active"_L1).toBool());
        for (const QString &name : names) {
            QVERIFY(env.waitForLog(name, LoginPrompt, env.bootTimeoutMs()));
            Result<SerialSession> shell = SerialSession::open(name);
            QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
            shells.push_back(std::move(*shell));
        }
        const auto run = [&shells](std::size_t guest, const QString &command) {
            QString output;
            const Result<int> code = shells.at(guest).run(command, &output);
            return code && *code == 0;
        };
        for (const std::size_t guest : {0UL, 1UL}) {
            const QString last = QString::number(guest + 1);
            QVERIFY(run(guest, u"systemctl stop systemd-networkd.socket systemd-networkd; n=$(ls /sys/class/net | grep -v lo | head -1); ip link set $n name lan 2>/dev/null || (ip link set $n down; ip link set $n name lan); ip link set lan mtu 9000 up"_s));
            QVERIFY(run(guest, u"ip addr add 10.99.0."_s + last + u"/24 dev lan && ip link add link lan name lan.20 type vlan id 20 && ip link set lan.20 up && ip addr add 10.99.20."_s + last + u"/24 dev lan.20"_s));
        }
        const QString ping = u"ping -c 3 -i 0.2 -W 2 "_s;
        QVERIFY(run(0, ping + u"10.99.0.2"_s));
        QVERIFY(run(0, ping + u"-M do -s 8900 10.99.0.2"_s));
        QVERIFY(run(1, ping + u"-M do -s 8900 10.99.20.1"_s));
        // USE-5: what the graphs show. Three echoes of 8900 bytes went there and back twice.
        const QUuid number(env.tool({u"status"_s, names.at(0), u"--json"_s}).json().value("uuid"_L1).toString());
        qputenv("PLASMA_VM_UNIT_PREFIX", env.toolEnvironment().value(u"PLASMA_VM_UNIT_PREFIX"_s).toUtf8());
        const Result<Usage::Counters> used = Usage::read(number);
        qunsetenv("PLASMA_VM_UNIT_PREFIX");
        QVERIFY2(used.has_value(), qPrintable(used ? QString() : used.error().fullText()));
        QVERIFY(used->cpuMicroseconds > 1'000'000 && used->memoryBytes > 64LL * 1024 * 1024);
        QVERIFY(!used->uncountedCards);
        const Usage::Traffic traffic = used->network.value(u"net0"_s);
        QVERIFY2(traffic.in > 50'000 && traffic.out > 50'000, qPrintable(u"%1 %2"_s.arg(traffic.in).arg(traffic.out)));
        // NET-24: the second card of the second guest is in VLAN 30 and knows nothing of tags.
        QVERIFY(run(0, u"ip link add link lan name lan.30 type vlan id 30 && ip link set lan.30 up && ip addr add 10.99.30.1/24 dev lan.30"_s));
        QVERIFY(run(1, u"n=$(ls /sys/class/net | grep -v -e lo -e lan | head -1); ip link set $n mtu 9000 up && ip addr add 10.99.30.2/24 dev $n"_s));
        QVERIFY(run(0, ping + u"10.99.30.2"_s));
        QVERIFY(run(1, ping + u"-M do -s 8900 10.99.30.1"_s));
        // There is no way out, and no server that hands out addresses.
        QVERIFY(!run(0, u"ping -c 1 -W 1 1.1.1.1"_s));

        // NET-31: a bad cable, while the guests run. The delay counts on the way there and back.
        const QString otherVm = names.at(1);
        const auto change = [this, &otherVm](const QStringList &options) {
            const Outcome changed = env.tool(QStringList{u"nic"_s, options.at(0), otherVm} + options.mid(1));
            return changed.exitCode == 0 && !changed.out.contains(u"next start"_s) && !changed.err.contains(u"next start"_s);
        };
        const auto works = [&run](const QString &address) {
            return run(0, u"for i in $(seq 10); do ping -c 1 -W 1 %1 && break; done; ping -c 1 -W 2 %1"_s.arg(address));
        };
        const auto isSilent = [&run](const QString &address) {
            return run(0, u"for i in $(seq 10); do ping -c 1 -W 1 %1 || break; done; ! ping -c 2 -i 0.2 -W 1 %1"_s.arg(address));
        };
        QVERIFY(change({u"quality"_s, u"net0"_s, u"--delay"_s, u"150"_s}));
        QVERIFY(run(0, u"sleep 1; t=$(ping -c 3 -i 0.5 10.99.0.2 | sed -n 's|^rtt[^=]*= \\([0-9]*\\).*|\\1|p'); [ \"$t\" -ge 300 ]"_s));
        QVERIFY(change({u"quality"_s, u"net0"_s, u"--loss"_s, u"100"_s, u"--direction"_s, u"to-guest"_s}));
        QVERIFY(isSilent(u"10.99.0.2"_s));
        QVERIFY(change({u"quality"_s, u"net0"_s}));
        QVERIFY(works(u"10.99.0.2"_s));

        // NET-34: a trunk. The guest keeps its card and its addresses, and only the chosen VLANs pass.
        QVERIFY(change({u"connect"_s, u"net0"_s, u"--network"_s, network, u"--trunk"_s, u"10,20"_s}));
        QVERIFY(isSilent(u"10.99.0.2"_s));
        QVERIFY(works(u"10.99.20.2"_s));
        QVERIFY(change({u"connect"_s, u"net0"_s, u"--network"_s, network, u"--trunk"_s, u"30-40"_s}));
        QVERIFY(isSilent(u"10.99.20.2"_s));
        QVERIFY(change({u"connect"_s, u"net0"_s, u"--network"_s, network}));
        QVERIFY(works(u"10.99.0.2"_s) && works(u"10.99.20.2"_s));

        // NET-33: the second card gets a copy of what the first guest sends and gets.
        QVERIFY(change({u"connect"_s, u"net1"_s, u"--network"_s, network, u"--mirror"_s, names.at(0) + u":net0"_s}));
        QVERIFY(isSilent(u"10.99.30.2"_s));
        const QString count = u"n=$(ls /sys/class/net | grep -v -e lo -e lan | head -1); ip link set $n promisc on; "_s;
        QVERIFY(run(1, count + u"cat /sys/class/net/$n/statistics/rx_packets > /tmp/before"_s));
        QVERIFY(run(0, u"ping -c 10 -i 0.2 -W 2 10.99.20.2"_s));
        QVERIFY(run(1, count + u"sleep 1; [ $(($(cat /sys/class/net/$n/statistics/rx_packets) - $(cat /tmp/before))) -ge 20 ]"_s));
        QVERIFY(change({u"connect"_s, u"net1"_s, u"--network"_s, network, u"--vlan"_s, u"30"_s}));
        QVERIFY(works(u"10.99.30.2"_s));

        // The cable, while the guest runs.
        QCOMPARE(env.tool({u"nic"_s, u"cable"_s, names.at(1), u"net0"_s, u"out"_s}).exitCode, 0);
        QVERIFY(run(1, u"for i in $(seq 20); do [ $(cat /sys/class/net/lan/carrier) = 0 ] && break; sleep 0.2; done; [ $(cat /sys/class/net/lan/carrier) = 0 ]"_s));
        QVERIFY(!run(0, u"ping -c 1 -W 1 10.99.0.2"_s));
        QCOMPARE(env.tool({u"nic"_s, u"cable"_s, names.at(1), u"net0"_s, u"in"_s}).exitCode, 0);
        QVERIFY(run(0, u"for i in $(seq 20); do ping -c 1 -W 1 10.99.0.2 && break; done"_s));

        // A switch that ends unexpectedly comes back, and the guests connect again.
        const QString unit = env.unitName(names.at(0)).replace(env.uuid(names.at(0)), u"net-"_s + network);
        QCOMPARE(QProcess::execute(u"systemctl"_s, {u"--user"_s, u"kill"_s, u"--signal=KILL"_s, unit}), 0);
        QVERIFY(run(0, u"for i in $(seq 30); do ping -c 1 -W 1 10.99.0.2 && break; done; ping -c 1 -W 1 10.99.0.2"_s));
        QVERIFY(run(0, u"for i in $(seq 30); do ping -c 1 -W 1 10.99.30.2 && break; done; ping -c 1 -W 1 10.99.30.2"_s));

        // It ends with the last virtual machine, not with the first.
        shells.clear();
        QCOMPARE(env.tool({u"stop"_s, names.at(0), u"--force"_s}).exitCode, 0);
        QTest::qWait(500);
        QVERIFY(networks().value("active"_L1).toBool());
        QCOMPARE(env.tool({u"stop"_s, names.at(1), u"--force"_s}).exitCode, 0);
        QTRY_VERIFY(!networks().value("active"_L1).toBool());

        // A cable that is out before the start is out in the guest.
        QCOMPARE(env.tool({u"nic"_s, u"cable"_s, names.at(1), u"net0"_s, u"out"_s}).exitCode, 0);
        const Outcome again = env.tool({u"start"_s, names.at(1)});
        QVERIFY2(again.exitCode == 0, qPrintable(again.err));
        QVERIFY(env.waitForLog(names.at(1), LoginPrompt, env.bootTimeoutMs()));
        Result<SerialSession> shell = SerialSession::open(names.at(1));
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(shell->run(u"n=$(ls /sys/class/net | grep -v lo | head -1); ip link set $n up; sleep 1; [ $(cat /sys/class/net/$n/carrier) = 0 ]"_s).value_or(-1), 0);
    }
};

QTEST_GUILESS_MAIN(NetworkITest)

#include "networkitest.moc"
