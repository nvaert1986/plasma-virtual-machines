// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests of changing the hardware of a running VM (PLUG-1 to PLUG-9).

#include "itestsupport.h"
#include "lifecycle/systemd.h"

#include <QTest>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

class HotplugITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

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

    static QString why(const Outcome &outcome)
    {
        return outcome.out + outcome.err;
    }

    bool isPending(const QString &name)
    {
        return env.status(name).value("pendingChanges"_L1).toBool();
    }

    /// Runs the tool on a running VM. The change has to be complete.
    QString change(const QStringList &arguments)
    {
        const Outcome changed = env.tool(arguments);
        return changed.exitCode == 0 && changed.out.contains(u"In the running VM"_s) && !changed.out.contains(u"next start"_s) ? QString() : why(changed);
    }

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

    // PLUG-2, PLUG-6.
    void disks_data()
    {
        QTest::addColumn<QString>("machine");
        QTest::addColumn<QString>("bus");
        QTest::newRow("q35-virtio") << u"q35"_s << u"virtio-blk"_s;
        QTest::newRow("q35-scsi") << u"q35"_s << u"virtio-scsi"_s;
        QTest::newRow("q35-nvme") << u"q35"_s << u"nvme"_s;
        QTest::newRow("i440fx-virtio") << u"i440fx"_s << u"virtio-blk"_s;
    }

    void disks()
    {
        QFETCH(QString, machine);
        QFETCH(QString, bus);
        const QString name = u"plug-"_s + QString::fromLatin1(QTest::currentDataTag());
        const Status created = env.createVm(name, {u"--machine"_s, machine});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        const QString find = u"d=$(lsblk -dbno NAME,SIZE | awk '$2 == 67108864 {print $1}')"_s;
        const QString appear = u"for i in $(seq 40); do "_s + find + u"; [ -n \"$d\" ] && break; sleep 0.5; done; [ -n \"$d\" ]"_s;
        const QString vanish = u"for i in $(seq 40); do "_s + find + u"; [ -z \"$d\" ] && break; sleep 0.5; done; [ -z \"$d\" ]"_s;
        for (int round = 0; round < 2; ++round) {
            const QString problem = change({u"disk"_s, u"add"_s, name, u"--create"_s, u"64M"_s, u"--bus"_s, bus});
            QVERIFY2(problem.isEmpty(), qPrintable(problem));
            QVERIFY(!isPending(name));
            QCOMPARE(*shell->run(appear), 0);
            QCOMPARE(*shell->run(u"mkfs.ext4 -q /dev/$d && mount /dev/$d /mnt && echo kept > /mnt/mark && umount /mnt"_s), 0);
            if (round == 0) {
                const QString removal = change({u"disk"_s, u"remove"_s, name, u"disk1"_s});
                QVERIFY2(removal.isEmpty(), qPrintable(removal));
                QVERIFY(!isPending(name));
                QCOMPARE(*shell->run(vanish), 0);
                // A guest that hangs after this is reset by its watchdog within a minute.
                QCOMPARE(*shell->run(u"touch /dev/shm/same; sleep 5"_s), 0);
            }
        }
        QString before;
        QCOMPARE(*shell->run(u"readlink -f /sys/block/$d | sed 's/host[0-9]*/host/g;s/target[0-9]*/target/g;s/[0-9]*:0/x:0/3'"_s, &before), 0);
        // The disk that the guest runs from stays until the next start.
        const Outcome refused = env.tool({u"disk"_s, u"remove"_s, name, u"disk0"_s});
        QVERIFY2(refused.exitCode == 0 && refused.out.contains(u"next start"_s), qPrintable(why(refused)));
        QVERIFY(isPending(name));
        QCOMPARE(*shell->run(u"test -e /dev/shm/same && sync"_s), 0);
        shell->close();
    }

    // PLUG-3, PLUG-4, PLUG-9.
    void networkCards_data()
    {
        QTest::addColumn<QString>("machine");
        QTest::addColumn<QString>("model");
        QTest::newRow("q35-virtio") << u"q35"_s << u"virtio-net"_s;
        QTest::newRow("q35-e1000e") << u"q35"_s << u"e1000e"_s;
        QTest::newRow("i440fx-e1000") << u"i440fx"_s << u"e1000"_s;
    }

    void networkCards()
    {
        QFETCH(QString, machine);
        QFETCH(QString, model);
        const QString name = u"plugnet-"_s + QString::fromLatin1(QTest::currentDataTag());
        const Status created = env.createVm(name, {u"--machine"_s, machine});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString problem = change({u"nic"_s, u"add"_s, name, u"--model"_s, model});
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QVERIFY(!isPending(name));
        const QString count = u"for i in $(seq 40); do n=$(ls -d /sys/class/net/*/device | wc -l); [ $n = %1 ] && break; sleep 0.5; done; [ $n = %1 ]"_s;
        QCOMPARE(*shell->run(count.arg(2)), 0);
        const QString addresses = u"for i in $(seq 60); do n=$(ip -4 -o addr show scope global | wc -l); [ $n = %1 ] && break; sleep 0.5; done; ip -o addr; [ $n = %1 ]"_s;
        QString output;
        QVERIFY2(*shell->run(addresses.arg(2), &output) == 0, qPrintable(output));

        // Another network: without NAT the second address goes away, and comes back with it.
        problem = change({u"nic"_s, u"connect"_s, name, u"net1"_s, u"--type"_s, u"internal"_s, u"--network"_s, u"plugtest"_s});
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QVERIFY(!isPending(name));
        QCOMPARE(*shell->run(count.arg(2)), 0);
        QVERIFY2(*shell->run(addresses.arg(1), &output) == 0, qPrintable(output));
        problem = change({u"nic"_s, u"connect"_s, name, u"net1"_s, u"--type"_s, u"passt"_s});
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QVERIFY2(*shell->run(addresses.arg(2), &output) == 0, qPrintable(output));

        problem = change({u"nic"_s, u"remove"_s, name, u"net1"_s});
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QCOMPARE(*shell->run(count.arg(1)), 0);
        problem = change({u"nic"_s, u"add"_s, name, u"--type"_s, u"internal"_s, u"--network"_s, u"plugtest"_s, u"--model"_s, model});
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        problem = change({u"nic"_s, u"add"_s, name, u"--model"_s, model});
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        // Nothing stays behind.
        const QString uuid = env.uuid(name);
        QTRY_VERIFY_WITH_TIMEOUT(units(uuid).isEmpty(), 10000);
        shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(count.arg(3)), 0);
        shell->close();
    }

    // PLUG-7, PLUG-8.
    void processorsAndMemory()
    {
        const QString name = u"plug-cpu"_s;
        const Status created = env.createVm(name, {u"--machine"_s, u"q35"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        for (const QStringList &setting : {QStringList{u"sockets"_s, u"2"_s}, QStringList{u"cores"_s, u"2"_s}, QStringList{u"numa"_s, u"on"_s}, QStringList{u"cpus-in-use"_s, u"1"_s}, QStringList{u"max-memory"_s, u"3G"_s}}) {
            const Outcome set = env.tool(QStringList{u"set"_s, name} + setting);
            QVERIFY2(set.exitCode == 0, qPrintable(why(set)));
        }
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        const QString processors = u"for i in $(seq 40); do for c in /sys/devices/system/cpu/cpu[0-9]*/online; do echo 1 > $c; done 2> /dev/null; [ $(nproc) = %1 ] && break; sleep 0.5; done; nproc; [ $(nproc) = %1 ]"_s;
        QString output;
        QVERIFY2(*shell->run(processors.arg(1), &output) == 0, qPrintable(output));
        // In full emulation Linux says "Allowing 1 present CPUs plus 0 hotplug CPUs" and takes none.
        const bool emulated = env.accel() != u"kvm"_s;
        for (const int number : emulated ? QList<int>() : QList<int>{3, 4, 2}) {
            const QString problem = change({u"set"_s, name, u"cpus-in-use"_s, QString::number(number)});
            QVERIFY2(problem.isEmpty(), qPrintable(problem));
            QVERIFY(!isPending(name));
            QVERIFY2(*shell->run(processors.arg(number), &output) == 0, qPrintable(output));
        }
        QCOMPARE(*shell->run(u"for m in /sys/devices/system/memory/memory*/state; do echo online > $m; done 2> /dev/null; echo online > /sys/devices/system/memory/auto_online_blocks; true"_s), 0);
        const QString memory = u"for i in $(seq 40); do m=$(awk '/MemTotal/ {print int($2 / 1024)}' /proc/meminfo); [ $m -gt %1 ] && break; sleep 0.5; done; echo $m; [ $m -gt %1 ]"_s;
        QString problem = change({u"set"_s, name, u"memory"_s, u"1536M"_s});
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QVERIFY2(*shell->run(memory.arg(1350), &output) == 0, qPrintable(output));
        problem = change({u"set"_s, name, u"memory"_s, u"3G"_s});
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QVERIFY(!isPending(name));
        QVERIFY2(*shell->run(memory.arg(2700), &output) == 0, qPrintable(output));
        // Less waits, and an amount between the steps too.
        QVERIFY(env.tool({u"set"_s, name, u"memory"_s, u"2G"_s}).out.contains(u"next start"_s));
        QVERIFY(isPending(name));
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QVERIFY2(*shell->run(processors.arg(emulated ? 1 : 2), &output) == 0, qPrintable(output));
        QVERIFY2(*shell->run(memory.arg(1800), &output) == 0, qPrintable(output));
        shell->close();
    }

    // PLUG-1, PLUG-5: what cannot be done now is said, and a paused guest releases nothing.
    void waiting()
    {
        const QString name = u"plug-wait"_s;
        const Status created = env.createVm(name, {u"--machine"_s, u"q35"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        shell->close();
        const Outcome sata = env.tool({u"disk"_s, u"add"_s, name, u"--create"_s, u"64M"_s, u"--bus"_s, u"sata"_s});
        QVERIFY2(sata.exitCode == 0 && sata.out.contains(u"next start"_s), qPrintable(why(sata)));
        QVERIFY(isPending(name));
        QCOMPARE(env.tool({u"disk"_s, u"remove"_s, name, u"disk1"_s}).exitCode, 0);
        QVERIFY(!isPending(name));
        const QString problem = change({u"disk"_s, u"add"_s, name, u"--create"_s, u"64M"_s});
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QCOMPARE(env.tool({u"pause"_s, name}).exitCode, 0);
        const Outcome kept = env.tool({u"disk"_s, u"remove"_s, name, u"disk1"_s});
        QVERIFY2(kept.exitCode == 0 && kept.out.contains(u"paused"_s), qPrintable(why(kept)));
        QVERIFY(isPending(name));
        const Outcome sound = env.tool({u"set"_s, name, u"sound"_s, u"hda"_s});
        QVERIFY2(sound.exitCode == 0 && sound.out.contains(u"next start"_s), qPrintable(why(sound)));
    }

private:
    /// The units of network cards that were added to a VM.
    QStringList units(const QString &uuid)
    {
        const Result<QStringList> names = Systemd::unitsWithPrefix(env.toolEnvironment().value(u"PLASMA_VM_UNIT_PREFIX"_s));
        return names ? names->filter(u"card-"_s + uuid) : QStringList{u"unknown"_s};
    }
};

QTEST_GUILESS_MAIN(HotplugITest)

#include "hotplugitest.moc"
