// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "itestsupport.h"

#include "config/vmstore.h"
#include "util/fileio.h"

#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTest>
#include <QThread>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

const QRegularExpression LoginPrompt(u"login: "_s);

} // namespace

/// CD drives, disk import, the upgrade from version 0.1.0, screenshots and keys.
class MediaITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

    QString m_error;

    bool created(const QString &name)
    {
        const Status status = env.createVm(name);
        m_error = status ? QString() : status.error().fullText();
        return status.has_value();
    }

    /// Waits until @p command succeeds in the guest.
    static bool eventually(SerialSession &shell, const QString &command)
    {
        for (int attempt = 0; attempt < 40; ++attempt) {
            if (shell.run(command).value_or(-1) == 0) {
                return true;
            }
            QThread::msleep(500);
        }
        return false;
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

    // CD-1, CD-4: the new disk is empty, so the firmware goes on to the CD.
    void bootsFromCdWhileTheDiskIsEmpty()
    {
        const QString iso = env.workDir() + u"/boot, one.iso"_s;
        QVERIFY(writeBootableIso(iso, u"FIRST"_s, "CD-BOOT-OK\r\n").has_value());
        const Outcome created = env.tool(
            {u"create"_s, u"cdboot"_s, u"--iso"_s, iso, u"--disk"_s, u"1G"_s, u"--memory"_s, u"256M"_s, u"--nic"_s, u"none"_s, u"--accel"_s, env.accel()});
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        const Outcome started = env.tool({u"start"_s, u"cdboot"_s});
        const bool seen = started.exitCode == 0 && env.waitForLog(u"cdboot"_s, QRegularExpression(u"CD-BOOT-OK"_s), 30000);
        (void)env.tool({u"stop"_s, u"cdboot"_s, u"--force"_s});
        const Outcome deleted = env.tool({u"delete"_s, u"cdboot"_s, u"--yes"_s});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(seen);
        QCOMPARE(deleted.exitCode, 0);
        QVERIFY(QFile::exists(iso));
    }

    // CD-2: changing and ejecting while a guest runs, also when it holds the drive.
    void changesTheCdOfARunningGuest()
    {
        const QString first = env.workDir() + u"/first.iso"_s;
        const QString second = env.workDir() + u"/second.iso"_s;
        QVERIFY(writeBootableIso(first, u"FIRST"_s, "1").has_value());
        QVERIFY(writeBootableIso(second, u"SECOND"_s, "2").has_value());
        QVERIFY2(created(u"cds"_s), qPrintable(m_error));
        QCOMPARE(env.tool({u"cd"_s, u"add"_s, u"cds"_s, first}).exitCode, 0);
        QCOMPARE(env.tool({u"cd"_s, u"add"_s, u"cds"_s}).exitCode, 0);
        QVERIFY(env.tool({u"start"_s, u"cds"_s}).exitCode == 0);
        QVERIFY(env.waitForLog(u"cds"_s, LoginPrompt, env.bootTimeoutMs()));
        Result<SerialSession> shell = SerialSession::open(u"cds"_s);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));

        const QString holdsFirst = u"dd if=/dev/sr0 bs=2048 skip=16 count=1 2>/dev/null | grep -q FIRST"_s;
        const QString holdsSecond = u"dd if=/dev/sr0 bs=2048 skip=16 count=1 2>/dev/null | grep -q SECOND"_s;
        QVERIFY(eventually(*shell, holdsFirst));
        const Outcome changed = env.tool({u"cd"_s, u"insert"_s, u"cds"_s, u"cd0"_s, second, u"--force"_s});
        QVERIFY2(changed.exitCode == 0, qPrintable(changed.err));
        QVERIFY(eventually(*shell, holdsSecond));
        QVERIFY(!env.status(u"cds"_s).value("pendingChanges"_L1).toBool());

        // Into the drive that started empty.
        QCOMPARE(env.tool({u"cd"_s, u"insert"_s, u"cds"_s, u"cd1"_s, first}).exitCode, 0);
        QVERIFY(eventually(*shell, u"dd if=/dev/sr1 bs=2048 skip=16 count=1 2>/dev/null | grep -q FIRST"_s));

        // A guest that has the CD open keeps the tray locked. Normally udev in the guest hears
        // the request and releases it; without udev nobody does.
        QCOMPARE(shell->run(u"systemctl stop 'systemd-udevd*.socket' systemd-udevd.service; (sleep 600 < /dev/sr0 &) && sleep 1"_s).value_or(-1), 0);
        const Outcome refused = env.tool({u"cd"_s, u"eject"_s, u"cds"_s, u"cd0"_s});
        QCOMPARE(refused.exitCode, 4);
        QVERIFY(refused.err.contains(u"--force"_s));
        QVERIFY(eventually(*shell, holdsSecond));
        QCOMPARE(env.tool({u"cd"_s, u"eject"_s, u"cds"_s, u"cd0"_s, u"--force"_s}).exitCode, 0);
        QVERIFY(eventually(*shell, u"! "_s + holdsSecond));
        const Result<VmConfig> config = VmStore::load(env.folderOf(u"cds"_s));
        QVERIFY(config.has_value());
        QVERIFY(config->cdroms.at(0).file.isEmpty());
        QCOMPARE(config->cdroms.at(1).file, first);
        QVERIFY(!env.status(u"cds"_s).value("pendingChanges"_L1).toBool());
    }

    // IMP-1: an imported VirtualBox image boots.
    void importedImageBoots()
    {
        QVERIFY2(created(u"source"_s), qPrintable(m_error));
        const QString vdi = env.workDir() + u"/from-virtualbox.vdi"_s;
        QCOMPARE(QProcess::execute(u"qemu-img"_s, {u"convert"_s, u"-O"_s, u"vdi"_s, env.overlayOf(u"source"_s), vdi}), 0);
        const Outcome created = env.tool({u"create"_s, u"imported"_s, u"--import"_s, vdi, u"--memory"_s, u"1G"_s, u"--accel"_s, env.accel()});
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        QVERIFY(QFile::remove(vdi));
        const Outcome started = env.tool({u"start"_s, u"imported"_s});
        const bool booted = started.exitCode == 0 && env.waitForLog(u"imported"_s, QRegularExpression(u"systemd\\[1\\]"_s), env.bootTimeoutMs());
        (void)env.tool({u"stop"_s, u"imported"_s, u"--force"_s});
        (void)env.tool({u"delete"_s, u"imported"_s, u"--yes"_s});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(booted);
    }

    // CFG-21, CFG-25 and CFG-30: a VM of an earlier version runs, is saved in the new format, and
    // has the same hardware in the guest.
    void upgradedVmKeepsItsHardware_data()
    {
        QTest::addColumn<int>("format");
        QTest::newRow("0.1.0") << 1;
        QTest::newRow("0.2.0") << 2;
        QTest::newRow("0.3.1") << 3;
        QTest::newRow("0.4.0") << 4;
        QTest::newRow("0.5.0") << 5;
        QTest::newRow("0.5.1") << 6;
        QTest::newRow("0.5.2") << 7;
        QTest::newRow("0.6.0") << 8;
        QTest::newRow("0.7.0") << 9;
        QTest::newRow("0.8.0") << 10;
        QTest::newRow("0.9.0") << 11;
        QTest::newRow("0.10.0") << 12;
    }

    void upgradedVmKeepsItsHardware()
    {
        QFETCH(int, format);
        // What a failure of the version before this one left, so that it does not fail all others.
        (void)env.tool({u"stop"_s, u"old"_s, u"--force"_s});
        (void)env.tool({u"delete"_s, u"old"_s, u"--yes"_s});
        QVERIFY2(created(u"old"_s), qPrintable(m_error));
        const QString path = VmStore::configPath(env.folderOf(u"old"_s));
        QJsonObject json = QJsonDocument::fromJson(*readFileLimited(path, MaxConfigBytes)).object();
        json.insert(u"formatVersion"_s, format);
        QJsonArray nics = json.value("nics"_L1).toArray();
        for (QJsonValueRef nic : nics) {
            QJsonObject card = nic.toObject();
            if (format < 4) {
                card.remove("cable"_L1);
            }
            if (format < 7) {
                card.remove("mtu"_L1);
            }
            nic = card;
        }
        json.insert(u"nics"_s, nics);
        QJsonArray disks = json.value("disks"_L1).toArray();
        for (QJsonValueRef disk : disks) {
            QJsonObject options = disk.toObject();
            if (format < 7) {
                for (const QString &key : {u"cache"_s, u"ssd"_s, u"ioThread"_s}) {
                    options.remove(key);
                }
            }
            options.remove("encrypted"_L1);
            disk = options;
        }
        json.insert(u"disks"_s, disks);
        const auto removeFrom = [&json](const QString &object, const QString &key) {
            QJsonObject changed = json.value(object).toObject();
            changed.remove(key);
            json.insert(object, changed);
        };
        json.remove("parallelPort"_L1);
        json.remove("template"_L1);
        removeFrom(u"input"_s, u"keyboardLayout"_s);
        removeFrom(u"cpu"_s, u"hypervFunctions"_s);
        for (const QString &key : {u"board"_s, u"chassis"_s, u"firmware"_s, u"texts"_s}) {
            removeFrom(u"smbios"_s, key);
        }
        // New since 0.13.0 and 0.14.0.
        for (const QString &key : {u"cards"_s, u"memoryBlock"_s, u"smartcard"_s, u"spiceScreen"_s, u"vsock"_s}) {
            json.remove(key);
        }
        for (const QString &key : {u"autoSnapshots"_s, u"pauseAtSleep"_s}) {
            removeFrom(u"lifecycle"_s, key);
        }
        for (const QString &key : {u"acceleration"_s, u"renderCard"_s}) {
            removeFrom(u"video"_s, key);
        }
        // Every VM of 0.6.0 has these, also when it does not use them.
        if (format < 8) {
            json.remove("guestAgents"_L1);
            removeFrom(u"sound"_s, u"microphone"_s);
        }
        if (format < 11) {
            for (const QString &key : {u"hostShare"_s, u"smbios"_s, u"watchdog"_s}) {
                json.remove(key);
            }
            removeFrom(u"machine"_s, u"iommu"_s);
            removeFrom(u"cpu"_s, u"features"_s);
        }
        if (format < 10) {
            removeFrom(u"input"_s, u"usbPorts"_s);
            json.remove("usbDevices"_L1);
            json.remove("sharedFolders"_L1);
        }
        if (format < 9) {
            removeFrom(u"cpu"_s, u"inUse"_s);
            removeFrom(u"memory"_s, u"maximumMiB"_s);
        }
        if (format < 7) {
            for (const QString &key : {u"startOrder"_s, u"startDelaySec"_s, u"protected"_s}) {
                removeFrom(u"lifecycle"_s, key);
            }
        }
        if (format < 6) {
            removeFrom(u"cpu"_s, u"numa"_s);
        }
        if (format < 5) {
            removeFrom(u"video"_s, u"screens"_s);
        }
        if (format < 3) {
            for (const QString &key : {u"floppies"_s, u"sound"_s, u"tpm"_s, u"uefi"_s}) {
                json.remove(key);
            }
            removeFrom(u"machine"_s, u"clock"_s);
            removeFrom(u"cpu"_s, u"hyperv"_s);
            removeFrom(u"input"_s, u"usbController"_s);
        }
        if (format == 1) {
            for (const QString &key : {u"cdroms"_s, u"video"_s, u"input"_s}) {
                json.remove(key);
            }
        }
        QVERIFY(writeFileAtomic(path, QJsonDocument(json).toJson()).has_value());

        const QString backup = path + u".v%1.bak"_s.arg(format);
        QStringList seen;
        for (int run = 0; run < 2; ++run) {
            const Outcome started = env.tool({u"start"_s, u"old"_s});
            QVERIFY2(started.exitCode == 0, qPrintable(started.err));
            QVERIFY(env.waitForLog(u"old"_s, LoginPrompt, env.bootTimeoutMs()));
            Result<SerialSession> shell = SerialSession::open(u"old"_s);
            QVERIFY(shell.has_value());
            QString devices;
            QCOMPARE(shell->run(u"(cd /sys/bus/pci/devices; for d in *; do echo $d $(cat $d/vendor $d/device); done) | sort"_s, &devices).value_or(-1), 0);
            // The answer without the echo of the command line.
            static const QRegularExpression deviceLine(u"0000:[0-9a-f:.]+ 0x[0-9a-f]{4} 0x[0-9a-f]{4}"_s);
            QStringList lines;
            for (auto matches = deviceLine.globalMatch(devices); matches.hasNext();) {
                lines.append(matches.next().captured());
            }
            seen.append(lines.join(u'\n'));
            shell->close();
            QCOMPARE(env.tool({u"stop"_s, u"old"_s}).exitCode, 0);
            if (run == 0) {
                QVERIFY(!QFile::exists(backup));
                QCOMPARE(env.tool({u"set"_s, u"old"_s, u"description"_s, u"saved again"_s}).exitCode, 0);
                QVERIFY(QFile::exists(backup));
            }
        }
        QVERIFY(seen.at(0).contains(u"0000:00:01.0"_s));
        QCOMPARE(seen.at(0), seen.at(1));
        QCOMPARE(env.tool({u"delete"_s, u"old"_s, u"--yes"_s}).exitCode, 0);
    }

    // CLI-10: the screen as an image, and keys that arrive.
    void screenshotAndKeys()
    {
        QVERIFY2(created(u"keys"_s), qPrintable(m_error));
        QVERIFY(env.tool({u"start"_s, u"keys"_s}).exitCode == 0);
        QVERIFY(env.waitForLog(u"keys"_s, LoginPrompt, env.bootTimeoutMs()));
        const QString file = env.workDir() + u"/screen.png"_s;
        const Outcome shot = env.tool({u"screenshot"_s, u"keys"_s, file});
        QVERIFY2(shot.exitCode == 0, qPrintable(shot.err));
        const QImage image(file);
        QVERIFY(image.width() >= 640 && image.height() >= 400);

        Result<SerialSession> shell = SerialSession::open(u"keys"_s);
        QVERIFY(shell.has_value());
        QVERIFY(env.tool({u"send-keys"_s, u"keys"_s, u"alt-f3"_s}).exitCode == 0);
        QVERIFY(eventually(*shell, u"test \"$(cat /sys/class/tty/tty0/active)\" = tty3"_s));
        QCOMPARE(env.tool({u"send-keys"_s, u"keys"_s, u"no_such_key"_s}).exitCode, 1);
    }
};

QTEST_GUILESS_MAIN(MediaITest)

#include "mediaitest.moc"
