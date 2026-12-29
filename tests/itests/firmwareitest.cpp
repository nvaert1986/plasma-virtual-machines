// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests of UEFI, Secure Boot and the TPM (TST-14).

#include "itestsupport.h"

#include "config/vmstore.h"
#include "util/fileio.h"
#include "util/process.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTest>
#include <QThread>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

class FirmwareITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();
    const QRegularExpression m_login{u"login: "_s};
    const QString m_efivars = u"/sys/firmware/efi/efivars/"_s;

    /// Processes of this VM's TPM.
    [[nodiscard]] int tpmProcesses(const QString &runtimeDir) const
    {
        const Result<ProcessOutput> found = runProcess(u"pgrep"_s, {u"-c"_s, u"-f"_s, u"^[^ ]*swtpm socket .*"_s + QRegularExpression::escape(runtimeDir)});
        return found ? QString::fromLatin1(found->standardOutput).trimmed().toInt() : -1;
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
        const QJsonArray checks = env.tool({u"doctor"_s, u"--json"_s}).json().value("checks"_L1).toArray();
        for (const auto &entry : checks) {
            const QJsonObject check = entry.toObject();
            const QString id = check.value("id"_L1).toString();
            if ((id == u"uefi"_s || id == u"swtpm"_s) && check.value("level"_L1).toString() != u"ok"_s) {
                QSKIP(qPrintable(check.value("message"_L1).toString()));
            }
        }
    }

    void cleanup()
    {
        env.stopAll();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // FW-1 to FW-3, TPM-1, TPM-2, all together as Windows 11 needs them.
    void secureBootAndTpm()
    {
        const QString name = u"secure"_s;
        const Status created = env.createVm(name, {u"--firmware"_s, u"uefi"_s, u"--secure-boot"_s, u"on"_s, u"--tpm"_s, u"on"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const QString store = env.folderOf(name) + u"/uefi/variables.fd"_s;
        const QByteArray fresh = *readFileLimited(store, 1 << 24);

        QElapsedTimer timer;
        timer.start();
        const Outcome started = env.tool({u"start"_s, name});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(env.waitForLog(name, m_login, env.bootTimeoutMs()));
        qInfo("from start to login prompt: %lld ms", timer.elapsed());

        Result<SerialSession> shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        const QString secureBoot = u"echo SB=$(od -An -tu1 -j4 -N1 %1SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c | tr -d ' ')="_s.arg(m_efivars);
        QCOMPARE(*shell->run(secureBoot, &output), 0);
        QVERIFY2(output.contains(u"SB=1="_s), qPrintable(output));
        QCOMPARE(*shell->run(u"echo TPM=$(cat /sys/class/tpm/tpm0/tpm_version_major)="_s, &output), 0);
        QVERIFY2(output.contains(u"TPM=2="_s), qPrintable(output));
        // Something the guest stores in the firmware.
        const QString mine = m_efivars + u"PlasmaVmTest-12345678-1234-1234-1234-123456789abc"_s;
        QCOMPARE(*shell->run(u"printf '\\7\\0\\0\\0kept' > "_s + mine + u" && sync"_s, &output), 0);
        shell->close();

        const QString runtimeDir = env.runtimeDir(name);
        QCOMPARE(tpmProcesses(runtimeDir), 1);
        QVERIFY(!QDir(env.folderOf(name) + u"/tpm"_s).entryList(QDir::Files).isEmpty());
        QCOMPARE(QFile::permissions(env.folderOf(name) + u"/tpm"_s) & (QFileDevice::ReadGroup | QFileDevice::ReadOther), QFileDevice::Permissions());
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        QVERIFY(env.waitForState(name, u"stopped"_s, 10000));
        QCOMPARE(tpmProcesses(runtimeDir), 0);
        QVERIFY(*readFileLimited(store, 1 << 24) != fresh);

        // The same store is used at the next start.
        QCOMPARE(env.tool({u"start"_s, name}).exitCode, 0);
        QVERIFY(env.waitForLog(name, m_login, env.bootTimeoutMs()));
        shell = SerialSession::open(name);
        QVERIFY(shell.has_value());
        QCOMPARE(*shell->run(u"grep -c kept "_s + mine, &output), 0);
        shell->close();
    }

    // FW-5. Needs the VM of the test before, so it makes its own.
    void reset()
    {
        const QString name = u"reset"_s;
        QVERIFY(env.createVm(name, {u"--firmware"_s, u"uefi"_s}).has_value());
        const QString store = env.folderOf(name) + u"/uefi/variables.fd"_s;
        const QByteArray fresh = *readFileLimited(store, 1 << 24);
        QVERIFY(writeFileAtomic(store, "damaged").has_value());
        QVERIFY(env.tool({u"uefi"_s, u"reset"_s, name}).exitCode != 0);
        QCOMPARE(*readFileLimited(store, 1 << 24), QByteArray("damaged"));
        const Outcome done = env.tool({u"uefi"_s, u"reset"_s, name, u"--yes"_s});
        QVERIFY2(done.exitCode == 0, qPrintable(done.err));
        QCOMPARE(*readFileLimited(store, 1 << 24), fresh);
        QCOMPARE(*readFileLimited(store + u".1.bak"_s, 100), QByteArray("damaged"));
        QCOMPARE(env.tool({u"start"_s, name}).exitCode, 0);
        QVERIFY(env.waitForLog(name, m_login, env.bootTimeoutMs()));
        QVERIFY(env.tool({u"uefi"_s, u"reset"_s, name, u"--yes"_s}).exitCode != 0);
    }

    // FW-4: the first entry of the firmware's own boot order is the drive that comes first.
    void bootOrder()
    {
        const QString name = u"order"_s;
        QVERIFY(env.createVm(name, {u"--firmware"_s, u"uefi"_s, u"--machine"_s, u"i440fx"_s}).has_value());
        const QString iso = env.workDir() + u"/data.iso"_s;
        QVERIFY(writeBootableIso(iso, u"DATA"_s, "not for UEFI").has_value());
        QCOMPARE(env.tool({u"cd"_s, u"add"_s, name, iso}).exitCode, 0);
        const QString question = u"first=$(od -An -tx2 -j4 -N2 %1BootOrder-8be4df61-93ca-11d2-aa0d-00e098032b8c | tr -d ' ' | tr a-f A-F); tr -d '\\0' < %1Boot$first-8be4df61-93ca-11d2-aa0d-00e098032b8c | tr -c 'A-Za-z0-9 -' .; echo"_s
                                     .arg(m_efivars);
        for (const bool cdFirst : {true, false}) {
            const QStringList order = cdFirst ? QStringList{u"cd0"_s, u"disk0"_s} : QStringList{u"disk0"_s, u"cd0"_s};
            QCOMPARE(env.tool(QStringList{u"boot-order"_s, name} + order).exitCode, 0);
            QCOMPARE(env.tool({u"start"_s, name}).exitCode, 0);
            QVERIFY(env.waitForLog(name, m_login, env.bootTimeoutMs()));
            Result<SerialSession> shell = SerialSession::open(name);
            QVERIFY(shell.has_value());
            QString output;
            QCOMPARE(*shell->run(question, &output), 0);
            QVERIFY2(output.contains(u"DVD-ROM"_s) == cdFirst, qPrintable(output));
            shell->close();
            QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        }
    }

    // FW-2, TPM-4: what is missing is named, and other VMs are not affected.
    void missingParts()
    {
        QVERIFY(env.createVm(u"missing"_s, {u"--firmware"_s, u"uefi"_s, u"--tpm"_s, u"on"_s}).has_value());
        const QString empty = env.workDir() + u"/empty"_s;
        QVERIFY(QDir().mkpath(empty));
        Outcome refused = env.tool({u"start"_s, u"missing"_s}, 60000, {{u"PLASMA_VM_FIRMWARE_DIRS"_s, empty}});
        QCOMPARE(refused.exitCode, 5);
        QVERIFY2(refused.err.contains(u"UEFI"_s), qPrintable(refused.err));
        refused = env.tool({u"start"_s, u"missing"_s}, 60000, {{u"PLASMA_VM_SWTPM"_s, u"/nonexistent/swtpm"_s}});
        QCOMPARE(refused.exitCode, 5);
        QVERIFY2(refused.err.contains(u"swtpm"_s), qPrintable(refused.err));

        QVERIFY(env.createVm(u"plain"_s).has_value());
        const Outcome started = env.tool({u"start"_s, u"plain"_s}, 60000, {{u"PLASMA_VM_SWTPM"_s, u"/nonexistent/swtpm"_s}, {u"PLASMA_VM_FIRMWARE_DIRS"_s, empty}});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
    }

    // TPM-2: when QEMU ends before it connected, nothing stays behind.
    void tpmEndsWithoutQemu()
    {
        const QString name = u"early"_s;
        QVERIFY(env.createVm(name, {u"--tpm"_s, u"on"_s}).has_value());
        const QString runtimeDir = env.runtimeDir(name);
        Result<VmConfig> config = VmStore::load(env.folderOf(name));
        QVERIFY(config.has_value());
        config->extraArgs.append(u"-no-such-option"_s);
        QVERIFY(VmStore::save(env.folderOf(name), *config).has_value());
        QVERIFY(env.agree(env.folderOf(name), *config).has_value());
        const Outcome failed = env.tool({u"start"_s, name});
        QVERIFY(failed.exitCode != 0);
        QVERIFY2(failed.err.contains(u"no-such-option"_s), qPrintable(failed.err));
        for (int attempt = 0; attempt < 50 && tpmProcesses(runtimeDir) > 0; ++attempt) {
            QThread::msleep(100);
        }
        QCOMPARE(tpmProcesses(runtimeDir), 0);
    }
};

QTEST_GUILESS_MAIN(FirmwareITest)

#include "firmwareitest.moc"
