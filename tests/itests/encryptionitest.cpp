// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests of encrypted disks and of speed limits (STO-10 to STO-16): a guest that starts from
// an encrypted disk, everything that works with such a disk, and that the password is nowhere.

#include "itestsupport.h"
#include "manage/encrypteddisks.h"

#include "util/process.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

namespace
{

const QByteArray First = QByteArrayLiteral("correct horse 7");
const QByteArray Second = QByteArrayLiteral("battery staple 8");

} // namespace

class EncryptionITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();
    const QString name = u"locked"_s;

    /// With the password on the standard input.
    Outcome with(const QByteArray &passwords, const QStringList &arguments)
    {
        return env.tool(arguments + QStringList{u"--password-stdin"_s}, 240000, {}, passwords + '\n');
    }

    static QString why(const Outcome &outcome)
    {
        return u"%1: "_s.arg(outcome.exitCode) + outcome.out + outcome.err;
    }

    Result<SerialSession> boot(const QString &vm, const QByteArray &password)
    {
        const Outcome started = with(password, {u"start"_s, vm});
        if (started.exitCode != 0) {
            return fail(ErrorCode::Failure, u"start failed"_s, {started.err});
        }
        if (!env.waitForLog(vm, QRegularExpression(u"login: "_s), env.bootTimeoutMs())) {
            return fail(ErrorCode::Timeout, u"no login prompt"_s);
        }
        return SerialSession::open(vm);
    }

    QString fileOf(const QString &vm, int disk)
    {
        return env.tool({u"disk"_s, u"list"_s, vm, u"--json"_s}).json().value("disks"_L1).toArray().at(disk).toObject().value("file"_L1).toString();
    }

    /// Every place where a password could be left behind.
    QString placeOf(const QByteArray &password)
    {
        for (const QString &folder : {env.workDir(), env.runtimeDir(name)}) {
            QDirIterator files(folder, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
            while (files.hasNext()) {
                QFile file(files.next());
                if (file.size() < 16LL * 1024 * 1024 && file.open(QIODevice::ReadOnly) && file.readAll().contains(password)) {
                    return file.fileName();
                }
            }
        }
        const Result<ProcessOutput> unit = runProcess(u"systemctl"_s, {u"--user"_s, u"show"_s, env.unitName(name)});
        const Result<ProcessOutput> journal =
            runProcess(u"journalctl"_s, {u"--user"_s, u"-u"_s, env.unitName(name), u"-o"_s, u"export"_s}, 30000, 64LL * 1024 * 1024);
        if (!unit || !journal || unit->standardOutput.contains(password) || journal->standardOutput.contains(password)) {
            return u"systemd"_s;
        }
        const QByteArray pid = runProcess(u"systemctl"_s, {u"--user"_s, u"show"_s, u"-P"_s, u"MainPID"_s, env.unitName(name)})->standardOutput.trimmed();
        for (const char *what : {"cmdline", "environ"}) {
            QFile file(u"/proc/%1/%2"_s.arg(QString::fromLatin1(pid), QString::fromLatin1(what)));
            if (!file.open(QIODevice::ReadOnly)) {
                return u"unreadable: "_s + file.fileName();
            }
            const QByteArray content = file.readAll();
            if (content.isEmpty() || content.contains(password)) {
                return file.fileName();
            }
        }
        return {};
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

    // STO-11, STO-12, STO-14: the system of the guest is an encrypted copy, with a second encrypted disk.
    void startsFromAnEncryptedDisk()
    {
        const Status created = env.createVm(name, {u"--machine"_s, u"q35"_s, u"--firmware"_s, u"uefi"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const QString plain = env.overlayOf(name);
        // The image is known to be good, so that its format needs no question.
        const Outcome imported = with(First, {u"disk"_s, u"import"_s, name, plain, u"--format"_s, u"qcow2"_s, u"--encrypt"_s});
        // An overlay refers to another image, which an import refuses.
        QVERIFY(imported.exitCode != 0);
        const QString whole = env.workDir() + u"/whole.qcow2"_s;
        const Result<ProcessOutput> flat = runProcess(u"qemu-img"_s, {u"convert"_s, u"-O"_s, u"qcow2"_s, plain, whole}, 120000);
        QVERIFY(flat && flat->exitCode == 0);
        const Outcome copied = with(First, {u"disk"_s, u"import"_s, name, whole, u"--format"_s, u"qcow2"_s, u"--encrypt"_s});
        QVERIFY2(copied.exitCode == 0, qPrintable(why(copied)));
        QVERIFY2(QFile::remove(whole), "the plain copy stays");
        QCOMPARE(env.tool({u"disk"_s, u"remove"_s, name, u"disk0"_s}).exitCode, 0);
        // The second one gets the password of the first, and another one is refused.
        QVERIFY(with(Second, {u"disk"_s, u"add"_s, name, u"--create"_s, u"300M"_s, u"--encrypt"_s}).exitCode != 0);
        const Outcome added = with(First, {u"disk"_s, u"add"_s, name, u"--create"_s, u"300M"_s, u"--encrypt"_s});
        QVERIFY2(added.exitCode == 0, qPrintable(why(added)));
        QCOMPARE(env.tool({u"boot-order"_s, name, u"disk1"_s}).exitCode, 0);

        // Nothing starts without the password, or with a wrong one.
        const Outcome without = env.tool({u"start"_s, name});
        QCOMPARE(without.exitCode, 5);
        const Outcome wrong = with(Second, {u"start"_s, name});
        QCOMPARE(wrong.exitCode, 5);
        QVERIFY2(wrong.err.contains(u"not right"_s), qPrintable(why(wrong)));
        // STO-13: at login nobody is there to answer, and the reason is said.
        QCOMPARE(env.tool({u"set"_s, name, u"autostart"_s, u"on"_s}).exitCode, 0);
        const Outcome login = env.tool({u"autostart"_s, u"run"_s});
        QVERIFY2(login.exitCode != 0 && login.err.contains(u"not remembered in KWallet"_s), qPrintable(why(login)));
        QCOMPARE(env.tool({u"set"_s, name, u"autostart"_s, u"off"_s}).exitCode, 0);
        QVERIFY(!QFile::exists(env.serialLog(name)));

        Result<SerialSession> shell = boot(name, First);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"mkfs.ext4 -q /dev/vda || mkfs.ext4 -q /dev/vdb"_s), 0);
        QCOMPARE(*shell->run(u"for i in $(seq 2000); do echo READABLE-MARK; done > /root/marks; sync"_s), 0);
        shell->close();
        QCOMPARE(placeOf(First), QString());
        QVERIFY(!env.status(name).value("pendingChanges"_L1).toBool());
        for (const int disk : {0, 1}) {
            QFile file(fileOf(name, disk));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.read(6), QByteArray("LUKS\xba\xbe", 6));
            // Not the content, and not the structure of a qcow2 image either. Four bytes alone, as its magic
            // number, are in every few GB of random data.
            const QByteArray header("QFI\xfb\0\0\0\3", 8);
            QByteArray part;
            qint64 before = 0;
            while (!file.atEnd()) {
                const QByteArray end = part.right(32);
                before = file.pos() - end.size();
                part = end + file.read(64LL * 1024 * 1024);
                for (const QByteArray &mark : {QByteArray("READABLE-MARK"), header}) {
                    const qsizetype found = part.indexOf(mark);
                    QVERIFY2(found < 0, qPrintable(u"disk%1 has %2 at %3"_s.arg(disk).arg(QString::fromLatin1(mark.toPercentEncoding())).arg(before + found)));
                }
                const qsizetype magic = part.indexOf(header.first(4));
                if (magic >= 0) {
                    qInfo("disk%d has the four bytes at %lld, followed by %s", disk, before + magic, part.mid(magic + 4, 8).toHex().constData());
                }
            }
            qInfo("disk%d: %lld bytes searched", disk, file.size());
        }
    }

    // STO-16: snapshots with and without the running state, and a larger disk.
    void snapshotsAndGrowing()
    {
        Result<SerialSession> shell = boot(name, First);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"echo one > /root/mark; sync"_s), 0);
        shell->close();
        const Outcome live = env.tool({u"snapshot"_s, u"take"_s, name, u"Live"_s, u"--state"_s});
        QVERIFY2(live.exitCode == 0, qPrintable(why(live)));
        const Outcome disks = env.tool({u"snapshot"_s, u"take"_s, name, u"Disks"_s});
        QVERIFY2(disks.exitCode == 0, qPrintable(why(disks)));
        shell = SerialSession::open(name);
        QVERIFY(shell.has_value());
        QCOMPARE(*shell->run(u"echo two > /root/mark; sync"_s), 0);
        shell->close();
        const Outcome grown = with(First, {u"disk"_s, u"grow"_s, name, u"disk0"_s, u"500M"_s});
        QVERIFY2(grown.exitCode == 0 || grown.err.contains(u"snapshot"_s), qPrintable(why(grown)));

        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        QCOMPARE(env.tool({u"snapshot"_s, u"take"_s, name, u"Off"_s}).exitCode, 5);
        const Outcome off = with(First, {u"snapshot"_s, u"take"_s, name, u"Off"_s});
        QVERIFY2(off.exitCode == 0, qPrintable(why(off)));
        QCOMPARE(env.tool({u"snapshot"_s, u"restore"_s, name, u"Live"_s, u"--yes"_s}).exitCode, 5);
        const Outcome restored = with(First, {u"snapshot"_s, u"restore"_s, name, u"Live"_s, u"--yes"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(why(restored)));
        QCOMPARE(env.state(name), u"running"_s);
        shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(*shell->run(u"cat /root/mark"_s, &output), 0);
        QVERIFY2(output.contains(u"one"_s), qPrintable(output));
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        for (const QString &snapshot : {u"Live"_s, u"Disks"_s, u"Off"_s}) {
            const Outcome removed = with(First, {u"snapshot"_s, u"delete"_s, name, snapshot, u"--yes"_s});
            QVERIFY2(removed.exitCode == 0 && !removed.out.contains(u"Note"_s), qPrintable(why(removed)));
        }
        const Outcome larger = with(First, {u"disk"_s, u"grow"_s, name, u"disk0"_s, u"700M"_s});
        QVERIFY2(larger.exitCode == 0, qPrintable(why(larger)));
    }

    // THR-2: what a start that keeps nothing writes over an encrypted disk is encrypted too.
    void throwaway()
    {
        const Outcome started = with(First, {u"start"_s, name, u"--throwaway"_s});
        QVERIFY2(started.exitCode == 0, qPrintable(why(started)));
        QVERIFY(env.waitForLog(name, QRegularExpression(u"login: "_s), env.bootTimeoutMs()));
        Result<SerialSession> shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"for i in $(seq 2000); do echo PASSING-MARK; done > /root/passing; sync"_s), 0);
        shell->close();
        const QString layers = env.folderOf(name) + u"/.throwaway"_s;
        const QStringList images = QDir(layers).entryList({u"*.qcow2"_s}, QDir::Files);
        QCOMPARE(images.size(), 2);
        for (const QString &image : images) {
            QFile file(QDir(layers).filePath(image));
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
            QVERIFY(file.size() < 512LL * 1024 * 1024);
            const QByteArray content = file.readAll();
            QVERIFY(content.startsWith(QByteArray("LUKS\xba\xbe", 6)));
            QVERIFY(!content.contains("PASSING-MARK"));
        }
        QCOMPARE(placeOf(First), QString());
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(layers), 10000);
        shell = boot(name, First);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"test ! -e /root/passing && test -e /root/marks"_s), 0);
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
    }

    // STO-15, STO-16.
    void passwordAndCopies()
    {
        QVERIFY(with(Second + '\n' + First, {u"disk"_s, u"password"_s, name}).exitCode != 0);
        const Outcome changed = with(First + '\n' + Second, {u"disk"_s, u"password"_s, name});
        QVERIFY2(changed.exitCode == 0, qPrintable(why(changed)));
        QCOMPARE(with(First, {u"start"_s, name}).exitCode, 5);

        const QString copy = u"locked-copy"_s;
        QVERIFY(with(Second, {u"clone"_s, name, copy, u"--linked"_s}).exitCode != 0);
        const Outcome cloned = with(Second, {u"clone"_s, name, copy});
        QVERIFY2(cloned.exitCode == 0, qPrintable(why(cloned)));
        env.adopt(copy);
        const QString file = env.workDir() + u"/locked.pvm"_s;
        const Outcome exported = with(Second, {u"export"_s, name, file});
        QVERIFY2(exported.exitCode == 0, qPrintable(why(exported)));
        const QString back = u"locked-back"_s;
        const Outcome imported = env.tool({u"import"_s, file, back});
        QVERIFY2(imported.exitCode == 0, qPrintable(why(imported)));
        env.adopt(back);
        QFile::remove(file);
        const Outcome compacted = with(Second, {u"disk"_s, u"compact"_s, name, u"disk0"_s});
        QVERIFY2(compacted.exitCode == 0, qPrintable(why(compacted)));
        const QString elsewhere = env.workDir() + u"/elsewhere"_s;
        QVERIFY(QDir().mkpath(elsewhere));
        const Outcome moved = with(Second, {u"disk"_s, u"move"_s, name, u"disk0"_s, elsewhere});
        QVERIFY2(moved.exitCode == 0, qPrintable(why(moved)));

        for (const QString &vm : {copy, back, name}) {
            // What the test adds for the guest by hand has to be agreed to again after an import.
            const Outcome started = with(Second, {u"start"_s, vm, u"--yes"_s});
            QVERIFY2(started.exitCode == 0, qPrintable(vm + why(started)));
        }
        for (const QString &vm : {copy, back, name}) {
            QVERIFY2(env.waitForLog(vm, QRegularExpression(u"login: "_s), env.bootTimeoutMs()), qPrintable(vm));
        }
    }

    // STO-10, STO-16: limits that change while the guest runs, for a disk that started with one and for one
    // that did not, and an encrypted disk that comes and goes.
    void limitsAndLiveChanges()
    {
        const QString limited = u"limited"_s;
        const Status created = env.createVm(limited, {u"--machine"_s, u"q35"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        for (int i = 0; i < 2; ++i) {
            QCOMPARE(env.tool({u"disk"_s, u"add"_s, limited, u"--create"_s, u"1G"_s, u"--bus"_s, i == 0 ? u"virtio-blk"_s : u"virtio-scsi"_s}).exitCode, 0);
        }
        const auto limit = [&](const QString &disk, const QString &key, const QString &value) {
            const Outcome set = env.tool({u"disk"_s, u"set"_s, limited, disk, key, value});
            return set.exitCode == 0 && !env.status(limited).value("pendingChanges"_L1).toBool() ? QString() : why(set);
        };
        QVERIFY(env.tool({u"disk"_s, u"set"_s, limited, u"disk1"_s, u"limit"_s, u"1K"_s}).exitCode != 0);
        QCOMPARE(limit(u"disk1"_s, u"limit"_s, u"20M"_s), QString());
        QCOMPARE(env.tool({u"disk"_s, u"add"_s, limited, u"--create"_s, u"5G"_s, u"--bus"_s, u"usb"_s}).exitCode, 0);
        Result<SerialSession> shell = boot(limited, First);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(*shell->run(u"lsblk -dbno NAME,SIZE,TRAN | grep 1073741824"_s, &output), 0);
        // Seconds for a number of MiB, past every cache.
        const auto seconds = [&](const QString &device, int count) {
            QString text;
            const Result<int> done = shell->run(
                u"s=$(date +%s%N); dd if=/dev/zero of=%1 bs=1M count=%2 oflag=direct status=none; e=$(date +%s%N); echo ms=$(( (e-s)/1000000 ))"_s.arg(device)
                    .arg(count),
                &text);
            const QRegularExpressionMatch match = QRegularExpression(u"ms=([0-9]+)"_s).match(text);
            return done && match.hasMatch() ? match.captured(1).toInt() / 1000.0 : -1.0;
        };
        const QString first = u"$(ls /dev/disk/by-path/*virtio* >/dev/null; lsblk -dbno PATH,SIZE | awk '$2==1073741824 && /vd/ {print $1}')"_s;
        const QString second = u"$(lsblk -dbno PATH,SIZE | awk '$2==1073741824 && /sd/ {print $1}')"_s;
        const double slow = seconds(first, 100);
        QVERIFY2(slow > 3.5 && slow < 9, qPrintable(QString::number(slow)));
        const double free = seconds(second, 100);
        QVERIFY2(free > 0 && free < 3, qPrintable(QString::number(free)));
        QCOMPARE(limit(u"disk1"_s, u"limit"_s, u"none"_s), QString());
        const double faster = seconds(first, 100);
        QVERIFY2(faster > 0 && faster < 3, qPrintable(QString::number(faster)));
        QCOMPARE(limit(u"disk2"_s, u"limit-write"_s, u"20M"_s), QString());
        const double slower = seconds(second, 100);
        QVERIFY2(slower > 3.5 && slower < 9, qPrintable(QString::number(slower)));
        // USB, where the disk behind the adapter is a device of its own.
        QCOMPARE(limit(u"disk3"_s, u"limit-write"_s, u"20M"_s), QString());
        const QString third = u"$(lsblk -dbno PATH,SIZE | awk '$2==5368709120 {print $1}')"_s;
        QCOMPARE(
            *shell->run(
                u"modprobe usb-storage; modprobe uas; udevadm settle; for i in $(seq 20); do lsblk -dbno SIZE | grep -q 5368709120 && break; sleep 1; done; lsblk -db; test -b "_s
                    + third,
                &output),
            0);
        QVERIFY2(output.contains(u"5368709120"_s), qPrintable(output));
        const double usb = seconds(third, 100);
        QVERIFY2(usb > 3.5 && usb < 9, qPrintable(QString::number(usb)));
        // Also the image with the system, on virtio-blk without a limit at the start.
        QCOMPARE(limit(u"disk0"_s, u"limit-ops"_s, u"5000"_s), QString());
        QCOMPARE(limit(u"disk0"_s, u"limit-ops"_s, u"none"_s), QString());
        // A snapshot of the disks, and a larger disk, with a limit in between.
        QCOMPARE(limit(u"disk1"_s, u"limit"_s, u"50M"_s), QString());
        const Outcome taken = env.tool({u"snapshot"_s, u"take"_s, limited, u"Disks"_s});
        QVERIFY2(taken.exitCode == 0, qPrintable(why(taken)));
        QCOMPARE(env.tool({u"snapshot"_s, u"delete"_s, limited, u"Disks"_s, u"--yes"_s}).exitCode, 0);
        const Outcome grown = env.tool({u"disk"_s, u"grow"_s, limited, u"disk1"_s, u"2G"_s});
        QVERIFY2(grown.exitCode == 0, qPrintable(why(grown)));
        QCOMPARE(*shell->run(u"sleep 1; lsblk -dbno SIZE | grep 2147483648"_s), 0);

        const Outcome added = with(First, {u"disk"_s, u"add"_s, limited, u"--create"_s, u"333M"_s, u"--encrypt"_s, u"--bus"_s, u"virtio-scsi"_s});
        QVERIFY2(added.exitCode == 0 && !added.out.contains(u"next start"_s), qPrintable(why(added)));
        QCOMPARE(*shell->run(u"sleep 2; dd if=/dev/urandom of=$(lsblk -dbno PATH,SIZE | awk '$2==349175808 {print $1}') bs=1M count=50 oflag=direct"_s), 0);
        QVERIFY(!env.status(limited).value("pendingChanges"_L1).toBool());

        // STO-11: the memory of the guest goes to the encrypted disk, although it is the last one.
        const Outcome live = env.tool({u"snapshot"_s, u"take"_s, limited, u"Live"_s, u"--state"_s});
        QVERIFY2(live.exitCode == 0, qPrintable(why(live)));
        for (int disk = 0; disk < 4; ++disk) {
            const Result<ProcessOutput> info = runProcess(u"qemu-img"_s, {u"info"_s, u"-U"_s, u"--output=json"_s, fileOf(limited, disk)}, 60000);
            QVERIFY(info && info->exitCode == 0);
            const QJsonArray snapshots = QJsonDocument::fromJson(info->standardOutput).object().value("snapshots"_L1).toArray();
            QCOMPARE(snapshots.size(), 1);
            QCOMPARE(snapshots.at(0).toObject().value("vm-state-size"_L1).toInteger(), 0);
        }
        QVERIFY(EncryptedDisks::usedBytes(fileOf(limited, 4)) > 60LL * 1024 * 1024);
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, limited, u"--force"_s}).exitCode, 0);
        const Outcome restored = with(First, {u"snapshot"_s, u"restore"_s, limited, u"Live"_s, u"--yes"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(why(restored)));
        QCOMPARE(env.state(limited), u"running"_s);
        QCOMPARE(env.tool({u"snapshot"_s, u"delete"_s, limited, u"Live"_s, u"--yes"_s}).exitCode, 0);
        shell = SerialSession::open(limited);
        QVERIFY(shell.has_value());

        const Outcome removed = env.tool({u"disk"_s, u"remove"_s, limited, u"disk4"_s});
        QVERIFY2(removed.exitCode == 0 && !removed.out.contains(u"next start"_s), qPrintable(why(removed)));
        QVERIFY(!env.status(limited).value("pendingChanges"_L1).toBool());
        shell->close();
    }
};

QTEST_GUILESS_MAIN(EncryptionITest)

#include "encryptionitest.moc"
