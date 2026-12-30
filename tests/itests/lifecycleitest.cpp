// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests for the lifecycle requirements (plan section 8, scenarios 1 to 9,
// 13 to 15, 19 and 20).

#include "inventedlogind.h"
#include "itestsupport.h"

#include "config/vmstore.h"

#include "util/process.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonObject>
#include <QProcess>
#include <QTest>
#include <QThread>

#include <algorithm>
#include <array>
#include <csignal>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

const QRegularExpression LoginPrompt(u"login: "_s);
const QRegularExpression PoweredDown(u"(reboot: Power down|Powering off|System halted)"_s);

QString fileText(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

} // namespace

class LifecycleITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

    /// Starts a VM and waits for its login prompt.
    void bootToLogin(const QString &name)
    {
        const Outcome started = env.tool({u"start"_s, name});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY2(env.waitForLog(name, LoginPrompt, env.bootTimeoutMs()), "the guest did not reach its login prompt");
    }

    QJsonObject lastExit(const QString &name) const
    {
        return env.status(name).value("lastExit"_L1).toObject();
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
        QVERIFY2(env.createVm(u"life"_s).has_value(), "cannot create the test VM");
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // SLP-1, SLP-2, SLP-5: with a login manager of the test, so nothing sleeps.
    // First of all: a VM that still runs keeps the service known to systemd, with the bus that it was made with.
    void pausesAtSleep()
    {
        TestSupport::InventedLogind logind;
        QVERIFY(logind.works);
        const QHash<QString, QString> with{{u"PLASMA_VM_LOGIND_BUS"_s, logind.address}};
        for (const QString &name : {u"sleeper"_s, u"awake"_s, u"still"_s}) {
            QVERIFY2(env.createVm(name).has_value(), qPrintable(name));
        }
        QCOMPARE(env.tool({u"set"_s, u"awake"_s, u"pause-at-sleep"_s, u"off"_s}).exitCode, 0);
        for (const QString &name : {u"sleeper"_s, u"awake"_s, u"still"_s}) {
            const Outcome started = env.tool({u"start"_s, name}, 240000, with);
            QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        }
        QCOMPARE(env.tool({u"pause"_s, u"still"_s}).exitCode, 0);
        // One service for all of them, which holds the lock.
        const QString service = env.unitName(u"sleeper"_s).section(env.uuid(u"sleeper"_s), 0, 0) + u"sleep.service"_s;
        const auto isActive = [&service] {
            const Result<ProcessOutput> state = runProcess(u"systemctl"_s, {u"--user"_s, u"is-active"_s, service});
            return state && state->standardOutput.trimmed() == "active";
        };
        QVERIFY2(isActive(), qPrintable(service));
        QTRY_VERIFY_WITH_TIMEOUT(logind.manager.isHeld(), 10000);
        QCOMPARE(logind.manager.allCalls().size(), 1);
        QVERIFY(logind.manager.allCalls().constFirst().startsWith(u"sleep|"_s) && logind.manager.allCalls().constFirst().endsWith(u"|delay"_s));

        QElapsedTimer time;
        time.start();
        logind.prepareForSleep(true);
        QTRY_VERIFY_WITH_TIMEOUT(!logind.manager.isHeld(), 10000);
        qInfo("ready to sleep after %lld ms", time.elapsed());
        QVERIFY(time.elapsed() < 5000);
        QCOMPARE(env.state(u"sleeper"_s), u"paused"_s);
        QCOMPARE(env.state(u"awake"_s), u"running"_s);
        QCOMPARE(env.state(u"still"_s), u"paused"_s);

        logind.prepareForSleep(false);
        QTRY_COMPARE_WITH_TIMEOUT(env.state(u"sleeper"_s), u"running"_s, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(logind.manager.isHeld(), 10000);
        QCOMPARE(env.state(u"awake"_s), u"running"_s);
        QCOMPARE(env.state(u"still"_s), u"paused"_s);

        // The switch for all of them.
        QCOMPARE(env.tool({u"sleep-pause"_s, u"off"_s}).exitCode, 0);
        logind.prepareForSleep(true);
        QTRY_VERIFY_WITH_TIMEOUT(!logind.manager.isHeld(), 10000);
        QCOMPARE(env.state(u"sleeper"_s), u"running"_s);
        logind.prepareForSleep(false);
        QTRY_VERIFY_WITH_TIMEOUT(logind.manager.isHeld(), 10000);
        QCOMPARE(env.tool({u"sleep-pause"_s, u"on"_s}).exitCode, 0);

        // It goes away with the last VM.
        for (const QString &name : {u"sleeper"_s, u"awake"_s, u"still"_s}) {
            QVERIFY(isActive());
            QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        }
        QTRY_VERIFY_WITH_TIMEOUT(!isActive(), 15000);
    }

    // Scenario 1 (LIFE-1, LIFE-2, SER-1, SER-3), 19 (GEN-6), LIFE-15.
    void startReachesLogin()
    {
        QCOMPARE(env.state(u"life"_s), u"stopped"_s);
        bootToLogin(u"life"_s);
        QCOMPARE(env.state(u"life"_s), u"running"_s);

        const Result<ProcessOutput> active = runProcess(u"systemctl"_s, {u"--user"_s, u"is-active"_s, env.unitName(u"life"_s)});
        QVERIFY(active.has_value());
        QCOMPARE(active->standardOutput.trimmed(), QByteArray("active"));
        const Result<ProcessOutput> description =
            runProcess(u"systemctl"_s, {u"--user"_s, u"show"_s, u"-p"_s, u"Description"_s, u"--value"_s, env.unitName(u"life"_s)});
        QCOMPARE(description->standardOutput.trimmed(), QByteArray("Virtual machine life"));

        const QString runtimeDir = env.runtimeDir(u"life"_s);
        for (const char *socket : {"qmp.sock", "qmp-ctl.sock", "serial0.sock", "net0.sock"}) {
            QVERIFY2(QFileInfo::exists(runtimeDir + u'/' + QString::fromLatin1(socket)), socket);
        }
        // The runtime directory is private to the user.
        const QFileDevice::Permissions others =
            QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
        QCOMPARE(QFile::permissions(runtimeDir) & others, QFileDevice::Permissions());

        // The seccomp filter is active in the running QEMU.
        const QString pid = fileText(runtimeDir + u"/qemu.pid"_s).trimmed();
        QVERIFY(!pid.isEmpty());
        QVERIFY2(fileText(u"/proc/"_s + pid + u"/status"_s).contains(u"Seccomp:\t2"_s), "QEMU runs without its sandbox");
        // Its main loop can sleep through its work when it runs on io_uring (see the launcher).
        const QString openFiles = u"/proc/"_s + pid + u"/fd"_s;
        const QStringList numbers = QDir(openFiles).entryList(QDir::Files | QDir::System | QDir::NoDotAndDotDot);
        QVERIFY(!numbers.isEmpty());
        for (const QString &number : numbers) {
            const QByteArray link = QFile::encodeName(openFiles + u'/' + number);
            std::array<char, 256> target{};
            QVERIFY(::readlink(link.constData(), target.data(), target.size() - 1) > 0);
            QVERIFY2(!QByteArray(target.data()).contains("io_uring"), target.data());
        }

        // A second start is refused.
        QCOMPARE(env.tool({u"start"_s, u"life"_s}).exitCode, 4);
    }

    // Scenario 20 (CFG-13): the guest sees the ports and devices where they were stored.
    void guestSeesStoredAddresses()
    {
        Result<SerialSession> session = SerialSession::open(u"life"_s);
        QVERIFY2(session.has_value(), qPrintable(session ? QString() : session.error().fullText()));
        QString output;
        // Eight root ports on bus 0, slot 2, functions 0 to 7.
        QCOMPARE(session->run(u"ls -d /sys/bus/pci/devices/0000:00:02.[0-7] | wc -l"_s, &output).value_or(-1), 0);
        QVERIFY2(output.contains(QRegularExpression(u"(^|\\s)8(\\s|$)"_s)), qPrintable(output));
        // One device behind each used port: random number device, disk and network card.
        QCOMPARE(session->run(u"ls -d /sys/bus/pci/devices/0000:0[1-8]:00.0 | wc -l"_s, &output).value_or(-1), 0);
        QVERIFY2(output.contains(QRegularExpression(u"(^|\\s)3(\\s|$)"_s)), qPrintable(output));
        // The firmware and kernel assigned resources to everything.
        QCOMPARE(session->run(u"! dmesg | grep -qiE \"can't (assign|claim)|no space for|failed to assign\""_s, &output).value_or(-1), 0);
    }

    // Scenario 2 (LIFE-10, QMP-6).
    void pauseResumeReset()
    {
        QCOMPARE(env.tool({u"pause"_s, u"life"_s}).exitCode, 0);
        QCOMPARE(env.state(u"life"_s), u"paused"_s);
        QCOMPARE(env.tool({u"resume"_s, u"life"_s}).exitCode, 0);
        QCOMPARE(env.state(u"life"_s), u"running"_s);

        const qsizetype promptsBefore = fileText(env.serialLog(u"life"_s)).count(u"login: "_s);
        QCOMPARE(env.tool({u"reset"_s, u"life"_s}).exitCode, 0);
        QCOMPARE(env.state(u"life"_s), u"running"_s);
        // The guest boots again and prints a new login prompt.
        const QDeadlineTimer deadline(env.bootTimeoutMs());
        while (fileText(env.serialLog(u"life"_s)).count(u"login: "_s) <= promptsBefore && !deadline.hasExpired()) {
            QThread::msleep(500);
        }
        QVERIFY2(fileText(env.serialLog(u"life"_s)).count(u"login: "_s) > promptsBefore, "the guest did not boot again after the reset");
    }

    // Scenario 13 (LIFE-14).
    void pendingChanges()
    {
        QCOMPARE(env.status(u"life"_s).value("pendingChanges"_L1).toBool(), false);
        // A change that does not affect the command line is not "pending".
        QCOMPARE(env.tool({u"set"_s, u"life"_s, u"description"_s, u"changed while running"_s}).exitCode, 0);
        QCOMPARE(env.status(u"life"_s).value("pendingChanges"_L1).toBool(), false);
        const Outcome changed = env.tool({u"set"_s, u"life"_s, u"memory"_s, u"1536M"_s});
        QCOMPARE(changed.exitCode, 0);
        QVERIFY(changed.out.contains(u"next start"_s));
        QCOMPARE(env.status(u"life"_s).value("pendingChanges"_L1).toBool(), true);
    }

    // THR-1 to THR-3: with UEFI and a TPM, and after the VM ended in three ways.
    void throwaway()
    {
        const QString name = u"brief"_s;
        const Status created = env.createVm(name, {u"--machine"_s, u"q35"_s, u"--firmware"_s, u"uefi"_s, u"--tpm"_s, u"on"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const QString folder = env.folderOf(name);
        const QString layers = folder + u"/.throwaway"_s;
        // Once as usual, so that there is something to keep.
        bootToLogin(name);
        {
            Result<SerialSession> shell = SerialSession::open(name);
            QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
            QCOMPARE(*shell->run(u"echo first > /root/kept; sync"_s), 0);
        }
        QVERIFY(!env.status(name).value("throwaway"_L1).toBool());
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);

        const auto contents = [&folder, &layers] {
            QHash<QString, QByteArray> all;
            QDirIterator files(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
            while (files.hasNext()) {
                const QString path = files.next();
                if (path.contains(u"/logs/"_s) || path.startsWith(layers)) {
                    continue;
                }
                QFile file(path);
                QCryptographicHash hash(QCryptographicHash::Sha256);
                if (file.open(QIODevice::ReadOnly) && hash.addData(&file)) {
                    all.insert(path, hash.result());
                }
            }
            return all;
        };
        const QHash<QString, QByteArray> before = contents();
        QVERIFY(before.size() >= 4);

        for (const QByteArray end : {"shut down", "killed", "powered off"}) {
            QFile::remove(env.serialLog(name));
            const Outcome started = env.tool({u"start"_s, name, u"--throwaway"_s});
            QVERIFY2(started.exitCode == 0, qPrintable(started.err));
            QVERIFY2(env.waitForLog(name, LoginPrompt, env.bootTimeoutMs()), "the guest did not reach its login prompt");
            QVERIFY(QFileInfo::exists(layers));
            const QJsonObject status = env.status(name);
            QVERIFY(status.value("throwaway"_L1).toBool());
            QVERIFY(!status.value("pendingChanges"_L1).toBool());
            {
                Result<SerialSession> shell = SerialSession::open(name);
                QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
                QString text;
                QCOMPARE(*shell->run(u"cat /root/kept"_s, &text), 0);
                QVERIFY2(text.contains(u"first"_s), qPrintable(text));
                QCOMPARE(*shell->run(u"echo second > /root/kept; dd if=/dev/urandom of=/root/much bs=1M count=50; sync"_s), 0);
            }
            // THR-3.
            const Outcome snapshot = env.tool({u"snapshot"_s, u"take"_s, name, u"never"_s});
            QVERIFY2(snapshot.exitCode != 0 && snapshot.err.contains(u"without keeping changes"_s), qPrintable(snapshot.err));
            const Outcome grown = env.tool({u"disk"_s, u"grow"_s, name, u"disk0"_s, u"200G"_s});
            QVERIFY2(grown.exitCode != 0 && grown.err.contains(u"without keeping changes"_s), qPrintable(grown.err));

            if (end == "shut down") {
                QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
            } else if (end == "powered off") {
                QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
            } else {
                const int pid = fileText(env.runtimeDir(name) + u"/qemu.pid"_s).trimmed().toInt();
                QVERIFY(pid > 1);
                QCOMPARE(::kill(pid, SIGKILL), 0);
                QVERIFY(env.waitForState(name, u"stopped"_s, 30000));
            }
            QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(layers), 10000);
            QVERIFY2(contents() == before, end.constData());
        }

        // What a crash of the computer left behind is gone after the next start, also a usual one.
        QVERIFY(QDir().mkpath(layers + u"/tpm"_s));
        QVERIFY(QFile::copy(folder + u"/vm.json"_s, layers + u"/disk0.qcow2"_s));
        bootToLogin(name);
        QVERIFY(!QFileInfo::exists(layers));
        Result<SerialSession> shell = SerialSession::open(name);
        QVERIFY(shell.has_value());
        QString text;
        QCOMPARE(*shell->run(u"cat /root/kept; ls /root/much"_s, &text), 2);
        QVERIFY2(text.contains(u"first"_s), qPrintable(text));
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
    }

    // ORD-2: the order counts, and one that fails leaves the rest alone.
    void groupInItsOrder()
    {
        const QStringList names{u"order-a"_s, u"order-b"_s, u"order-c"_s};
        for (const QString &name : names) {
            QVERIFY2(env.createVm(name).has_value(), qPrintable(name));
            QCOMPARE(env.tool({u"group"_s, u"set"_s, name, u"Order"_s}).exitCode, 0);
        }
        QCOMPARE(env.tool({u"group"_s, u"order"_s, u"Order"_s, names.at(2), names.at(0), names.at(1)}).exitCode, 0);
        QCOMPARE(env.tool({u"group"_s, u"wait"_s, names.at(2), u"3"_s}).exitCode, 0);
        QElapsedTimer time;
        time.start();
        const Outcome started = env.tool({u"group"_s, u"start"_s, u"Order"_s}, 240000);
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(time.elapsed() >= 3000);
        QVERIFY2(started.out.indexOf(names.at(2)) < started.out.indexOf(names.at(0)) && started.out.indexOf(names.at(0)) < started.out.indexOf(names.at(1)),
                 qPrintable(started.out));
        const Outcome stopped = env.tool({u"group"_s, u"stop"_s, u"Order"_s, u"--force"_s}, 120000);
        QVERIFY2(stopped.exitCode == 0, qPrintable(stopped.err));
        QVERIFY2(stopped.out.indexOf(names.at(1)) < stopped.out.indexOf(names.at(0)) && stopped.out.indexOf(names.at(0)) < stopped.out.indexOf(names.at(2)),
                 qPrintable(stopped.out));

        // The second one cannot start.
        const Result<VmConfig> config = VmStore::load(env.folderOf(names.at(0)));
        QVERIFY(config.has_value());
        const QString image = VmStore::resolvePath(env.folderOf(names.at(0)), config->disks.constFirst().file);
        QVERIFY(QFile::rename(image, image + u".away"_s));
        QCOMPARE(env.tool({u"group"_s, u"wait"_s, names.at(2), u"0"_s}).exitCode, 0);
        const Outcome failed = env.tool({u"group"_s, u"start"_s, u"Order"_s}, 240000);
        QVERIFY(failed.exitCode != 0);
        QVERIFY2(failed.err.contains(u"order-a: The start failed."_s) && failed.err.contains(u"nothing was done with: order-b"_s), qPrintable(failed.err));
        QCOMPARE(env.state(names.at(2)), u"running"_s);
        QCOMPARE(env.state(names.at(1)), u"stopped"_s);
        QCOMPARE(env.tool({u"stop"_s, names.at(2), u"--force"_s}).exitCode, 0);
    }

    // Scenario 3 (LIFE-7).
    void gracefulStop()
    {
        const Outcome stopped = env.tool({u"stop"_s, u"life"_s});
        QVERIFY2(stopped.exitCode == 0, qPrintable(stopped.err));
        QCOMPARE(env.state(u"life"_s), u"stopped"_s);
        const QJsonObject exit = lastExit(u"life"_s);
        QCOMPARE(exit.value("reason"_L1).toString(), u"requested"_s);
        QVERIFY(exit.value("clean"_L1).toBool());
        QVERIFY2(fileText(env.serialLog(u"life"_s)).contains(PoweredDown), "the guest did not log a clean shutdown");
        // LIFE-15: nothing is left in the runtime directory.
        QVERIFY(!QFileInfo::exists(env.runtimeDir(u"life"_s)));
        QCOMPARE(env.tool({u"stop"_s, u"life"_s}).exitCode, 4);
    }

    // Scenario 13, second half: the change applies at the next start. Scenario 4 (LIFE-8).
    void changeAppliedAndStopBySystemctl()
    {
        bootToLogin(u"life"_s);
        QCOMPARE(env.status(u"life"_s).value("pendingChanges"_L1).toBool(), false);
        Result<SerialSession> session = SerialSession::open(u"life"_s);
        QVERIFY(session.has_value());
        QString output;
        QCOMPARE(session->run(u"awk '/MemTotal/ {print \"MEM=\" int($2/1024)}' /proc/meminfo"_s, &output).value_or(-1), 0);
        const int megabytes = QRegularExpression(u"MEM=([0-9]+)"_s).match(output).captured(1).toInt();
        // 1536 MiB minus what the kernel reserves; clearly more than the earlier 1024.
        QVERIFY2(megabytes > 1300 && megabytes <= 1536, qPrintable(output));
        // SER-3: the log of the previous run was kept.
        QVERIFY(QFileInfo::exists(env.serialLog(u"life"_s) + u".1"_s));

        session->close();
        const Result<ProcessOutput> stopped = runProcess(u"systemctl"_s, {u"--user"_s, u"stop"_s, env.unitName(u"life"_s)}, 180000);
        QVERIFY(stopped.has_value());
        QCOMPARE(stopped->exitCode, 0);
        QCOMPARE(env.state(u"life"_s), u"stopped"_s);
        const QJsonObject exit = lastExit(u"life"_s);
        QCOMPARE(exit.value("reason"_L1).toString(), u"requested"_s);
        QVERIFY(exit.value("clean"_L1).toBool());
        QVERIFY(fileText(env.serialLog(u"life"_s)).contains(PoweredDown));
    }

    // Scenario 6 (LIFE-10): the guest powers itself off, and reboots.
    void guestInitiatedRebootAndPoweroff()
    {
        bootToLogin(u"life"_s);
        {
            Result<SerialSession> session = SerialSession::open(u"life"_s);
            QVERIFY(session.has_value());
            const qsizetype promptsBefore = fileText(env.serialLog(u"life"_s)).count(u"login: "_s);
            QVERIFY(session->send(u"reboot\n"_s).has_value());
            session->close();
            const QDeadlineTimer deadline(env.bootTimeoutMs());
            while (fileText(env.serialLog(u"life"_s)).count(u"login: "_s) <= promptsBefore && !deadline.hasExpired()) {
                QThread::msleep(500);
            }
            QVERIFY2(fileText(env.serialLog(u"life"_s)).count(u"login: "_s) > promptsBefore, "the guest did not come back after its reboot");
            // A reboot keeps the VM running.
            QCOMPARE(env.state(u"life"_s), u"running"_s);
        }
        Result<SerialSession> session = SerialSession::open(u"life"_s);
        QVERIFY(session.has_value());
        QVERIFY(session->send(u"poweroff\n"_s).has_value());
        session->close();
        QVERIFY(env.waitForState(u"life"_s, u"stopped"_s, 120000));
        const QJsonObject exit = lastExit(u"life"_s);
        QCOMPARE(exit.value("reason"_L1).toString(), u"unrequested"_s);
        QVERIFY(exit.value("clean"_L1).toBool());
    }

    // Scenario 5 (LIFE-7, LIFE-9): forced stop, and a guest that ignores the request.
    void forcedStopAndTimeout()
    {
        QCOMPARE(env.tool({u"start"_s, u"life"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"stop"_s, u"life"_s, u"--force"_s}).exitCode, 0);
        QCOMPARE(env.state(u"life"_s), u"stopped"_s);
        QJsonObject exit = lastExit(u"life"_s);
        QCOMPARE(exit.value("reason"_L1).toString(), u"forced"_s);
        QVERIFY(!exit.value("clean"_L1).toBool());

        // Right after the start the firmware is running, which does not react to the
        // power button, so the stop must run into its timeout.
        QCOMPARE(env.tool({u"set"_s, u"life"_s, u"shutdown-timeout"_s, u"4"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"start"_s, u"life"_s}).exitCode, 0);
        QElapsedTimer timer;
        timer.start();
        const Outcome stopped = env.tool({u"stop"_s, u"life"_s});
        QVERIFY2(stopped.exitCode == 0, qPrintable(stopped.err));
        QVERIFY2(timer.elapsed() >= 3500 && timer.elapsed() < 30000, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(env.state(u"life"_s), u"stopped"_s);
        exit = lastExit(u"life"_s);
        QCOMPARE(exit.value("reason"_L1).toString(), u"timeout"_s);
        QVERIFY(!exit.value("clean"_L1).toBool());
        QCOMPARE(env.tool({u"set"_s, u"life"_s, u"shutdown-timeout"_s, u"90"_s}).exitCode, 0);
    }

    // Scenario 7 (LIFE-6): QEMU killed from outside.
    void qemuKilled()
    {
        QCOMPARE(env.tool({u"start"_s, u"life"_s}).exitCode, 0);
        const QString pid = fileText(env.runtimeDir(u"life"_s) + u"/qemu.pid"_s).trimmed();
        QVERIFY(!pid.isEmpty());
        QCOMPARE(::kill(static_cast<pid_t>(pid.toLongLong()), SIGKILL), 0);
        QVERIFY(env.waitForState(u"life"_s, u"stopped"_s, 30000));
        const QJsonObject exit = lastExit(u"life"_s);
        QVERIFY(!exit.value("clean"_L1).toBool());
        QCOMPARE(exit.value("serviceResult"_L1).toString(), u"signal"_s);
        QCOMPARE(exit.value("exitStatus"_L1).toString(), u"KILL"_s);
        QVERIFY(!QFileInfo::exists(env.runtimeDir(u"life"_s)));
        // The helper went down with it.
        const Result<ProcessOutput> units = runProcess(u"systemctl"_s, {u"--user"_s, u"is-active"_s, env.unitName(u"life"_s)});
        QVERIFY(units->standardOutput.trimmed() != QByteArray("active"));
    }

    // Scenario 9 (LIFE-11): two starts at once.
    void concurrentStarts()
    {
        QProcess first;
        QProcess second;
        for (QProcess *process : {&first, &second}) {
            process->setProcessEnvironment(env.toolEnvironment());
            process->setStandardInputFile(QProcess::nullDevice());
        }
        first.start(QStringLiteral(PVM_CLI_BINARY), {u"start"_s, u"life"_s});
        second.start(QStringLiteral(PVM_CLI_BINARY), {u"start"_s, u"life"_s});
        QVERIFY(first.waitForFinished(180000));
        QVERIFY(second.waitForFinished(180000));
        QList<int> codes{first.exitCode(), second.exitCode()};
        std::ranges::sort(codes);
        QCOMPARE(codes, (QList<int>{0, 4}));
        QCOMPARE(env.state(u"life"_s), u"running"_s);
    }

    // Scenario 8 (LIFE-5): the VM does not depend on the tool that started it.
    void toolKilled()
    {
        // Running already when all scenarios are run, not when this one is run alone.
        if (env.state(u"life"_s) != "running"_L1) {
            QCOMPARE(env.tool({u"start"_s, u"life"_s}).exitCode, 0);
        }
        // A console client killed without warning leaves the VM running.
        QProcess console;
        console.setProcessEnvironment(env.toolEnvironment());
        console.start(QStringLiteral(PVM_CLI_BINARY), {u"console"_s, u"life"_s});
        QVERIFY(console.waitForStarted(10000));
        QThread::msleep(1000);
        console.kill();
        console.waitForFinished(10000);
        QCOMPARE(env.state(u"life"_s), u"running"_s);
        QCOMPARE(env.tool({u"stop"_s, u"life"_s, u"--force"_s}).exitCode, 0);

        // The start command killed part-way: either the VM comes up anyway or it does
        // not exist, and in both cases the next commands work normally.
        QProcess start;
        start.setProcessEnvironment(env.toolEnvironment());
        start.setStandardInputFile(QProcess::nullDevice());
        start.start(QStringLiteral(PVM_CLI_BINARY), {u"start"_s, u"life"_s});
        QVERIFY(start.waitForStarted(10000));
        QThread::msleep(400);
        start.kill();
        start.waitForFinished(10000);
        QThread::msleep(3000);
        const QString state = env.state(u"life"_s);
        QVERIFY2(state == u"running"_s || state == u"stopped"_s || state == u"starting"_s, qPrintable(state));
        if (state == u"stopped"_s) {
            QCOMPARE(env.tool({u"start"_s, u"life"_s}).exitCode, 0);
        }
        QVERIFY(env.waitForState(u"life"_s, u"running"_s, 60000));
        QCOMPARE(env.tool({u"stop"_s, u"life"_s, u"--force"_s}).exitCode, 0);
        QCOMPARE(env.state(u"life"_s), u"stopped"_s);
    }

    // Scenario 15 (LIFE-15): leftovers of a crash are cleaned up by the next start.
    void staleRuntimeDirectory()
    {
        const QString runtimeDir = env.runtimeDir(u"life"_s);
        QVERIFY(QDir().mkpath(runtimeDir));
        QFile junk(runtimeDir + u"/qmp-ctl.sock"_s);
        QVERIFY(junk.open(QIODevice::WriteOnly));
        junk.write("not a socket");
        junk.close();
        QFile marker(runtimeDir + u"/stop-forced"_s);
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.close();

        QCOMPARE(env.tool({u"start"_s, u"life"_s}).exitCode, 0);
        QCOMPARE(env.state(u"life"_s), u"running"_s);
        QVERIFY(!QFileInfo::exists(runtimeDir + u"/stop-forced"_s));
        // A graceful stop works, so the stale marker really is gone.
        QCOMPARE(env.tool({u"set"_s, u"life"_s, u"shutdown-timeout"_s, u"3"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"stop"_s, u"life"_s, u"--force"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"set"_s, u"life"_s, u"shutdown-timeout"_s, u"90"_s}).exitCode, 0);
    }

    // Scenario 14 (LIFE-13): autostart continues past a VM that cannot start.
    void autostart()
    {
        QVERIFY(env.createVm(u"auto-broken"_s).has_value());
        QVERIFY(env.createVm(u"auto-good"_s).has_value());
        QVERIFY(env.createVm(u"auto-off"_s).has_value());
        QCOMPARE(env.tool({u"set"_s, u"auto-broken"_s, u"autostart"_s, u"on"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"set"_s, u"auto-good"_s, u"autostart"_s, u"on"_s}).exitCode, 0);
        QVERIFY(QFile::remove(env.overlayOf(u"auto-broken"_s)));

        const Outcome outcome = env.tool({u"autostart"_s, u"run"_s});
        QCOMPARE(outcome.exitCode, 1);
        QVERIFY2(outcome.err.contains(u"auto-broken"_s), qPrintable(outcome.err));
        QCOMPARE(env.state(u"auto-good"_s), u"running"_s);
        QCOMPARE(env.state(u"auto-broken"_s), u"stopped"_s);
        // A VM that is not marked is left alone.
        QCOMPARE(env.state(u"auto-off"_s), u"stopped"_s);

        // Running it again while the VM is up changes nothing and reports only the broken one.
        QCOMPARE(env.tool({u"autostart"_s, u"run"_s}).exitCode, 1);
        QCOMPARE(env.state(u"auto-good"_s), u"running"_s);
        QCOMPARE(env.tool({u"stop"_s, u"auto-good"_s, u"--force"_s}).exitCode, 0);
    }
};

QTEST_GUILESS_MAIN(LifecycleITest)

#include "lifecycleitest.moc"
