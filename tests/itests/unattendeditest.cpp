// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Microsoft Windows that installs itself (specification 012, UNA). One run is one installation, which takes long, so
// this suite is no part of the gate. It needs an ISO file that only the user can provide:
//
//   PVM_TEST_WINDOWS_ISO      the ISO file
//   PVM_TEST_WINDOWS_EDITION  an edition on it, as "plasma-vm os editions" lists them
//   PVM_TEST_WINDOWS_OS       the system, such as win11 or win2k25
//   PVM_TEST_DRIVERS_ISO      the CD with the VirtIO drivers; without it the installation uses SATA
//
// The account and the password are invented.

#include "itestsupport.h"

#include "config/vmstore.h"
#include "qemu/commandline.h"
#include "qmp/qemuguestagent.h"
#include "util/fileio.h"

#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QJsonArray>
#include <QTest>
#include <QThread>

#include <cstdlib>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

constexpr QByteArrayView Secret("Invented-Password-7");
constexpr int InstallMinutes = 50;

} // namespace

class UnattendedITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

    /// Runs a line of PowerShell in the guest and returns what it prints.
    [[nodiscard]] Result<QString> powershell(const QString &name, const QString &line) const
    {
        Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(CommandLine::guestAgentSocket(env.runtimeDir(name)));
        if (!agent) {
            return fail(agent.error());
        }
        const Result<QJsonValue> started =
            agent->execute(u"guest-exec"_s,
                           {{u"path"_s, u"powershell.exe"_s}, {u"arg"_s, QJsonArray{u"-NoProfile"_s, u"-Command"_s, line}}, {u"capture-output"_s, true}});
        if (!started) {
            return fail(started.error());
        }
        const QDeadlineTimer deadline(120000);
        while (!deadline.hasExpired()) {
            QThread::msleep(500);
            const Result<QJsonValue> state = agent->execute(u"guest-exec-status"_s, {{u"pid"_s, started->toObject().value("pid"_L1)}});
            if (state && state->toObject().value("exited"_L1).toBool()) {
                return QString::fromUtf8(QByteArray::fromBase64(state->toObject().value("out-data"_L1).toString().toLatin1())).trimmed();
            }
        }
        return fail(ErrorCode::Timeout, u"PowerShell did not end"_s);
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // UNL-1, UNL-2: Debian or Fedora, from PVM_TEST_LINUX_ISO, with the desktop of PVM_TEST_LINUX_DESKTOP (none).
    void installsLinux()
    {
        const QString iso = qEnvironmentVariable("PVM_TEST_LINUX_ISO");
        if (iso.isEmpty()) {
            QSKIP("PVM_TEST_LINUX_ISO is not set");
        }
        const QString name = u"linux"_s;
        const Outcome created = env.tool({u"create"_s,
                                          name,
                                          u"--os"_s,
                                          qEnvironmentVariable("PVM_TEST_LINUX_OS", u"debian13"_s),
                                          u"--iso"_s,
                                          iso,
                                          u"--firmware"_s,
                                          u"uefi"_s,
                                          u"--memory"_s,
                                          u"4G"_s,
                                          u"--cores"_s,
                                          u"4"_s,
                                          u"--unattended"_s,
                                          qEnvironmentVariable("PVM_TEST_LINUX_DESKTOP", u"none"_s),
                                          u"--user"_s,
                                          u"tester"_s,
                                          u"--computer-name"_s,
                                          u"invented.example.org"_s,
                                          u"--keyboard"_s,
                                          u"us(intl)"_s,
                                          u"--region"_s,
                                          u"de-DE"_s,
                                          u"--time-zone"_s,
                                          u"Asia/Tokyo"_s,
                                          u"--password-stdin"_s},
                                         240000,
                                         {},
                                         Secret.toByteArray() + '\n');
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        env.adopt(name);
        const QString folder = env.folderOf(name);
        // UNL-2: only its hash is on the disc.
        QVERIFY(!readFileLimited(folder + u"/unattended.iso"_s, 32LL * 1024 * 1024).value_or(Secret.toByteArray()).contains(Secret.toByteArray()));
        const Outcome started = env.tool({u"start"_s, name});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        const auto state = [this, &name] {
            return env.tool({u"unattended"_s, u"status"_s, name, u"--json"_s}).json().value("state"_L1).toString();
        };
        const QDeadlineTimer deadline(InstallMinutes * 60 * 1000);
        while (state() == "installing"_L1 && !deadline.hasExpired() && env.state(name) == "running"_L1) {
            QThread::sleep(5);
            env.keepScreenshot(name);
        }
        QVERIFY2(state() != "installing"_L1, qPrintable(env.state(name)));
        QVERIFY(!QFileInfo::exists(folder + u"/unattended.iso"_s));

        const auto ask = [this, &name](const QString &command) {
            Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(CommandLine::guestAgentSocket(env.runtimeDir(name)));
            const Result<QJsonValue> answer = agent ? agent->execute(command) : fail(agent.error());
            return answer ? answer->toObject() : QJsonObject();
        };
        QCOMPARE(ask(u"guest-get-host-name"_s).value("host-name"_L1).toString().section(u'.', 0, 0), u"invented"_s);
        QCOMPARE(ask(u"guest-get-timezone"_s).value("offset"_L1).toInt(), 9 * 3600);
        const QString system = ask(u"guest-get-osinfo"_s).value("id"_L1).toString();
        if (system == "debian"_L1) {
            // Fedora does not let the agent run a command.
            const Outcome looked = env.tool({u"run"_s,
                                             u"--shell"_s,
                                             name,
                                             u"--"_s,
                                             u"id -Gn tester; . /etc/default/locale; echo $LANG; . /etc/default/keyboard; echo $XKBLAYOUT/$XKBVARIANT; "
                                             "grep -c '^root:[!*]' /etc/shadow; hostname -f; grep -rl 'PVM\\|preseed.cfg' /etc/fstab; echo end"_s});
            QCOMPARE(looked.exitCode, 0);
            for (const QString &line : {u"sudo"_s, u"de_DE.UTF-8"_s, u"us/intl"_s, u"\n1\n"_s, u"invented.example.org"_s}) {
                QVERIFY2(looked.out.contains(line), qPrintable(looked.out));
            }
        }
        // The drive goes with the next stop, and the machine then starts from its disk.
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        QVERIFY(env.waitForState(name, u"stopped"_s, 90000));
        const auto hasDrive = [&folder] {
            const Result<VmConfig> config = VmStore::load(folder);
            return !config || config->cdroms.size() != 1;
        };
        QTRY_VERIFY_WITH_TIMEOUT(!hasDrive(), 10000);
        QCOMPARE(env.tool({u"start"_s, name}).exitCode, 0);
        QTRY_COMPARE_WITH_TIMEOUT(ask(u"guest-get-osinfo"_s).value("id"_L1).toString(), system, env.bootTimeoutMs());
    }

    void installs()
    {
        if (qEnvironmentVariableIsEmpty("PVM_TEST_WINDOWS_ISO")) {
            QSKIP("PVM_TEST_WINDOWS_ISO is not set");
        }
        const QString name = u"unattended"_s;
        const QString drivers = qEnvironmentVariable("PVM_TEST_DRIVERS_ISO");
        const QString script = env.workDir() + u"/own.ps1"_s;
        QVERIFY(writeFileAtomic(script, "Set-Content -Path C:\\own.txt -Value 'own script'\r\n").has_value());
        QStringList arguments{u"create"_s,
                              name,
                              u"--os"_s,
                              qEnvironmentVariable("PVM_TEST_WINDOWS_OS", u"win11"_s),
                              u"--iso"_s,
                              qEnvironmentVariable("PVM_TEST_WINDOWS_ISO"),
                              u"--memory"_s,
                              u"6G"_s,
                              u"--cores"_s,
                              u"4"_s,
                              u"--unattended"_s,
                              qEnvironmentVariable("PVM_TEST_WINDOWS_EDITION"),
                              u"--user"_s,
                              u"tester"_s,
                              u"--computer-name"_s,
                              u"INVENTED-PC"_s,
                              u"--keyboard"_s,
                              u"de"_s,
                              u"--region"_s,
                              u"en-GB"_s,
                              u"--time-zone"_s,
                              u"Asia/Tokyo"_s,
                              u"--script"_s,
                              script,
                              u"--password-stdin"_s};
        if (!drivers.isEmpty()) {
            arguments += {u"--drivers-iso"_s, drivers};
        }
        const Outcome created = env.tool(arguments, 240000, {}, Secret.toByteArray() + '\n');
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        env.adopt(name);
        const Outcome started = env.tool({u"start"_s, name});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));

        // UNA-9, UNA-10: it says itself when it is ready, and the answers are gone then.
        const auto state = [this, &name] {
            return env.tool({u"unattended"_s, u"status"_s, name, u"--json"_s}).json().value("state"_L1).toString();
        };
        const QDeadlineTimer deadline(InstallMinutes * 60 * 1000);
        while (state() == "installing"_L1 && !deadline.hasExpired() && env.state(name) == "running"_L1) {
            if (drivers.isEmpty() && deadline.remainingTime() < 60000) {
                break;
            }
            QThread::sleep(10);
        }
        env.keepScreenshot(name);
        if (drivers.isEmpty()) {
            // Without the agent only a person can see it. Look at the picture.
            QCOMPARE(env.tool({u"unattended"_s, u"ready"_s, name}).exitCode, 0);
        }
        QVERIFY2(state() != "installing"_L1, qPrintable(env.state(name)));
        QVERIFY(!QFileInfo::exists(env.folderOf(name) + u"/unattended.iso"_s));
        for (const CdromConfig &cdrom : VmStore::load(env.folderOf(name))->cdroms) {
            QVERIFY(cdrom.file.isEmpty());
        }
        if (drivers.isEmpty()) {
            return;
        }

        const auto answer = [this, &name](const QString &line) {
            Result<QString> text = powershell(name, line);
            // Windows is busy just after the installation, and can leave the agent waiting for a moment.
            const QDeadlineTimer patience(180000);
            while (!text && !patience.hasExpired()) {
                qInfo().noquote() << "no answer:" << text.error().fullText() << "to" << line.left(60);
                QThread::sleep(5);
                text = powershell(name, line);
            }
            return text ? *text : text.error().fullText();
        };
        QCOMPARE(answer(u"$env:COMPUTERNAME"_s), u"INVENTED-PC"_s);
        QCOMPARE(answer(u"Get-Content C:\\own.txt"_s), u"own script"_s);
        QCOMPARE(answer(u"(Get-TimeZone).Id"_s), u"Tokyo Standard Time"_s);
        qInfo().noquote() << "Started:" << answer(u"(Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString('s') + ' now ' + (Get-Date -Format s)"_s);
        const auto clockIsRight = [&answer] {
            const qint64 inGuest = answer(u"[DateTimeOffset]::UtcNow.ToUnixTimeSeconds()"_s).toLongLong();
            return std::abs(inGuest - QDateTime::currentSecsSinceEpoch()) < 120;
        };
        QVERIFY(clockIsRight());
        QCOMPARE(answer(u"(Get-LocalUser tester).Enabled"_s), u"True"_s);
        // The languages of the account that was made, and no device without a driver.
        QVERIFY(answer(u"Get-ItemPropertyValue 'Registry::HKEY_USERS\\.DEFAULT\\Keyboard Layout\\Preload' 1"_s).endsWith("0407"_L1));
        // Server Core has no driver for any sound card.
        const QString except = qEnvironmentVariable("PVM_TEST_WINDOWS_EDITION").endsWith(u"CORE"_s) ? u"VEN_8086&DEV_293E"_s : u"none"_s;
        QCOMPARE(answer(u"(Get-PnpDevice -PresentOnly | Where-Object { $_.Status -eq 'Error' -and $_.InstanceId -notmatch '%1' } | "
                        "ForEach-Object { $_.FriendlyName + ' ' + $_.InstanceId + ' ' + $_.Problem }) -join '; '"_s.arg(except)),
                 QString());
        qInfo().noquote() << "Started:" << answer(u"(Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString('s') + ' now ' + (Get-Date -Format s)"_s);
        // UNA-8: the password stays in no file of the installation, also not as the text that Setup makes of it.
        const QString encoded = QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(QString(QLatin1StringView(Secret) + "Password"_L1).utf16()),
                                                               static_cast<qsizetype>(Secret.size() + 8) * 2)
                                                        .toBase64());
        const QString found = answer(
            u"$places = 'C:\\Windows\\Panther', 'C:\\Windows\\System32\\Sysprep', 'C:\\Windows\\Temp', 'C:\\Users\\tester\\AppData\\Local\\Temp'; "
            "(Get-ChildItem $places -Recurse -File -ErrorAction SilentlyContinue | "
            "Select-String -SimpleMatch -List -Pattern '%1', '%2' -ErrorAction SilentlyContinue).Path -join ';'"_s.arg(QLatin1StringView(Secret), encoded));
        QVERIFY2(found.isEmpty(), qPrintable(found));
        // Nor for another login that nobody asked for. The agent may look where Windows keeps its secrets.
        const QString logon = u"$logon = Get-ItemProperty 'HKLM:\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon'; "_s;
        QCOMPARE(answer(logon + u"\"$($logon.AutoAdminLogon) $($logon.DefaultPassword) $($logon.AutoLogonCount)\""_s), u"0"_s);
        QCOMPARE(answer(u"Test-Path 'Registry::HKEY_LOCAL_MACHINE\\SECURITY\\Policy\\Secrets\\DefaultPassword'"_s), u"False"_s);
        QCOMPARE(env.tool({u"stop"_s, name}, 600000).exitCode, 0);
        QVERIFY(env.waitForState(name, u"stopped"_s, 300000));

        // The clock is right again after a start.
        const auto agentAnswers = [this](const QString &vm) {
            const QDeadlineTimer patience(600000);
            while (!powershell(vm, u"'ready'"_s) && !patience.hasExpired()) {
                QThread::sleep(5);
            }
            return !patience.hasExpired();
        };
        QCOMPARE(env.tool({u"start"_s, name}).exitCode, 0);
        QVERIFY(agentAnswers(name));
        QVERIFY(clockIsRight());

        // TPL-6: sysprep, and a computer of its own from the template.
        const QString encryption =
            u"Get-BitLockerVolume | ForEach-Object { \"$($_.MountPoint) $($_.VolumeStatus) $($_.ProtectionStatus) $($_.EncryptionPercentage)\" }"_s;
        qInfo().noquote() << "BitLocker:" << answer(encryption);
        qInfo().noquote() << "Network:" << answer(u"(Get-NetAdapter | ForEach-Object { $_.Name + ' ' + $_.Status }) -join '; '"_s);
        const Outcome made = env.tool({u"template"_s, u"make"_s, name, u"--sysprep"_s, u"--yes"_s}, 1200000);
        if (made.exitCode != 0) {
            qInfo().noquote() << "BitLocker:" << answer(encryption);
            qInfo().noquote() << answer(u"Get-Content C:\\Windows\\System32\\Sysprep\\Panther\\setuperr.log -Tail 25"_s);
        }
        QVERIFY2(made.exitCode == 0, qPrintable(made.err));
        const QString second = u"second"_s;
        const Outcome copied = env.tool({u"template"_s, u"new"_s, name, second});
        QVERIFY2(copied.exitCode == 0, qPrintable(copied.err));
        env.adopt(second);
        QCOMPARE(env.tool({u"start"_s, second}).exitCode, 0);
        // The agent already answers while Windows gets ready, with the old name and before another restart.
        QString newName;
        const QDeadlineTimer patience(900000);
        while ((newName.isEmpty() || newName == "INVENTED-PC"_L1) && !patience.hasExpired()) {
            QThread::sleep(5);
            newName = powershell(second, u"$env:COMPUTERNAME"_s).value_or(QString());
        }
        env.keepScreenshot(second);
        QVERIFY2(!newName.isEmpty() && newName != "INVENTED-PC"_L1, qPrintable(newName));
    }
};

QTEST_GUILESS_MAIN(UnattendedITest)

#include "unattendeditest.moc"
