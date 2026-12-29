// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Copies of whole virtual machines, with guests that start from them (specification 010, section 3.2).

#include "itestsupport.h"

#include "config/vmstore.h"
#include "util/fileio.h"
#include "util/process.h"

#include <QDir>
#include <QRegularExpression>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

const QRegularExpression LoginPrompt(u"login: "_s);

/// A machine of VirtualBox; %1 is the firmware.
constexpr const char *Description =
    "<?xml version=\"1.0\"?>\n"
    "<VirtualBox xmlns=\"http://www.virtualbox.org/\" version=\"1.19-linux\">\n"
    "  <Machine uuid=\"{11111111-2222-4333-8444-555555555555}\" name=\"foreign\" OSType=\"Debian_64\">\n"
    "    <MediaRegistry><HardDisks><HardDisk uuid=\"{aaaaaaaa-0000-4000-8000-000000000001}\" location=\"foreign.vdi\" format=\"VDI\" "
    "type=\"Normal\"/></HardDisks></MediaRegistry>\n"
    "    <Hardware>\n"
    "      <CPU count=\"2\"/><Memory RAMSize=\"1024\"/><Firmware type=\"%1\"/><Chipset type=\"PIIX3\"/>\n"
    "      <Network><Adapter slot=\"0\" enabled=\"true\" MACAddress=\"080027A1B2C3\" type=\"82540EM\"><NAT/></Adapter></Network>\n"
    "      <StorageControllers><StorageController name=\"SATA\" type=\"AHCI\">\n"
    "        <AttachedDevice type=\"HardDisk\" port=\"0\" device=\"0\"><Image uuid=\"{aaaaaaaa-0000-4000-8000-000000000001}\"/></AttachedDevice>\n"
    "      </StorageController></StorageControllers>\n"
    "    </Hardware>\n"
    "  </Machine>\n"
    "</VirtualBox>\n";

} // namespace

class CopiesITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

    [[nodiscard]] bool starts(const QString &name) const
    {
        const Outcome started = env.tool({u"start"_s, name});
        if (started.exitCode != 0) {
            qWarning("%s", qPrintable(started.err));
        }
        return started.exitCode == 0 && env.waitForLog(name, LoginPrompt, env.bootTimeoutMs());
    }

    /// Runs a command in the guest and tells whether it succeeded.
    static bool succeeds(const QString &name, const QString &command)
    {
        Result<SerialSession> shell = SerialSession::open(name);
        return shell && shell->run(command).value_or(-1) == 0;
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
    }

    // COPY-1 to COPY-3: a full copy starts, and a linked clone runs beside its original.
    void clones()
    {
        const Status created = env.createVm(u"first"_s, {});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const Outcome full = env.tool({u"clone"_s, u"first"_s, u"full"_s}, 600000);
        QVERIFY2(full.exitCode == 0, qPrintable(full.err));
        env.adopt(u"full"_s);
        QVERIFY(starts(u"full"_s));
        QVERIFY(env.tool({u"clone"_s, u"full"_s, u"never"_s}).exitCode != 0);
        QVERIFY(succeeds(u"full"_s, u"echo original > /root/mark && sync"_s));
        QCOMPARE(env.tool({u"stop"_s, u"full"_s}).exitCode, 0);

        const Outcome linked = env.tool({u"clone"_s, u"full"_s, u"linked"_s, u"--linked"_s});
        QVERIFY2(linked.exitCode == 0, qPrintable(linked.err));
        env.adopt(u"linked"_s);
        QVERIFY(starts(u"linked"_s));
        QVERIFY(starts(u"full"_s));
        QVERIFY(succeeds(u"linked"_s, u"grep -q original /root/mark && echo clone > /root/mark && sync"_s));
        QVERIFY(succeeds(u"full"_s, u"grep -q original /root/mark && echo changed > /root/mark && sync"_s));
        QVERIFY(succeeds(u"linked"_s, u"grep -q clone /root/mark"_s));
        QCOMPARE(env.tool({u"stop"_s, u"full"_s}).exitCode, 0);

        const Outcome refused = env.tool({u"delete"_s, u"full"_s, u"--yes"_s});
        QVERIFY(refused.exitCode != 0 && refused.err.contains(u"linked"_s));
        QCOMPARE(env.state(u"linked"_s), u"running"_s);
        QCOMPARE(env.tool({u"stop"_s, u"linked"_s, u"--force"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"delete"_s, u"linked"_s, u"--yes"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"delete"_s, u"full"_s, u"--yes"_s}).exitCode, 0);
    }

    // USE-1 to USE-3: a system starts from an image that was made smaller, and from another folder.
    void smallerAndMoved()
    {
        const QString name = u"moved"_s;
        const Status created = env.createVm(name, {});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QVERIFY(starts(name));
        // Something that is there no more, in an image that does not hear of it.
        QVERIFY(succeeds(name, u"echo kept > /root/mark && head -c 300M /dev/urandom > /root/large && sync && rm /root/large && fstrim / ; head -c 200M /dev/zero > /root/zeros && sync"_s));
        QVERIFY(env.tool({u"disk"_s, u"compact"_s, name}).exitCode != 0);
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        const Outcome smaller = env.tool({u"disk"_s, u"compact"_s, name}, 900000);
        QVERIFY2(smaller.exitCode == 0, qPrintable(smaller.err));
        QVERIFY(starts(name));
        QVERIFY(succeeds(name, u"grep -q kept /root/mark && test $(stat -c %s /root/zeros) = 209715200"_s));
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);

        const QString folder = env.location() + u"/other place"_s;
        QVERIFY(QDir().mkpath(folder));
        for (const QString &target : {folder, env.folderOf(name)}) {
            const Outcome moved = env.tool({u"disk"_s, u"move"_s, name, u"disk0"_s, target}, 900000);
            QVERIFY2(moved.exitCode == 0, qPrintable(moved.err));
            QVERIFY(starts(name));
            QVERIFY(succeeds(name, u"grep -q kept /root/mark"_s));
            QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        }
        QVERIFY(QDir(folder).isEmpty());
        QCOMPARE(env.tool({u"delete"_s, name, u"--yes"_s}).exitCode, 0);
    }

    // COPY-6, COPY-8: a system starts again from its exported file, and from a description of VirtualBox.
    void exportAndImport()
    {
        const Status created = env.createVm(u"source"_s, {});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QVERIFY(starts(u"source"_s));
        QVERIFY(succeeds(u"source"_s, u"echo exported > /root/mark && sync"_s));
        QCOMPARE(env.tool({u"stop"_s, u"source"_s}).exitCode, 0);

        const QString file = env.location() + u"/source.pvm"_s;
        const Outcome exported = env.tool({u"export"_s, u"source"_s, file}, 900000);
        QVERIFY2(exported.exitCode == 0, qPrintable(exported.err));
        const Outcome imported = env.tool({u"import"_s, file, u"returned"_s}, 900000);
        QVERIFY2(imported.exitCode == 0, qPrintable(imported.err));
        env.adopt(u"returned"_s);
        QVERIFY(QFile::remove(file));
        // It has options for QEMU, which an imported VM may only use after a question (CFG-36).
        const Outcome asked = env.tool({u"start"_s, u"returned"_s});
        QVERIFY(asked.exitCode != 0 && asked.err.contains(u"--yes"_s));
        QCOMPARE(env.tool({u"start"_s, u"returned"_s, u"--yes"_s}).exitCode, 0);
        QVERIFY(env.waitForLog(u"returned"_s, LoginPrompt, env.bootTimeoutMs()));
        QVERIFY(succeeds(u"returned"_s, u"grep -q exported /root/mark"_s));
        QCOMPARE(env.tool({u"stop"_s, u"returned"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"delete"_s, u"returned"_s, u"--yes"_s}).exitCode, 0);

        const QString folder = env.folderOf(u"source"_s);
        const Result<VmConfig> config = VmStore::load(folder);
        QVERIFY(config.has_value());
        const QString disk = env.location() + u"/foreign.vdi"_s;
        const Result<ProcessOutput> converted =
            runProcess(u"qemu-img"_s, {u"convert"_s, u"-O"_s, u"vdi"_s, QDir(folder).filePath(config->disks.at(0).file), disk}, 900000);
        QVERIFY(converted && converted->exitCode == 0);
        const QString description = env.location() + u"/foreign.vbox"_s;
        const QString text = QString::fromLatin1(Description).arg(config->machine.firmware == Firmware::Uefi ? u"EFI"_s : u"BIOS"_s);
        QVERIFY(writeFileAtomic(description, text.toUtf8()).has_value());
        const Outcome foreign = env.tool({u"import"_s, description, u"--accel"_s, env.accel()}, 900000);
        QVERIFY2(foreign.exitCode == 0, qPrintable(foreign.err));
        env.adopt(u"foreign"_s);
        QVERIFY(QFile::remove(disk) && QFile::remove(description));
        QVERIFY(starts(u"foreign"_s));
        QVERIFY(succeeds(u"foreign"_s, u"grep -q exported /root/mark && ip link | grep -q 08:00:27:a1:b2:c3"_s));
        QCOMPARE(env.tool({u"stop"_s, u"foreign"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"delete"_s, u"foreign"_s, u"--yes"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"delete"_s, u"source"_s, u"--yes"_s}).exitCode, 0);
    }
};

QTEST_GUILESS_MAIN(CopiesITest)

#include "copiesitest.moc"
