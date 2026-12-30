// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests of the options that few virtual machines need: specification 009, section 3.1.

#include "itestsupport.h"

#include "config/vmstore.h"
#include "lifecycle/vmmonitor.h"
#include "qemu/commandline.h"
#include "qmp/qmpclient.h"
#include "qmp/qmpsession.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTest>

#include <array>
#include <linux/vm_sockets.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

class SpecialistITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

    static QString why(const Outcome &outcome)
    {
        return outcome.out + outcome.err;
    }

    static QStringList chipset(const QString &name)
    {
        return name == u"i440fx"_s ? QStringList{u"--machine"_s, u"i440fx"_s, u"--disk-bus"_s, u"virtio-blk"_s} : QStringList();
    }

    void set(const QString &name, const QList<std::pair<QString, QString>> &settings)
    {
        for (const auto &[key, value] : settings) {
            const Outcome changed = env.tool({u"set"_s, name, key, value});
            QVERIFY2(changed.exitCode == 0, qPrintable(key + u": "_s + why(changed)));
        }
    }

    Result<SerialSession> boot(const QString &name)
    {
        const Outcome started = env.tool({u"start"_s, name});
        if (started.exitCode != 0) {
            return fail(ErrorCode::Failure, u"start failed"_s, {started.err});
        }
        if (!env.waitForLog(name, QRegularExpression(u"login: "_s), env.bootTimeoutMs())) {
            return fail(ErrorCode::Timeout, u"no login prompt"_s);
        }
        return SerialSession::open(name);
    }

    QString unitProperty(const QString &name, const QString &property) const
    {
        QProcess show;
        show.start(u"systemctl"_s, {u"--user"_s, u"show"_s, u"--value"_s, u"-p"_s, property, env.unitName(name)});
        return show.waitForFinished() ? QString::fromLatin1(show.readAllStandardOutput()).trimmed() : QString();
    }

    QString generationOf(const QString &name) const
    {
        Result<QmpClient> client = QmpClient::connectLocked(CommandLine::controlMonitorSocket(env.runtimeDir(name)), 10000);
        const Result<QJsonValue> reply = client ? client->execute(u"query-vm-generation-id"_s) : Result<QJsonValue>(fail(client.error()));
        return reply ? reply->toObject().value("guid"_L1).toString() : reply.error().fullText();
    }

    /// A vsock socket of this computer, or -1. Nothing waits longer than some seconds.
    static int vsockSocket()
    {
        const int socket = ::socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
        const timeval limit = {.tv_sec = 10, .tv_usec = 0};
        ::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
        ::setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
        return socket;
    }

    static sockaddr_vm vsockAddress(unsigned number, unsigned port)
    {
        sockaddr_vm address = {};
        address.svm_family = AF_VSOCK;
        address.svm_cid = number;
        address.svm_port = port;
        return address;
    }

    static QByteArray readAll(int socket)
    {
        QByteArray all;
        std::array<char, 65536> part = {};
        for (ssize_t length = 0; (length = ::read(socket, part.data(), part.size())) > 0;) {
            all.append(part.data(), length);
        }
        return all;
    }

    /// Sends @p text to a guest and returns what it answers, or an empty text.
    static QByteArray askGuest(qint64 number, const QByteArray &text)
    {
        const int socket = vsockSocket();
        if (socket < 0) {
            return {};
        }
        const sockaddr_vm address = vsockAddress(static_cast<unsigned>(number), VsockPort);
        QByteArray answer;
        if (::connect(socket, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0) {
            qsizetype sent = 0;
            for (ssize_t length = 0; sent < text.size() && (length = ::write(socket, text.constData() + sent, static_cast<size_t>(text.size() - sent))) > 0;) {
                sent += length;
            }
            ::shutdown(socket, SHUT_WR);
            answer = readAll(socket);
        }
        ::close(socket);
        return answer;
    }

    /// Starts a program in the guest that answers on vsock with @p name, the number the guest has itself, and
    /// the text it got. It also starts after a restart of the guest.
    static bool answerOnVsock(SerialSession &shell, const QString &name)
    {
        const QString service = uR"(cat > /root/answer.py <<'END'
import fcntl, socket, struct, sys
with open("/dev/vsock", "rb") as device:
    number = struct.unpack("I", fcntl.ioctl(device, 0x7B9, b"\0" * 4))[0]
server = socket.socket(socket.AF_VSOCK, socket.SOCK_STREAM)
server.bind((socket.VMADDR_CID_ANY, 47001))
server.listen()
while True:
    client = server.accept()[0]
    text = b"".join(iter(lambda: client.recv(65536), b""))
    client.sendall(f"{sys.argv[1]} {number} ".encode() + text)
    client.close()
END
cat > /etc/systemd/system/answer.service <<'END'
[Service]
ExecStart=python3 /root/answer.py %1
Restart=on-failure
[Install]
WantedBy=multi-user.target
END
systemctl enable --now answer.service && sync)"_s;
        const Result<int> started = shell.run(service.arg(name));
        return started && *started == 0;
    }

    qint64 vsockNumber(const QString &name) const
    {
        const auto config = VmStore::load(env.folderOf(name));
        return config ? config->vsock.number : -1;
    }

    static constexpr unsigned VsockPort = 47001;

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
    }

    void cleanup()
    {
        env.stopAll();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // ADV-2, ADV-5, ADV-6, ADV-7, ADV-9.
    void options_data()
    {
        QTest::addColumn<QString>("machine");
        QTest::addColumn<QString>("iommu");
        QTest::newRow("intel") << u"q35"_s << u"intel"_s;
        QTest::newRow("virtio") << u"q35"_s << u"virtio"_s;
        QTest::newRow("i440fx") << u"i440fx"_s << u"none"_s;
    }

    void options()
    {
        QFETCH(QString, machine);
        QFETCH(QString, iommu);
        const QString name = u"special-"_s + QString::fromLatin1(QTest::currentDataTag());
        const Status created = env.createVm(name, chipset(machine));
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        if (iommu == u"virtio"_s) {
            // The disk waits for the driver of this IOMMU, so Linux needs it in its initramfs.
            Result<SerialSession> before = boot(name);
            QVERIFY2(before.has_value(), qPrintable(before ? QString() : before.error().fullText()));
            QString found;
            QCOMPARE(*before->run(u"modinfo -F filename virtio_iommu; lsinitramfs /boot/initrd.img-$(uname -r) | grep -c virtio.iommu; true"_s, &found), 0);
            qInfo().noquote() << "virtio_iommu, and how often it is in the initramfs:" << found.simplified();
            constexpr int UpdateMs = 600000;
            QCOMPARE(*before->run(u"echo virtio_iommu >> /etc/initramfs-tools/modules && update-initramfs -u && sync"_s, &found, UpdateMs), 0);
            before->close();
            env.stopAll();
        }
        set(name, {{u"iommu"_s, iommu}, {u"cpu-functions"_s, u"aes=off"_s}, {u"cpu-limit"_s, u"2"_s}, {u"host-cpus"_s, u"0-1"_s},
                   {u"smbios-manufacturer"_s, u"Example, Inc."_s}, {u"smbios-serial"_s, u"S/N 1"_s}});
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"grep -q sse2 /proc/cpuinfo && ! grep -qw aes /proc/cpuinfo"_s), 0);
        QCOMPARE(*shell->run(u"[ \"$(cat /sys/class/dmi/id/sys_vendor)\" = 'Example, Inc.' ] && [ \"$(cat /sys/class/dmi/id/product_serial)\" = 'S/N 1' ]"_s), 0);
        QString output;
        if (iommu != u"none"_s) {
            // Linux only uses the one of Intel when it is told to.
            QCOMPARE(*shell->run(iommu == u"intel"_s ? u"[ -e /sys/firmware/acpi/tables/DMAR ] && dmesg | grep DMAR"_s : u"ls /sys/class/iommu | grep ."_s, &output), 0);
            qInfo().noquote() << output.simplified();
        }
        QCOMPARE(*shell->run(u"dd if=/dev/urandom of=/root/big bs=1M count=20 conv=fsync status=none && cksum /root/big > /dev/null"_s), 0);
        shell->close();

        QCOMPARE(unitProperty(name, u"CPUQuotaPerSecUSec"_s), u"2s"_s);
        QCOMPARE(unitProperty(name, u"CPUAffinity"_s), u"0-1"_s);
        QProcess affinity;
        affinity.start(u"taskset"_s, {u"-a"_s, u"-c"_s, u"-p"_s, unitProperty(name, u"MainPID"_s)});
        QVERIFY(affinity.waitForFinished());
        const QStringList threads = QString::fromLatin1(affinity.readAllStandardOutput()).split(u'\n', Qt::SkipEmptyParts);
        QVERIFY(threads.size() > 2);
        for (const QString &thread : threads) {
            QVERIFY2(thread.endsWith(u": 0,1"_s), qPrintable(thread));
        }
        // The limit changes at once, the processors at the next start.
        Outcome changed = env.tool({u"set"_s, name, u"cpu-limit"_s, u"1.5"_s});
        QVERIFY2(changed.exitCode == 0 && !changed.out.contains(u"next start"_s), qPrintable(why(changed)));
        QCOMPARE(unitProperty(name, u"CPUQuotaPerSecUSec"_s), u"1.500000s"_s);
        QVERIFY(!env.status(name).value("pendingChanges"_L1).toBool());
        changed = env.tool({u"set"_s, name, u"cpu-limit"_s, u"off"_s});
        QCOMPARE(unitProperty(name, u"CPUQuotaPerSecUSec"_s), u"infinity"_s);
        set(name, {{u"host-cpus"_s, u"all"_s}});
        QVERIFY(env.status(name).value("pendingChanges"_L1).toBool());
    }

    // ADV-8.
    void watchdog_data()
    {
        QTest::addColumn<QString>("machine");
        QTest::addColumn<QString>("action");
        QTest::newRow("q35-poweroff") << u"q35"_s << u"poweroff"_s;
        // The chipset of these versions ignores its watchdog by itself.
        QTest::newRow("q35-old-reset") << u"q35"_s << u"reset"_s;
        QTest::newRow("q35-report") << u"q35"_s << u"report"_s;
        QTest::newRow("i440fx-pause") << u"i440fx"_s << u"pause"_s;
        QTest::newRow("i440fx-reset") << u"i440fx"_s << u"reset"_s;
    }

    void watchdog()
    {
        QFETCH(QString, machine);
        QFETCH(QString, action);
        const QString name = u"dog-"_s + QString::fromLatin1(QTest::currentDataTag());
        const Status created = env.createVm(name, chipset(machine));
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        set(name, {{u"watchdog"_s, action}});
        if (name.contains("-old-"_L1)) {
            set(name, {{u"machine-version"_s, u"pc-q35-7.2"_s}});
        }
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));

        QmpSession session(CommandLine::sessionMonitorSocket(env.runtimeDir(name)));
        QStringList actions;
        connect(&session, &QmpSession::eventReceived, this, [&actions](const QString &event, const QJsonObject &data) {
            if (event == u"WATCHDOG"_s) {
                actions.append(data.value("action"_L1).toString());
            }
        });
        QSignalSpy ready(&session, &QmpSession::ready);
        session.start();
        QTRY_VERIFY_WITH_TIMEOUT(ready.size() == 1, 10000);

        const QString driver = machine == u"i440fx"_s ? u"i6300esb"_s : u"iTCO_wdt"_s;
        QCOMPARE(*shell->run(u"modprobe -r %1 2> /dev/null; modprobe %1 heartbeat=5 && for i in $(seq 40); do [ -c /dev/watchdog0 ] && break; sleep 0.5; done; [ -c /dev/watchdog0 ]"_s.arg(driver)), 0);
        // Somebody opens it, and then never writes to it again.
        QVERIFY(shell->send(u"sleep 1000 > /dev/watchdog0 &\n"_s).has_value());
        shell->close();
        QTRY_VERIFY_WITH_TIMEOUT(!actions.isEmpty(), 120000);
        QCOMPARE(actions.constFirst(), action == u"report"_s ? u"none"_s : action);
        QVERIFY(VmMonitor::watchdogText(actions.constFirst()).contains(u"watchdog"_s));
        if (action == u"poweroff"_s) {
            QVERIFY(env.waitForState(name, u"stopped"_s, 60000));
        } else if (action == u"pause"_s) {
            QVERIFY(env.waitForState(name, u"paused"_s, 30000));
            QCOMPARE(env.tool({u"resume"_s, name}).exitCode, 0);
        } else {
            QCOMPARE(env.state(name), u"running"_s);
        }
    }

    // ADV-10.
    void generation()
    {
        const QString name = u"generation"_s;
        const Status created = env.createVm(name);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        set(name, {{u"generation-id"_s, u"on"_s}});
        const auto stored = [this, &name] {
            return VmStore::load(env.folderOf(name))->machine.generationId.value_or(QUuid()).toString(QUuid::WithoutBraces);
        };
        const QString first = stored();
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        shell->close();
        QCOMPARE(generationOf(name), first);
        QCOMPARE(env.tool({u"snapshot"_s, u"take"_s, name, u"Live"_s, u"--state"_s}).exitCode, 0);
        QCOMPARE(stored(), first);
        const Outcome restored = env.tool({u"snapshot"_s, u"restore"_s, name, u"Live"_s, u"--yes"_s, u"--force"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(why(restored)));
        const QString second = stored();
        QVERIFY(second != first);
        QCOMPARE(generationOf(name), second);
        QVERIFY(!env.status(name).value("pendingChanges"_L1).toBool());
        shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        // Linux makes new random numbers when it notices.
        QString output;
        QVERIFY2(*shell->run(u"for i in $(seq 20); do dmesg | grep -q 'virtual machine fork' && break; sleep 0.5; done; dmesg | grep 'virtual machine fork'"_s, &output) == 0, qPrintable(output));
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        const Result<SerialSession> again = boot(name);
        QVERIFY(again.has_value());
        QCOMPARE(generationOf(name), second);
    }

    // VSK-1.
    void vsock()
    {
        if (::access("/dev/vhost-vsock", R_OK | W_OK) != 0) {
            QSKIP("This computer has no /dev/vhost-vsock.");
        }
        const QStringList names = {u"vsock-a"_s, u"vsock-b"_s};
        for (const QString &name : names) {
            const Status created = env.createVm(name);
            QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
            set(name, {{u"vsock"_s, u"on"_s}});
            QVERIFY(vsockNumber(name) >= 3);
        }
        QVERIFY(vsockNumber(names.first()) != vsockNumber(names.last()));
        for (const QString &name : names) {
            Result<SerialSession> shell = boot(name);
            QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
            QVERIFY(answerOnVsock(*shell, name));
            shell->close();
        }
        const auto hello = [this](const QString &name) {
            return name.toLatin1() + ' ' + QByteArray::number(vsockNumber(name)) + " hello";
        };
        for (const QString &name : names) {
            QTRY_COMPARE_WITH_TIMEOUT(askGuest(vsockNumber(name), "hello"), hello(name), 20000);
        }
        // More than fits in the buffers, there and back.
        const QByteArray much = QByteArray("0123456789abcdef").repeated(qsizetype{512} * 1024);
        QVERIFY(askGuest(vsockNumber(names.first()), much).endsWith(QByteArray(' ' + much)));

        // The other way: this computer is number 2 for the guest.
        const int server = vsockSocket();
        if (server < 0) {
            QFAIL("no vsock socket");
        }
        const sockaddr_vm here = vsockAddress(VMADDR_CID_ANY, VMADDR_PORT_ANY);
        QCOMPARE(::bind(server, reinterpret_cast<const sockaddr *>(&here), sizeof(here)), 0);
        QCOMPARE(::listen(server, 1), 0);
        sockaddr_vm bound = {};
        socklen_t length = sizeof(bound);
        QCOMPARE(::getsockname(server, reinterpret_cast<sockaddr *>(&bound), &length), 0);
        Result<SerialSession> shell = SerialSession::open(names.last());
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        const QString call = u"python3 -c 'import socket; s = socket.socket(socket.AF_VSOCK); s.connect((2, %1)); s.sendall(b\"from the guest\")'"_s;
        QCOMPARE(*shell->run(call.arg(bound.svm_port)), 0);
        sockaddr_vm caller = {};
        length = sizeof(caller);
        const int client = ::accept(server, reinterpret_cast<sockaddr *>(&caller), &length);
        QVERIFY(client >= 0);
        QCOMPARE(readAll(client), "from the guest");
        QCOMPARE(qint64(caller.svm_cid), vsockNumber(names.last()));
        ::close(client);
        ::close(server);
        shell->close();

        // A snapshot with the memory, and back to it.
        QCOMPARE(env.tool({u"snapshot"_s, u"take"_s, names.first(), u"Live"_s, u"--state"_s}).exitCode, 0);
        QCOMPARE(askGuest(vsockNumber(names.first()), "hello"), hello(names.first()));
        const Outcome restored = env.tool({u"snapshot"_s, u"restore"_s, names.first(), u"Live"_s, u"--yes"_s, u"--force"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(why(restored)));
        QTRY_COMPARE_WITH_TIMEOUT(askGuest(vsockNumber(names.first()), "hello"), hello(names.first()), 20000);
        QCOMPARE(askGuest(vsockNumber(names.last()), "hello"), hello(names.last()));

        // Two with the same number cannot run together, and the message says what to do.
        QCOMPARE(env.tool({u"stop"_s, names.last(), u"--force"_s}).exitCode, 0);
        const QString taken = QString::number(vsockNumber(names.first()));
        set(names.last(), {{u"vsock"_s, taken}});
        const Outcome refused = env.tool({u"start"_s, names.last()});
        QVERIFY(refused.exitCode != 0);
        QVERIFY2(why(refused).contains(names.first()) && why(refused).contains(taken), qPrintable(why(refused)));
        set(names.last(), {{u"vsock"_s, u"on"_s}});
        QVERIFY(vsockNumber(names.last()) != vsockNumber(names.first()));
        QCOMPARE(env.tool({u"start"_s, names.last()}).exitCode, 0);
    }

    // VSK-1, in daily use: the older chipset, a restart, a pause, a copy, and SSH.
    void vsockDaily()
    {
        if (::access("/dev/vhost-vsock", R_OK | W_OK) != 0) {
            QSKIP("This computer has no /dev/vhost-vsock.");
        }
        const QString name = u"vsock-old"_s;
        const Status created = env.createVm(name, chipset(u"i440fx"_s));
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        set(name, {{u"vsock"_s, u"on"_s}});
        const qint64 number = vsockNumber(name);
        const QByteArray answer = "vsock-old " + QByteArray::number(number) + " hello";
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QVERIFY(answerOnVsock(*shell, name));
        QTRY_COMPARE_WITH_TIMEOUT(askGuest(number, "hello"), answer, 20000);

        // SSH without a network: systemd in the guest listens on port 22 of vsock by itself.
        const QString proxy = u"/usr/lib/systemd/systemd-ssh-proxy"_s;
        if (*shell->run(u"systemctl is-active sshd-vsock.socket"_s) == 0 && QFileInfo::exists(proxy)) {
            const QString key = env.workDir() + u"/vsock-key"_s;
            QCOMPARE(QProcess::execute(u"ssh-keygen"_s, {u"-q"_s, u"-t"_s, u"ed25519"_s, u"-N"_s, QString(), u"-C"_s, u"test"_s, u"-f"_s, key}), 0);
            QFile file(key + u".pub"_s);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QString text = QString::fromLatin1(file.readAll()).trimmed();
            QCOMPARE(*shell->run(u"mkdir -p -m 700 /root/.ssh && echo '%1' > /root/.ssh/authorized_keys"_s.arg(text)), 0);
            QProcess ssh;
            ssh.start(u"ssh"_s,
                      {u"-F"_s, u"none"_s, u"-i"_s, key, u"-o"_s, u"IdentitiesOnly=yes"_s, u"-o"_s, u"BatchMode=yes"_s, u"-o"_s, u"StrictHostKeyChecking=no"_s,
                       u"-o"_s, u"UserKnownHostsFile=/dev/null"_s, u"-o"_s, u"ProxyCommand="_s + proxy + u" %h %p"_s, u"-o"_s, u"ProxyUseFdpass=yes"_s,
                       u"root@vsock/%1"_s.arg(number), u"cat /etc/machine-id"_s});
            QVERIFY(ssh.waitForFinished(30000));
            QString machine;
            QCOMPARE(*shell->run(u"cat /etc/machine-id"_s, &machine), 0);
            const QString seen = QString::fromLatin1(ssh.readAllStandardOutput()).trimmed();
            QVERIFY2(!seen.isEmpty() && machine.contains(seen), ssh.readAllStandardError().constData());
            qInfo() << "SSH over vsock works";
        } else {
            qInfo() << "SSH over vsock was not tried: the guest or this computer has no part for it";
        }

        // Paused it says nothing, and afterwards it goes on.
        QCOMPARE(env.tool({u"pause"_s, name}).exitCode, 0);
        QVERIFY(env.waitForState(name, u"paused"_s, 10000));
        QCOMPARE(askGuest(number, "hello"), QByteArray());
        QCOMPARE(env.tool({u"resume"_s, name}).exitCode, 0);
        QTRY_COMPARE_WITH_TIMEOUT(askGuest(number, "hello"), answer, 20000);

        // The guest restarts by itself.
        QVERIFY(shell->send(u"reboot\n"_s).has_value());
        shell->close();
        QTRY_VERIFY_WITH_TIMEOUT(askGuest(number, "hello") != answer, 30000);
        QTRY_COMPARE_WITH_TIMEOUT(askGuest(number, "hello"), answer, 60000);

        // A copy gets a number of its own, and both run at the same time.
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        const Outcome cloned = env.tool({u"clone"_s, name, u"vsock-copy"_s});
        QVERIFY2(cloned.exitCode == 0, qPrintable(why(cloned)));
        env.adopt(u"vsock-copy"_s);
        const qint64 second = vsockNumber(u"vsock-copy"_s);
        QVERIFY(second >= 3 && second != number);
        for (const QString &one : {name, u"vsock-copy"_s}) {
            const Outcome started = env.tool({u"start"_s, one});
            QVERIFY2(started.exitCode == 0, qPrintable(why(started)));
        }
        QTRY_COMPARE_WITH_TIMEOUT(askGuest(number, "hello"), answer, 60000);
        QTRY_COMPARE_WITH_TIMEOUT(askGuest(second, "hello"), "vsock-old " + QByteArray::number(second) + " hello", 60000);

        // Off: the channel is gone after the next start.
        set(name, {{u"vsock"_s, u"off"_s}});
        QVERIFY(env.status(name).value("pendingChanges"_L1).toBool());
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(askGuest(number, "hello"), QByteArray());
    }
};

QTEST_GUILESS_MAIN(SpecialistITest)

#include "specialistitest.moc"
