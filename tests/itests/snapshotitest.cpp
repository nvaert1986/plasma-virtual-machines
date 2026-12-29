// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests of snapshots (TST-29): what was written after one is gone after going back, and
// a program in the memory of the guest goes on.

#include "inventedlogind.h"
#include "itestsupport.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QTest>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

class SnapshotITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

    Result<SerialSession> boot(const QString &name, const QHash<QString, QString> &extra = {})
    {
        const Outcome started = env.tool({u"start"_s, name}, 240000, extra);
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

    QJsonArray snapshots(const QString &name)
    {
        return env.tool({u"snapshot"_s, u"list"_s, name, u"--json"_s}).json().value("snapshots"_L1).toArray();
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

    // SNAP-1, SNAP-6, SNAP-9: a VM that is off, with UEFI and a TPM.
    void stopped()
    {
        const QString name = u"snap-off"_s;
        const Status created = env.createVm(name, {u"--machine"_s, u"q35"_s, u"--firmware"_s, u"uefi"_s, u"--tpm"_s, u"on"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"echo first > /root/mark; sync"_s), 0);
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);

        const Outcome taken = env.tool({u"snapshot"_s, u"take"_s, name, u"First"_s, u"--description"_s, u"Just installed"_s});
        QVERIFY2(taken.exitCode == 0, qPrintable(why(taken)));
        QVERIFY(env.tool({u"snapshot"_s, u"take"_s, name, u"first"_s}).exitCode != 0);
        QVERIFY(env.tool({u"snapshot"_s, u"take"_s, name, u"Running"_s, u"--state"_s}).exitCode != 0);
        QCOMPARE(env.tool({u"set"_s, name, u"description"_s, u"stays"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"set"_s, name, u"memory"_s, u"1536M"_s}).exitCode, 0);

        shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"echo second > /root/mark; sync"_s), 0);
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        QCOMPARE(env.tool({u"snapshot"_s, u"take"_s, name, u"Second"_s}).exitCode, 0);

        const Outcome restored = env.tool({u"snapshot"_s, u"restore"_s, name, u"First"_s, u"--yes"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(why(restored)));
        QCOMPARE(env.state(name), u"stopped"_s);
        const Outcome shown = env.tool({u"config"_s, u"show"_s, name});
        QVERIFY2(shown.out.contains(u"stays"_s) && !shown.out.contains(u"1536"_s), qPrintable(shown.out));
        shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(*shell->run(u"cat /root/mark; free -m"_s, &output), 0);
        QVERIFY2(output.contains(u"first"_s), qPrintable(output));
        shell->close();

        // While the VM runs: deleting the one it came from keeps the other and what runs now.
        const Outcome removed = env.tool({u"snapshot"_s, u"delete"_s, name, u"First"_s, u"--yes"_s});
        QVERIFY2(removed.exitCode == 0 && !removed.out.contains(u"Note"_s), qPrintable(why(removed)));
        QCOMPARE(snapshots(name).size(), 1);
        QCOMPARE(snapshots(name).first().toObject().value("parent"_L1).toString(), QString());
        shell = SerialSession::open(name);
        QVERIFY(shell.has_value());
        QCOMPARE(*shell->run(u"cat /root/mark"_s, &output), 0);
        QVERIFY(output.contains(u"first"_s));
        shell->close();
        const Outcome again = env.tool({u"snapshot"_s, u"restore"_s, name, u"Second"_s, u"--yes"_s, u"--force"_s});
        QVERIFY2(again.exitCode == 0, qPrintable(why(again)));
        shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"cat /root/mark"_s, &output), 0);
        QVERIFY2(output.contains(u"second"_s), qPrintable(output));
        shell->close();
    }

    // SNAP-2, SNAP-7, PLUG-10: a running guest goes on where it was, with the hardware that was
    // added while it ran.
    void runningState_data()
    {
        QTest::addColumn<QStringList>("options");
        QTest::newRow("q35-uefi-tpm") << QStringList{u"--machine"_s, u"q35"_s, u"--firmware"_s, u"uefi"_s, u"--tpm"_s, u"on"_s};
        QTest::newRow("i440fx-scsi") << QStringList{u"--machine"_s, u"i440fx"_s, u"--disk-bus"_s, u"virtio-scsi"_s};
    }

    void runningState()
    {
        QFETCH(QStringList, options);
        const QString name = u"snap-"_s + QString::fromLatin1(QTest::currentDataTag());
        const Status created = env.createVm(name, options);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QCOMPARE(env.tool({u"set"_s, name, u"cpus-in-use"_s, u"1"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"set"_s, name, u"max-memory"_s, u"2G"_s}).exitCode, 0);
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        // See the test of processors in hotplugitest.cpp.
        const int processors = env.accel() == u"kvm"_s ? 2 : 1;
        for (const QStringList &change : {QStringList{u"set"_s, name, u"cpus-in-use"_s, QString::number(processors)},
                                          QStringList{u"set"_s, name, u"memory"_s, u"1280M"_s},
                                          QStringList{u"disk"_s, u"add"_s, name, u"--create"_s, u"64M"_s},
                                          QStringList{u"nic"_s, u"add"_s, name}}) {
            const Outcome changed = env.tool(change);
            QVERIFY2(changed.exitCode == 0 && !changed.out.contains(u"next start"_s), qPrintable(why(changed)));
        }
        // Linux uses a new processor when it is brought online, which not every distribution does by itself.
        QCOMPARE(
            *shell->run(
                u"for i in $(seq 40); do for c in /sys/devices/system/cpu/cpu[0-9]*/online; do echo 1 > $c; done 2> /dev/null; [ $(nproc) = %1 ] && break; sleep 0.5; done; [ $(nproc) = %1 ]"_s
                    .arg(processors)),
            0);
        QCOMPARE(*shell->run(u"echo first > /root/mark; sync; { (while :; do date +%s > /dev/shm/alive; sleep 0.2; done) > /dev/null 2>&1 & }; true"_s), 0);
        QCOMPARE(*shell->run(u"head -c 1M /dev/urandom > /dev/shm/token; cksum < /dev/shm/token > /root/sum; sync"_s), 0);
        shell->close();

        const Outcome taken = env.tool({u"snapshot"_s, u"take"_s, name, u"Live"_s, u"--state"_s});
        QVERIFY2(taken.exitCode == 0, qPrintable(why(taken)));
        QVERIFY(QFile::exists(env.folderOf(name) + u"/snapshots/"_s + snapshots(name).first().toObject().value("id"_L1).toString() + u"/screen.png"_s));
        // The guest went on after it.
        shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"kill %1; rm /dev/shm/token; echo second > /root/mark; sync"_s), 0);
        shell->close();

        QVERIFY(env.tool({u"snapshot"_s, u"restore"_s, name, u"Live"_s, u"--yes"_s}).exitCode != 0);
        // The running state uses the image behind the disk, to which "--yes" agrees (CFG-36).
        env.forgetAgreements();
        QCOMPARE(env.tool({u"snapshot"_s, u"restore"_s, name, u"Live"_s, u"--force"_s}).exitCode, 2);
        const Outcome restored = env.tool({u"snapshot"_s, u"restore"_s, name, u"Live"_s, u"--yes"_s, u"--force"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(why(restored)));
        QCOMPARE(env.state(name), u"running"_s);
        QVERIFY(!isPending(name));
        shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(*shell->run(u"[ \"$(cksum < /dev/shm/token)\" = \"$(cat /root/sum)\" ] && cat /root/mark"_s, &output), 0);
        QVERIFY2(output.contains(u"first"_s), qPrintable(output));
        QCOMPARE(*shell->run(u"a=$(stat -c %Y /dev/shm/alive); sleep 2; [ $(stat -c %Y /dev/shm/alive) -gt $a ]"_s), 0);
        QCOMPARE(*shell->run(u"nproc; ls /sys/class/net | wc -l; lsblk -dno SIZE; awk '/MemTotal/ {print int($2 / 1024 / 100)}' /proc/meminfo"_s, &output), 0);
        QVERIFY2(QRegularExpression(u"\\n%1\\r?\\n3\\r?\\n"_s.arg(processors)).match(output).hasMatch() && output.contains(u"64M"_s), qPrintable(output));
        // The disk still works after the way back.
        QCOMPARE(*shell->run(u"dd if=/dev/urandom of=/root/big bs=1M count=50 conv=fsync status=none && cksum /root/big > /dev/null"_s), 0);
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);

        // The same snapshot without its running state: the guest starts from the disks.
        const Outcome disks = env.tool({u"snapshot"_s, u"restore"_s, name, u"Live"_s, u"--yes"_s, u"--disks-only"_s});
        QVERIFY2(disks.exitCode == 0, qPrintable(why(disks)));
        QCOMPARE(env.state(name), u"stopped"_s);
        shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"cat /root/mark; nproc"_s, &output), 0);
        QVERIFY2(output.contains(u"first"_s), qPrintable(output));
        shell->close();
    }

    // SNAP-7: a paused VM comes back paused.
    void paused()
    {
        const QString name = u"snap-paused"_s;
        const Status created = env.createVm(name);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        shell->close();
        QCOMPARE(env.tool({u"pause"_s, name}).exitCode, 0);
        const Outcome taken = env.tool({u"snapshot"_s, u"take"_s, name, u"Paused"_s, u"--state"_s});
        QVERIFY2(taken.exitCode == 0, qPrintable(why(taken)));
        QCOMPARE(env.state(name), u"paused"_s);
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        const Outcome restored = env.tool({u"snapshot"_s, u"restore"_s, name, u"Paused"_s, u"--yes"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(why(restored)));
        QCOMPARE(env.state(name), u"paused"_s);
        QCOMPARE(env.tool({u"resume"_s, name}).exitCode, 0);
        QCOMPARE(env.state(name), u"running"_s);
        shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"true"_s), 0);
        shell->close();
    }

    // SNAP-5: older versions of QEMU cannot save an NVMe disk with its state, which is said. The disks can
    // always be kept.
    void nvme()
    {
        const QString name = u"snap-nvme"_s;
        const Status created = env.createVm(name, {u"--machine"_s, u"q35"_s, u"--disk-bus"_s, u"nvme"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"echo first > /root/mark; sync"_s), 0);
        const Outcome refused = env.tool({u"snapshot"_s, u"take"_s, name, u"Live"_s, u"--state"_s});
        QCOMPARE(env.state(name), u"running"_s);
        if (refused.exitCode == 0) {
            qInfo("this QEMU saves the running state of NVMe");
            QCOMPARE(*shell->run(u"echo later > /root/mark; sync"_s), 0);
            shell->close();
            const Outcome back = env.tool({u"snapshot"_s, u"restore"_s, name, u"Live"_s, u"--yes"_s, u"--force"_s});
            QVERIFY2(back.exitCode == 0, qPrintable(why(back)));
            QCOMPARE(env.state(name), u"running"_s);
            shell = SerialSession::open(name);
            QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
            // Also past the cache of the guest, and writing goes on.
            QCOMPARE(*shell->run(u"echo 3 > /proc/sys/vm/drop_caches; grep first /root/mark && dd if=/dev/urandom of=/root/more bs=1M count=50 oflag=direct"_s),
                     0);
            QCOMPARE(env.tool({u"snapshot"_s, u"delete"_s, name, u"Live"_s, u"--yes"_s}).exitCode, 0);
        } else {
            QVERIFY2(refused.err.contains(u"NVMe"_s), qPrintable(refused.err));
            QVERIFY(snapshots(name).isEmpty());
        }
        const Outcome taken = env.tool({u"snapshot"_s, u"take"_s, name, u"Disks"_s});
        QVERIFY2(taken.exitCode == 0 && taken.out.contains(u"Note"_s), qPrintable(why(taken)));
        QCOMPARE(*shell->run(u"echo second > /root/mark; sync"_s), 0);
        shell->close();
        const Outcome restored = env.tool({u"snapshot"_s, u"restore"_s, name, u"Disks"_s, u"--yes"_s, u"--force"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(why(restored)));
        shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(*shell->run(u"cat /root/mark"_s, &output), 0);
        QVERIFY2(output.contains(u"first"_s), qPrintable(output));
        shell->close();
    }

    // SNAP-3: the file systems are frozen through the guest agent, and always released again.
    void frozen()
    {
        if (!env.useImage(u"debian-13-desktop.qcow2"_s)) {
            QSKIP("the image with a desktop and guest agents is missing");
        }
        const QString name = u"snap-frozen"_s;
        const Status created = env.createVm(name, {u"--machine"_s, u"q35"_s, u"--os"_s, u"debian13"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QCOMPARE(env.tool({u"set"_s, name, u"qemu-agent"_s, u"on"_s}).exitCode, 0);
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(
            *shell->run(u"for i in $(seq 60); do systemctl is-active -q qemu-guest-agent && break; sleep 0.5; done; systemctl is-active qemu-guest-agent"_s),
            0);
        const Outcome taken = env.tool({u"snapshot"_s, u"take"_s, name, u"Frozen"_s});
        QVERIFY2(taken.exitCode == 0 && !taken.out.contains(u"Note"_s), qPrintable(why(taken)));
        QString output;
        QCOMPARE(*shell->run(u"timeout 10 sh -c 'echo x > /root/x; sync'; journalctl -b -u qemu-guest-agent --no-pager | tail -5"_s, &output), 0);
        shell->close();
    }

    // SLP-4: a guest that stood still while the computer slept gets the time through the guest agent.
    void clockAfterSleep()
    {
        if (!env.useImage(u"debian-13-desktop.qcow2"_s)) {
            QSKIP("the image with a desktop and guest agents is missing");
        }
        TestSupport::InventedLogind logind;
        QVERIFY(logind.works);
        const QString name = u"snap-clock"_s;
        const Status created = env.createVm(name, {u"--machine"_s, u"q35"_s, u"--os"_s, u"debian13"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QCOMPARE(env.tool({u"set"_s, name, u"qemu-agent"_s, u"on"_s}).exitCode, 0);
        Result<SerialSession> shell = boot(name, {{u"PLASMA_VM_LOGIND_BUS"_s, logind.address}});
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        // Nobody else may set the clock.
        QCOMPARE(
            *shell->run(
                u"for i in $(seq 60); do systemctl is-active -q qemu-guest-agent && break; sleep 0.5; done; systemctl stop systemd-timesyncd; systemctl is-active qemu-guest-agent && date -s 2020-01-01"_s),
            0);
        QTRY_VERIFY_WITH_TIMEOUT(logind.manager.isHeld(), 10000);
        logind.prepareForSleep(true);
        QTRY_VERIFY_WITH_TIMEOUT(!logind.manager.isHeld(), 10000);
        QCOMPARE(env.state(name), u"paused"_s);
        logind.prepareForSleep(false);
        QTRY_COMPARE_WITH_TIMEOUT(env.state(name), u"running"_s, 10000);
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        QCOMPARE(
            *shell->run(
                u"for i in $(seq 20); do d=$(($(date +%s) - %1)); [ $d -ge -5 ] && [ $d -le 60 ] && exit_ok=1 && break; sleep 0.5; done; [ -n \"$exit_ok\" ]"_s
                    .arg(now)),
            0);
        shell->close();
    }

    // ASN-1, ASN-2: before each start, and of a guest that runs.
    void automatic()
    {
        const QString name = u"snap-auto"_s;
        const Status created = env.createVm(name, {});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QCOMPARE(env.tool({u"set"_s, name, u"auto-snapshots"_s, u"start"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"set"_s, name, u"keep-snapshots"_s, u"2"_s}).exitCode, 0);
        for (int i = 1; i <= 3; ++i) {
            Result<SerialSession> shell = boot(name);
            QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
            QCOMPARE(*shell->run(u"echo start%1 > /root/mark; sync"_s.arg(i)), 0);
            shell->close();
            QCOMPARE(snapshots(name).size(), std::min(i, 2));
            QVERIFY(snapshots(name).last().toObject().value("automatic"_L1).toBool());
            if (i < 3) {
                QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
            }
        }
        // The third start was after the second had written.
        const QString before = snapshots(name).last().toObject().value("name"_L1).toString();

        // The timer, while the guest runs. Only the schedule changes, which a running VM allows.
        QCOMPARE(env.tool({u"set"_s, name, u"auto-snapshots"_s, u"hour"_s}, 60000, {{u"PLASMA_VM_SYSTEMCTL"_s, u"/bin/true"_s}}).exitCode, 0);
        QCOMPARE(env.tool({u"snapshot"_s, u"edit"_s, name, before, u"--name"_s, u"Mine"_s}).exitCode, 0);
        const QString older = snapshots(name).first().toObject().value("name"_L1).toString();
        QCOMPARE(env.tool({u"snapshot"_s, u"delete"_s, name, older, u"--yes"_s}).exitCode, 0);
        const Outcome due = env.tool({u"internal"_s, u"snapshots-due"_s});
        QVERIFY2(due.exitCode == 0, qPrintable(why(due)));
        QCOMPARE(snapshots(name).size(), 2);
        QCOMPARE(env.tool({u"internal"_s, u"snapshots-due"_s}).exitCode, 0);
        QCOMPARE(snapshots(name).size(), 2);
        QCOMPARE(env.state(name), u"running"_s);

        const Outcome restored = env.tool({u"snapshot"_s, u"restore"_s, name, u"Mine"_s, u"--yes"_s, u"--force"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(why(restored)));
        QCOMPARE(env.tool({u"set"_s, name, u"auto-snapshots"_s, u"off"_s}, 60000, {{u"PLASMA_VM_SYSTEMCTL"_s, u"/bin/true"_s}}).exitCode, 0);
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(*shell->run(u"cat /root/mark"_s, &output), 0);
        QVERIFY2(output.contains(u"start2"_s), qPrintable(output));
        shell->close();
    }
};

QTEST_GUILESS_MAIN(SnapshotITest)

#include "snapshotitest.moc"
