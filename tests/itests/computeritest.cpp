// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests of the things of this computer that a VM can have: folders, USB sticks from an image
// and whole disks. No test uses a USB device or a disk of the computer it runs on (TST-31).

#include "inventedhost.h"
#include "inventedudisks.h"
#include "itestsupport.h"
#include "util/paths.h"

#include <QDir>

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTest>

#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

class ComputerITest : public QObject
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

    static void write(const QString &file, const QByteArray &content)
    {
        QFile target(file);
        QVERIFY(target.open(QIODevice::WriteOnly) && target.write(content) == content.size());
    }

    static QByteArray read(const QString &file)
    {
        QFile source(file);
        return source.open(QIODevice::ReadOnly) ? source.readAll() : QByteArray("(cannot be read)");
    }

    /// Whether the QEMU of a VM has the file open.
    bool isOpenIn(const QString &name, const QString &file) const
    {
        QProcess show;
        show.start(u"systemctl"_s, {u"--user"_s, u"show"_s, u"--value"_s, u"-p"_s, u"MainPID"_s, env.unitName(name)});
        if (!show.waitForFinished()) {
            return false;
        }
        const QDir files(u"/proc/%1/fd"_s.arg(QString::fromLatin1(show.readAllStandardOutput()).trimmed()));
        const QFileInfoList entries = files.entryInfoList(QDir::Files | QDir::System | QDir::NoDotAndDotDot);
        return std::ranges::any_of(entries, [&file](const QFileInfo &entry) {
            return entry.symLinkTarget() == file;
        });
    }

    /// Folders for a test, with a secret next to the shared one and links that try to reach it.
    QString makeFolders(const QString &name)
    {
        const QString base = env.workDir() + u'/' + name;
        for (const char *folder : {"rw", "ro", "later"}) {
            QDir().mkpath(base + u'/' + QString::fromLatin1(folder));
        }
        write(base + u"/secret"_s, "secret\n");
        write(base + u"/ro/file"_s, "from here\n");
        write(base + u"/rw/file"_s, "from here\n");
        QFile::link(u"../secret"_s, base + u"/rw/relative"_s);
        QFile::link(base + u"/secret"_s, base + u"/rw/absolute"_s);
        return base;
    }

    /// SHR-2, SHR-3, SHR-5, with the folders at /a (writable) and /b (read only).
    void checkFolders(SerialSession &shell, const QString &base)
    {
        QCOMPARE(*shell.run(u"grep -q 'from here' /a/file && grep -q 'from here' /b/file"_s), 0);
        QCOMPARE(*shell.run(u"echo of-root > /a/root && mkdir /a/dir && echo x > /a/dir/x && chmod 600 /a/root && ln -s file /a/link"_s), 0);
        QCOMPARE(*shell.run(u"id tester > /dev/null 2>&1 || useradd -u 1000 tester; chmod 777 /a/dir; su tester -s /bin/sh -c 'echo of-user > /a/dir/user'"_s), 0);
        QCOMPARE(*shell.run(u"chown 1234:1234 /a/root; true"_s), 0);
        QCOMPARE(*shell.run(u"sync; ! grep -s secret /a/relative /a/absolute /a/../secret"_s), 0);
        QVERIFY(*shell.run(u"echo x > /b/new"_s) != 0);
        QVERIFY(*shell.run(u"mount -o remount,rw /b; rm /b/file"_s) != 0);
        for (const QString &file : {u"/rw/root"_s, u"/rw/dir"_s, u"/rw/dir/x"_s, u"/rw/dir/user"_s, u"/rw/link"_s}) {
            struct stat status = {};
            QVERIFY2(::lstat(QFile::encodeName(base + file).constData(), &status) == 0, qPrintable(file));
            QVERIFY2(status.st_uid == ::getuid() && status.st_gid == ::getgid(), qPrintable(file));
        }
        QCOMPARE(read(base + u"/rw/root"_s), "of-root\n");
        QCOMPARE(read(base + u"/rw/dir/user"_s), "of-user\n");
        QCOMPARE(QFileInfo(base + u"/rw/link"_s).symLinkTarget(), base + u"/rw/file"_s);
        QCOMPARE(read(base + u"/ro/file"_s), "from here\n");
        QCOMPARE(read(base + u"/secret"_s), "secret\n");
        QCOMPARE(QDir(base + u"/ro"_s).entryList(QDir::Files), QStringList{u"file"_s});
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

    // SHR-1 to SHR-6, SHR-9.
    void virtiofs_data()
    {
        QTest::addColumn<QString>("machine");
        QTest::newRow("q35") << u"q35"_s;
        QTest::newRow("i440fx") << u"i440fx"_s;
    }

    void virtiofs()
    {
        QFETCH(QString, machine);
        const QString name = u"virtiofs-"_s + machine;
        const QString base = makeFolders(name);
        const Status created = env.createVm(name, {u"--machine"_s, machine});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QCOMPARE(env.tool({u"share"_s, u"add"_s, name, base + u"/rw"_s, u"--name"_s, u"a"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"share"_s, u"add"_s, name, base + u"/ro"_s, u"--name"_s, u"b"_s, u"--read-only"_s}).exitCode, 0);
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"mkdir /a /b /c && mount -t virtiofs a /a && mount -t virtiofs b /b"_s), 0);
        checkFolders(*shell, base);

        const Outcome added = env.tool({u"share"_s, u"add"_s, name, base + u"/later"_s, u"--name"_s, u"c"_s});
        QVERIFY2(added.exitCode == 0 && added.out.contains(u"Added the shared folder c"_s) && !added.out.contains(u"next start"_s), qPrintable(why(added)));
        QCOMPARE(*shell->run(u"for i in $(seq 40); do mount -t virtiofs c /c && break; sleep 0.5; done; echo late > /c/late && umount /c"_s), 0);
        QCOMPARE(read(base + u"/later/late"_s), "late\n");
        QVERIFY(!env.status(name).value("pendingChanges"_L1).toBool());
        const Outcome removed = env.tool({u"share"_s, u"remove"_s, name, u"c"_s});
        QVERIFY2(removed.exitCode == 0 && removed.out.contains(u"Removed the shared folder c"_s) && !removed.out.contains(u"next start"_s), qPrintable(why(removed)));
        QVERIFY(!env.status(name).value("pendingChanges"_L1).toBool());
        QCOMPARE(*shell->run(u"! mount -t virtiofs c /c 2>/dev/null"_s), 0);

        // The running state, with a file open and one that goes away meanwhile.
        QCOMPARE(*shell->run(u"(exec 5<>/a/open 6<>/a/gone; echo first >&5; while [ ! -e /dev/shm/go ]; do sleep 0.2; done; echo second >&5; echo y >&6 || echo refused >&5) > /dev/null 2>&1 & sleep 1"_s), 0);
        shell->close();
        const Outcome snapshot = env.tool({u"snapshot"_s, u"take"_s, name, u"state"_s, u"--state"_s});
        QVERIFY2(snapshot.exitCode == 0, qPrintable(why(snapshot)));
        QVERIFY(QFile::remove(base + u"/rw/gone"_s));
        const Outcome restored = env.tool({u"snapshot"_s, u"restore"_s, name, u"state"_s, u"--yes"_s, u"--force"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(why(restored)));
        shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"touch /dev/shm/go; sleep 3; sync; grep -q 'from here' /b/file"_s), 0);
        QVERIFY2(read(base + u"/rw/open"_s).startsWith("first\nsecond\n"), read(base + u"/rw/open"_s).constData());
        shell->close();

        // SHR-6: the program is gone while the VM runs.
        QVERIFY(!QJsonDocument(env.status(name).value("warnings"_L1).toArray()).toJson().contains("folder"));
        const QString socket = env.runtimeDir(name) + u"/share0.sock"_s;
        QProcess find;
        find.start(u"pgrep"_s, {u"-f"_s, u"--"_s, u"^[^ ]*virtiofsd --socket-path "_s + QRegularExpression::escape(socket)});
        QVERIFY(find.waitForFinished());
        const QList<QByteArray> found = find.readAllStandardOutput().split('\n');
        for (const QByteArray &pid : found) {
            if (pid.toInt() > 1) {
                ::kill(pid.toInt(), SIGKILL);
            }
        }
        QTRY_VERIFY_WITH_TIMEOUT(QJsonDocument(env.status(name).value("warnings"_L1).toArray()).toJson().contains("shared folder a has stopped"), 20000);
        QCOMPARE(env.state(name), u"running"_s);
    }

    // USB-10, and USB-3, USB-5 and USB-8 with an invented computer.
    void usb_data()
    {
        QTest::addColumn<QString>("machine");
        QTest::addColumn<QString>("controller");
        QTest::newRow("q35") << u"q35"_s << u"xhci"_s;
        QTest::newRow("i440fx") << u"i440fx"_s << u"uhci"_s;
    }

    void usb()
    {
        QFETCH(QString, machine);
        QFETCH(QString, controller);
        const QString name = u"usb-"_s + machine;
        const Status created = env.createVm(name, {u"--machine"_s, machine});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QCOMPARE(env.tool({u"set"_s, name, u"usb"_s, controller}).exitCode, 0);
        const QString root = env.workDir() + u"/computer-"_s + machine;
        const TestSupport::InventedHost host(root);
        const QHash<QString, QString> invented{{u"PLASMA_VM_HOST_ROOT"_s, root}};
        host.addUsb(u"1-7"_s, {{u"product"_s, "Example"}});
        QCOMPARE(env.tool({u"usb"_s, u"add"_s, name, u"1-7"_s, u"--port"_s}, 60000, invented).exitCode, 0);
        const Outcome started = env.tool({u"start"_s, name}, 240000, invented);
        QVERIFY2(started.exitCode == 0, qPrintable(why(started)));
        QVERIFY(env.waitForLog(name, QRegularExpression(u"login: "_s), env.bootTimeoutMs()));
        Result<SerialSession> shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));

        // The device is there but has no file, then a file that is no device, and then it is gone.
        const auto warnings = [&] {
            return QString::fromUtf8(QJsonDocument(env.status(name).value("warnings"_L1).toArray()).toJson());
        };
        QTRY_VERIFY2_WITH_TIMEOUT(warnings().contains(u"You have no rights on"_s), qPrintable(warnings()), 20000);
        host.write(u"dev/bus/usb/001/005"_s, "no device");
        QTRY_VERIFY2_WITH_TIMEOUT(warnings().contains(u"could not take"_s), qPrintable(warnings()), 20000);
        host.removeUsb(u"1-7"_s);
        QTRY_VERIFY2_WITH_TIMEOUT(!warnings().contains(u"Example"_s), qPrintable(warnings()), 20000);

        // The USB 1 controller has two ports only, and the tablet needs one.
        QCOMPARE(env.tool({u"usb"_s, u"remove"_s, name, u"usbdev0"_s}).exitCode, 0);

        // A stick from an image comes and goes, twice, and its content stays.
        const QString image = env.workDir() + u"/stick-"_s + machine + u".img"_s;
        QFile file(image);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.resize(64LL * 1024 * 1024));
        file.close();
        const QString find = u"d=$(lsblk -dbno NAME,SIZE,TRAN,RM | awk '$2 == 67108864 && $3 == \"usb\" && $4 == 1 {print $1}')"_s;
        for (int round = 0; round < 2; ++round) {
            const Outcome added = env.tool({u"disk"_s, u"add"_s, name, u"--file"_s, image, u"--format"_s, u"raw"_s, u"--bus"_s, u"usb"_s});
            QVERIFY2(added.exitCode == 0 && added.out.contains(u"In the running VM"_s) && !added.out.contains(u"next start"_s), qPrintable(why(added)));
            QCOMPARE(*shell->run(u"for i in $(seq 60); do "_s + find + u"; [ -n \"$d\" ] && break; sleep 0.5; done; [ -n \"$d\" ]"_s), 0);
            QCOMPARE(*shell->run(round == 0 ? u"mkfs.ext4 -q /dev/$d && mount /dev/$d /mnt && echo kept > /mnt/mark && umount /mnt"_s : u"mount -r /dev/$d /mnt && grep kept /mnt/mark && umount /mnt"_s), 0);
            const Outcome removed = env.tool({u"disk"_s, u"remove"_s, name, u"disk1"_s});
            QVERIFY2(removed.exitCode == 0 && !removed.out.contains(u"next start"_s), qPrintable(why(removed)));
            QCOMPARE(*shell->run(u"for i in $(seq 60); do "_s + find + u"; [ -z \"$d\" ] && break; sleep 0.5; done; [ -z \"$d\" ]"_s), 0);
            QVERIFY(!env.status(name).value("pendingChanges"_L1).toBool());
        }
        QVERIFY(QFile::exists(image));
        shell->close();
    }

    // PHY-4 to PHY-6: the open file goes from UDisks through the launcher to QEMU. UDisks is a replacement
    // and the disk is a file (TST-31), for which QEMU needs another driver than for a real disk.
    void physicalDisk()
    {
        const QString name = u"physical"_s;
        const Status created = env.createVm(name);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const QString root = env.workDir() + u"/computer-disks"_s;
        const TestSupport::InventedHost host(root);
        const qint64 size = 64LL * 1024 * 1024;
        host.addDisk(u"sdb"_s, "8:16", u"pci/ata2"_s, size, "ID_SERIAL_SHORT=2\nDEVLINKS=/dev/disk/by-id/ata-Example_2\n");
        const QString image = env.workDir() + u"/disk.img"_s;
        QFile file(image);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.resize(size));
        file.close();
        const QString wrapper = env.workDir() + u"/qemu"_s;
        QFile script(wrapper);
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/bash\nexec " + Paths::qemuBinary().toUtf8() + " \"${@//host_device/file}\"\n");
        script.close();
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));

        TestSupport::InventedUdisks udisks;
        QVERIFY(udisks.works);
        const QHash<QString, QString> invented{{u"PLASMA_VM_HOST_ROOT"_s, root}, {u"PLASMA_VM_UDISKS_BUS"_s, udisks.address}, {u"PLASMA_VM_QEMU"_s, wrapper}};
        const Outcome added = env.tool({u"disk"_s, u"add"_s, name, u"--physical"_s, u"sdb"_s, u"--yes"_s}, 60000, invented);
        QVERIFY2(added.exitCode == 0, qPrintable(why(added)));

        udisks.answer(image, u"org.freedesktop.UDisks2.Error.NotAuthorizedDismissed"_s);
        const Outcome refused = env.tool({u"start"_s, name}, 240000, invented);
        QVERIFY2(refused.exitCode != 0 && refused.err.contains(u"password"_s), qPrintable(why(refused)));

        udisks.answer(image);
        const Outcome started = env.tool({u"start"_s, name}, 240000, invented);
        QVERIFY2(started.exitCode == 0, qPrintable(why(started)));
        QVERIFY(env.waitForLog(name, QRegularExpression(u"login: "_s), env.bootTimeoutMs()));
        Result<SerialSession> shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"d=$(lsblk -dbno NAME,SIZE | awk '$2 == 67108864 {print $1}'); [ -n \"$d\" ] && echo from-the-guest | dd of=/dev/$d bs=512 seek=8 conv=fsync,notrunc,sync"_s), 0);
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        QVERIFY(file.open(QIODevice::ReadOnly) && file.seek(4096));
        QCOMPARE(file.read(14), "from-the-guest");
        file.close();

        // Read only: the guest cannot write.
        QCOMPARE(env.tool({u"disk"_s, u"set"_s, name, u"disk1"_s, u"readonly"_s, u"on"_s}).exitCode, 0);
        // Without the memory of this computer QEMU wants the file opened that way.
        QCOMPARE(env.tool({u"disk"_s, u"set"_s, name, u"disk1"_s, u"cache"_s, u"none"_s}).exitCode, 0);
        udisks.answer(image);
        const Outcome again = env.tool({u"start"_s, name}, 240000, invented);
        QVERIFY2(again.exitCode == 0, qPrintable(why(again)));
        QCOMPARE(udisks.calls().last(), u"r "_s + QString::number(O_EXCL | O_DIRECT));
        // Removed while it runs: QEMU lets go of the disk, so that this computer can use it.
        QVERIFY(isOpenIn(name, image));
        QVERIFY(env.waitForLog(name, QRegularExpression(u"login: "_s), env.bootTimeoutMs()));
        const Outcome removed = env.tool({u"disk"_s, u"remove"_s, name, u"disk1"_s});
        QVERIFY2(removed.exitCode == 0 && removed.out.contains(u"In the running VM"_s), qPrintable(why(removed)));
        QVERIFY(!isOpenIn(name, image));
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
    }

    // SHR-4.
    void ninep()
    {
        const QString name = u"ninep"_s;
        const QString base = makeFolders(name);
        const Status created = env.createVm(name);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QCOMPARE(env.tool({u"share"_s, u"add"_s, name, base + u"/rw"_s, u"--name"_s, u"a"_s, u"--way"_s, u"9p"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"share"_s, u"add"_s, name, base + u"/ro"_s, u"--name"_s, u"b"_s, u"--way"_s, u"9p"_s, u"--read-only"_s}).exitCode, 0);
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(*shell->run(u"mkdir /a /b && mount -t 9p -o trans=virtio,version=9p2000.L,msize=262144 a /a && mount -t 9p -o trans=virtio,version=9p2000.L,msize=262144 b /b"_s), 0);
        checkFolders(*shell, base);
        const Outcome added = env.tool({u"share"_s, u"add"_s, name, base + u"/later"_s, u"--name"_s, u"c"_s});
        QVERIFY2(added.exitCode == 0 && added.out.contains(u"next start"_s), qPrintable(why(added)));
        // QEMU refuses to save the state of a mounted 9p folder. The VM just goes on.
        const Outcome refused = env.tool({u"snapshot"_s, u"take"_s, name, u"mounted"_s, u"--state"_s});
        QVERIFY2(refused.exitCode != 0, qPrintable(why(refused)));
        QVERIFY2(refused.err.contains(u"9p"_s), qPrintable(refused.err));
        QCOMPARE(env.state(name), u"running"_s);
        QCOMPARE(*shell->run(u"cat /a/file && umount /a /b"_s), 0);
        shell->close();
        const Outcome taken = env.tool({u"snapshot"_s, u"take"_s, name, u"unmounted"_s, u"--state"_s});
        QVERIFY2(taken.exitCode == 0, qPrintable(why(taken)));
    }
};

QTEST_GUILESS_MAIN(ComputerITest)

#include "computeritest.moc"
