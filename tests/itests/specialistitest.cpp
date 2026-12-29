// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests of the options that few virtual machines need: specification 009, section 3.1.

#include "itestsupport.h"

#include "config/vmstore.h"
#include "lifecycle/vmmonitor.h"
#include "qemu/commandline.h"
#include "qmp/qmpclient.h"
#include "qmp/qmpsession.h"

#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTest>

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
};

QTEST_GUILESS_MAIN(SpecialistITest)

#include "specialistitest.moc"
