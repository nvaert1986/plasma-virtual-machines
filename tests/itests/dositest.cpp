// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests with FreeDOS (TST-15), which stands for the oldest systems: started from
// a floppy, from a CD, and from an IDE disk that it partitioned and formatted itself.

#include "itestsupport.h"

#include "util/fileio.h"

#include <QFile>
#include <QTest>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

namespace
{

/// The files of the FreeDOS boot floppy that these tests replace. Both are stored in one
/// piece, so their text can be overwritten in the image, padded to the old length.
Result<QByteArray> withStartFiles(QByteArray floppy, const QByteArray &batch)
{
    const auto replace = [&floppy](const QByteArray &start, qsizetype length, const QByteArray &text) {
        const qsizetype at = floppy.indexOf(start);
        if (at < 0 || text.size() > length) {
            return false;
        }
        // Filled up with empty lines: a long line of spaces is an error for DOS.
        floppy.replace(at, length, QByteArray(text + QByteArray("\n").repeated(length - text.size())));
        return true;
    };
    if (!replace("!COUNTRY=001,858",
                 392,
                 "FILES=40\r\nBUFFERS=20\r\nLASTDRIVE=Z\r\nSHELL=\\FREEDOS\\BIN\\COMMAND.COM \\FREEDOS\\BIN /E:2048 /P=\\FDAUTO.BAT\r\n")
        || !replace("@echo off\r\n\r\nSET DOSDRV=%_CWD%", 1476, batch)) {
        return fail(ErrorCode::Failure, u"this is not the FreeDOS 1.4 boot floppy"_s);
    }
    return floppy;
}

} // namespace

class DosITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();
    QByteArray m_floppy;

    /// Creates a VM with the hardware the wizard would choose for MS-DOS.
    [[nodiscard]] Outcome create(const QString &name, const QStringList &arguments = {})
    {
        const Outcome created = env.tool(
            QStringList{u"create"_s, name, u"--os"_s, u"msdos6.22"_s, u"--disk"_s, u"64M"_s, u"--nic"_s, u"none"_s, u"--accel"_s, env.accel()} + arguments);
        env.adopt(name);
        return created;
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
        const QString path = qEnvironmentVariable("PVM_TEST_DIR") + u"/images/freedos-1.4-x86BOOT.img"_s;
        const Result<QByteArray> floppy = readFileLimited(path, 1474560);
        if (!floppy) {
            QSKIP("the FreeDOS boot floppy is missing; see tests/itests/README.md");
        }
        m_floppy = *floppy;
    }

    void cleanup()
    {
        env.stopAll();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    void floppyAndDisk()
    {
        const QString name = u"dos"_s;
        const Outcome created = create(name);
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        // First start: make a partition and start again. Second start: format the disk and put
        // the system on it. The marks are on the floppy, so it is written to as well.
        const Result<QByteArray> floppy = withStartFiles(m_floppy,
                                                         "@echo off\r\n"
                                                         "set PATH=A:\\FREEDOS\\BIN\r\n"
                                                         "echo UP-FROM-FLOPPY>COM1\r\n"
                                                         "if exist A:\\S1 goto format\r\n"
                                                         "echo x>A:\\S1\r\n"
                                                         "fdisk /auto 1\r\n"
                                                         "fdisk /activate:1 1\r\n"
                                                         "fdisk /reboot\r\n"
                                                         ":format\r\n"
                                                         "format C: /V:TEST /Q /U /Z:seriously\r\n"
                                                         "sys A: C:\r\n"
                                                         "echo @echo off>C:\\FDAUTO.BAT\r\n"
                                                         "echo echo UP-FROM-DISK^>COM1>>C:\\FDAUTO.BAT\r\n"
                                                         "echo SHELL=C:\\COMMAND.COM C:\\ /P=C:\\FDAUTO.BAT>C:\\FDCONFIG.SYS\r\n"
                                                         "copy /Y A:\\FREEDOS\\BIN\\COMMAND.COM C:\\\r\n"
                                                         "echo DISK-READY>COM1\r\n"
                                                         "fdapm poweroff\r\n");
        QVERIFY(floppy.has_value());
        const QString path = env.workDir() + u"/dos.img"_s;
        QVERIFY(writeFileAtomic(path, *floppy).has_value());
        Outcome done = env.tool({u"floppy"_s, u"insert"_s, name, u"fd0"_s, path});
        QVERIFY2(done.exitCode == 0, qPrintable(done.err));

        done = env.tool({u"start"_s, name});
        QVERIFY2(done.exitCode == 0, qPrintable(done.err));
        const bool ready = env.waitForLog(name, QRegularExpression(u"UP-FROM-FLOPPY[^U]*UP-FROM-FLOPPY[^U]*DISK-READY"_s), 120000);
        if (!ready) {
            env.keepScreenshot(name);
        }
        QVERIFY(ready);
        // DOS switches the VM off itself.
        QVERIFY(env.waitForState(name, u"stopped"_s, 20000));

        QCOMPARE(env.tool({u"floppy"_s, u"eject"_s, name, u"fd0"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"start"_s, name}).exitCode, 0);
        QVERIFY(env.waitForLog(name, QRegularExpression(u"UP-FROM-DISK"_s), 60000));
    }

    // KEY-1: a text typed at the prompt, where there is no other way in.
    void typing()
    {
        const QString name = u"dostyping"_s;
        const Outcome created = create(name);
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        const Result<QByteArray> floppy = withStartFiles(m_floppy, "@echo off\r\nset PATH=A:\\FREEDOS\\BIN\r\necho READY-TO-TYPE>COM1\r\n");
        QVERIFY(floppy.has_value());
        const QString path = env.workDir() + u"/typing.img"_s;
        QVERIFY(writeFileAtomic(path, *floppy).has_value());
        QCOMPARE(env.tool({u"floppy"_s, u"insert"_s, name, u"fd0"_s, path}).exitCode, 0);
        QCOMPARE(env.tool({u"start"_s, name}).exitCode, 0);
        QVERIFY(env.waitForLog(name, QRegularExpression(u"READY-TO-TYPE"_s), 60000));
        const Outcome done =
            env.tool({u"type"_s, name, u"echo Typed: (1+2) = {3}; \"A_b\" ~ @ # $ ^ & * ' ? / \\ [x] >COM1"_s, u"--layout"_s, u"us"_s, u"--enter"_s});
        QVERIFY2(done.exitCode == 0, qPrintable(done.err));
        const bool arrived =
            env.waitForLog(name, QRegularExpression(QRegularExpression::escape(u"Typed: (1+2) = {3}; \"A_b\" ~ @ # $ ^ & * ' ? / \\ [x]"_s)), 20000);
        if (!arrived) {
            env.keepScreenshot(name);
        }
        QVERIFY(arrived);
    }

    void cd()
    {
        const Result<QByteArray> floppy = withStartFiles(m_floppy, "@echo off\r\necho UP-FROM-CD>COM1\r\n");
        QVERIFY(floppy.has_value());
        const QString iso = env.workDir() + u"/dos.iso"_s;
        QVERIFY(writeFloppyIso(iso, u"DOS"_s, *floppy).has_value());
        const Outcome created = create(u"doscd"_s, {u"--iso"_s, iso});
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        const Outcome started = env.tool({u"start"_s, u"doscd"_s});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(env.waitForLog(u"doscd"_s, QRegularExpression(u"UP-FROM-CD"_s), 60000));
    }
};

QTEST_GUILESS_MAIN(DosITest)

#include "dositest.moc"
