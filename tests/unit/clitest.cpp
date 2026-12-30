// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Runs the built `plasma-vm` program with its own configuration, cache and VM location,
// so nothing of the user's is read or changed. No virtual machine is started here; that
// is what the guest boot tests do.

#include "config/hardware.h"
#include "config/vmstore.h"
#include "host/qemuprobe.h"
#include "inventedhost.h"
#include "inventedmedia.h"
#include "lifecycle/launchplan.h"
#include "qemu/qemuimg.h"
#include "registry/localaccess.h"
#include "testsupport.h"
#include "unattended/answerfile.h"
#include "util/paths.h"
#include "util/process.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

#include <algorithm>
#include <clocale>

#include <sys/socket.h>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

namespace
{

struct Outcome {
    int exitCode = -1;
    QString out;
    QString err;

    [[nodiscard]] QJsonObject json() const
    {
        return QJsonDocument::fromJson(out.toUtf8()).object();
    }
};

/// The serial port socket of a VM that is not running, served by the test instead of QEMU.
class FakeSerialPort
{
public:
    explicit FakeSerialPort(const QString &vmFolder)
    {
        if (const Result<VmConfig> config = VmStore::load(vmFolder)) {
            m_runtimeDir = Paths::runtimeDir(config->uuid).value_or(QString());
        }
    }

    ~FakeSerialPort()
    {
        m_server.close();
        if (!m_runtimeDir.isEmpty()) {
            QDir(m_runtimeDir).removeRecursively();
        }
    }

    FakeSerialPort(const FakeSerialPort &) = delete;
    FakeSerialPort &operator=(const FakeSerialPort &) = delete;

    bool listen()
    {
        return !m_runtimeDir.isEmpty() && QDir().mkpath(m_runtimeDir) && m_server.listen(m_runtimeDir + u"/serial0.sock"_s);
    }

    QLocalSocket *accept()
    {
        return m_server.waitForNewConnection(10000) ? m_server.nextPendingConnection() : nullptr;
    }

private:
    QString m_runtimeDir;
    QLocalServer m_server;
};

} // namespace

class CliTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_home;
    QString m_location;
    bool m_toolsPresent = false;

    QProcessEnvironment toolEnvironment() const
    {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(u"HOME"_s, m_home.path());
        environment.insert(u"XDG_CONFIG_HOME"_s, m_home.filePath(u"config"_s));
        environment.insert(u"XDG_CACHE_HOME"_s, m_home.filePath(u"cache"_s));
        environment.insert(u"PLASMA_VM_UNIT_PREFIX"_s, u"plasma-vm-clitest-"_s);
        environment.insert(u"PLASMA_VM_LAUNCHER"_s, QStringLiteral(PVM_LAUNCHER_BINARY));
        environment.insert(u"PLASMA_VM_SWITCH"_s, QStringLiteral(PVM_SWITCH_BINARY));
        environment.insert(u"PLASMA_VM_CLI"_s, QStringLiteral(PVM_CLI_BINARY));
        environment.insert(u"LC_ALL"_s, u"C.UTF-8"_s);
        environment.remove(u"VISUAL"_s);
        environment.remove(u"EDITOR"_s);
        return environment;
    }

    /// Tells what a process that does not go on is doing.
    static void reportStuck(const QProcess &process, const char *phase)
    {
        qWarning() << "stuck while" << phase << process.arguments() << process.errorString();
        const QString folder = u"/proc/%1/"_s.arg(process.processId());
        for (const QString &name : {u"cmdline"_s, u"status"_s, u"wchan"_s, u"syscall"_s}) {
            QFile file(folder + name);
            if (file.open(QIODevice::ReadOnly)) {
                qWarning().noquote() << name << file.readAll().replace('\0', ' ').left(600);
            }
        }
    }

    Outcome run(const QStringList &arguments, const QByteArray &input = {}) const
    {
        QProcess process;
        process.setProcessEnvironment(toolEnvironment());
        process.start(QStringLiteral(PVM_CLI_BINARY), arguments);
        Outcome outcome;
        if (!process.waitForStarted(10000)) {
            reportStuck(process, "starting");
            return outcome;
        }
        process.write(input);
        process.closeWriteChannel();
        // In parts: with ThreadSanitizer the end of a process was twice not noticed for the whole
        // time of one wait, although the process was gone.
        bool finished = false;
        for (int part = 0; part < 12 && !finished; ++part) {
            finished = process.waitForFinished(5000);
        }
        if (!finished) {
            reportStuck(process, "running");
            process.kill();
            return outcome;
        }
        outcome.exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -2;
        outcome.out = QString::fromUtf8(process.readAllStandardOutput());
        outcome.err = QString::fromUtf8(process.readAllStandardError());
        return outcome;
    }

    QString folderOf(const QString &name) const
    {
        return QDir(m_location).filePath(name);
    }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_home.isValid());
        m_location = m_home.filePath(u"VM"_s);
        m_toolsPresent = !QStandardPaths::findExecutable(u"qemu-system-x86_64"_s).isEmpty() && !QStandardPaths::findExecutable(u"qemu-img"_s).isEmpty();
    }

    // CLI-3, CLI-5.
    void usageAndHelp()
    {
        Outcome outcome = run({});
        QCOMPARE(outcome.exitCode, 2);
        QVERIFY(outcome.err.contains(u"Usage: plasma-vm"_s));
        QVERIFY(outcome.out.isEmpty());

        outcome = run({u"--help"_s});
        QCOMPARE(outcome.exitCode, 0);
        QVERIFY(outcome.out.contains(u"disk add <vm>"_s));
        // Commands the application runs itself are not advertised.
        QVERIFY(!outcome.out.contains(u"internal unit"_s));

        outcome = run({u"frobnicate"_s});
        QCOMPARE(outcome.exitCode, 2);

        outcome = run({u"disk"_s});
        QCOMPARE(outcome.exitCode, 2);
        QVERIFY(outcome.err.contains(u"disk remove"_s));

        outcome = run({u"disk"_s, u"--help"_s});
        QCOMPARE(outcome.exitCode, 0);

        outcome = run({u"create"_s, u"--help"_s});
        QCOMPARE(outcome.exitCode, 0);
        QVERIFY(outcome.out.contains(u"--disk <size>"_s));

        outcome = run({u"status"_s});
        QCOMPARE(outcome.exitCode, 2);
        outcome = run({u"status"_s, u"a"_s, u"b"_s});
        QCOMPARE(outcome.exitCode, 2);
        outcome = run({u"list"_s, u"--no-such-option"_s});
        QCOMPARE(outcome.exitCode, 2);
    }

    void manPage()
    {
        const Outcome outcome = run({u"internal"_s, u"man"_s});
        QCOMPARE(outcome.exitCode, 0);
        QVERIFY(outcome.out.startsWith(u".\\\""_s));
        QVERIFY(outcome.out.contains(u".SH COMMANDS"_s));
        QVERIFY(outcome.out.contains(u"show\\-command"_s));
        QVERIFY(outcome.out.contains(u".SH EXIT STATUS"_s));

        // DOC-2: every command of the help is in it.
        const QStringList lines = run({u"--help"_s}).out.split(u'\n');
        int commands = 0;
        for (const QString &line : lines) {
            if (!line.startsWith("  "_L1) || line.startsWith("   "_L1)) {
                continue;
            }
            const QString command = line.trimmed().section("  "_L1, 0, 0).section(u" <"_s, 0, 0).section(u" ["_s, 0, 0).section(u" in|"_s, 0, 0);
            QVERIFY2(outcome.out.contains(QString(command).replace(u'-', u"\\-"_s)), qPrintable(command));
            ++commands;
        }
        QVERIFY(commands > 60);
    }

    // CLI-2.
    void versionAsJson()
    {
        const Outcome outcome = run({u"version"_s, u"--json"_s});
        QCOMPARE(outcome.exitCode, 0);
        const QJsonObject json = outcome.json();
        QVERIFY(!json.value("version"_L1).toString().isEmpty());
        QCOMPARE(json.value("formatVersion"_L1).toInt(), CurrentFormatVersion);
    }

    void emptyList()
    {
        const Outcome outcome = run({u"list"_s, u"--json"_s});
        QCOMPARE(outcome.exitCode, 0);
        QVERIFY(outcome.json().value("vms"_L1).toArray().isEmpty());
        QVERIFY(outcome.json().value("problems"_L1).toArray().isEmpty());
        // REG-2: listing does not create the default location.
        QVERIFY(!QFileInfo::exists(m_location));
    }

    void doctorAsJson()
    {
        const Outcome outcome = run({u"doctor"_s, u"--json"_s});
        QVERIFY(outcome.exitCode == 0 || outcome.exitCode == 5);
        const QJsonArray checks = outcome.json().value("checks"_L1).toArray();
        QVERIFY(checks.size() >= 8);
        QCOMPARE(outcome.json().value("ok"_L1).toBool(), outcome.exitCode == 0);
    }

    void notFound()
    {
        QCOMPARE(run({u"status"_s, u"nosuch"_s}).exitCode, 3);
        QCOMPARE(run({u"start"_s, u"nosuch"_s}).exitCode, 3);
    }

    void createRejectsBadInput()
    {
        QCOMPARE(run({u"create"_s, u"bad name"_s}).exitCode, 2);
        QCOMPARE(run({u"create"_s, u"-x"_s}).exitCode, 2);
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        QCOMPARE(run({u"create"_s, u"t0"_s, u"--disk"_s, u"1G"_s, u"--image"_s, u"/x"_s}).exitCode, 2);
        QCOMPARE(run({u"create"_s, u"t0"_s, u"--nic"_s, u"bridge"_s}).exitCode, 2);
        QCOMPARE(run({u"create"_s, u"t0"_s, u"--memory"_s, u"lots"_s}).exitCode, 2);
        QCOMPARE(run({u"create"_s, u"t0"_s, u"--cpus"_s, u"0"_s}).exitCode, 6);
        QCOMPARE(run({u"create"_s, u"t0"_s, u"--image"_s, u"/nonexistent/image.qcow2"_s}).exitCode, 3);
        // Nothing may be left behind by the failed attempts.
        QVERIFY(!QFileInfo::exists(folderOf(u"t0"_s)));
    }

    void create()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const Outcome outcome = run({u"create"_s, u"t1"_s, u"--disk"_s, u"64M"_s, u"--memory"_s, u"512M"_s, u"--cpus"_s, u"1"_s, u"--os"_s, u"debian13"_s});
        QVERIFY2(outcome.exitCode == 0, qPrintable(outcome.err));
        const Result<VmConfig> config = VmStore::load(folderOf(u"t1"_s));
        QVERIFY2(config.has_value(), qPrintable(config ? QString() : config.error().fullText()));
        QCOMPARE(config->name, u"t1"_s);
        QCOMPARE(config->memory.sizeMiB, 512);
        QCOMPARE(config->cpu.total(), 1);
        QCOMPARE(config->disks.size(), 1);
        QCOMPARE(config->disks.at(0).file, u"disks/disk0.qcow2"_s);
        QCOMPARE(config->disks.at(0).bootIndex, std::optional<int>(1));
        QCOMPARE(config->nics.size(), 1);
        QVERIFY(config->nics.at(0).backend == NicBackend::Passt);
        QVERIFY(config->machine.version.startsWith(u"pc-q35-"_s));
        QVERIFY(QFileInfo(folderOf(u"t1/disks/disk0.qcow2"_s)).isFile());

        // CFG-2: names are unique, ignoring case.
        QCOMPARE(run({u"create"_s, u"T1"_s}).exitCode, 4);

        const QJsonArray vms = run({u"list"_s, u"--json"_s}).json().value("vms"_L1).toArray();
        QCOMPARE(vms.size(), 1);
        QCOMPARE(vms.at(0).toObject().value("name"_L1).toString(), u"t1"_s);
    }

    void addressing()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const QString uuid = run({u"status"_s, u"t1"_s, u"--json"_s}).json().value("uuid"_L1).toString();
        QCOMPARE(uuid.size(), 36);
        // CLI-1: name in any case, full identity, prefix of 8, folder path.
        QCOMPARE(run({u"config"_s, u"show"_s, u"T1"_s}).exitCode, 0);
        QCOMPARE(run({u"config"_s, u"show"_s, uuid}).exitCode, 0);
        QCOMPARE(run({u"config"_s, u"show"_s, uuid.left(8)}).exitCode, 0);
        QCOMPARE(run({u"config"_s, u"show"_s, uuid.left(7)}).exitCode, 3);
        QCOMPARE(run({u"config"_s, u"show"_s, folderOf(u"t1"_s)}).exitCode, 0);
    }

    void set()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        QCOMPARE(run({u"set"_s, u"t1"_s, u"memory"_s, u"1G"_s}).exitCode, 0);
        QCOMPARE(run({u"set"_s, u"t1"_s, u"cpus"_s, u"2"_s}).exitCode, 0);
        QCOMPARE(run({u"set"_s, u"t1"_s, u"autostart"_s, u"on"_s}).exitCode, 0);
        QCOMPARE(run({u"set"_s, u"t1"_s, u"description"_s, u"A test machine"_s}).exitCode, 0);
        const Result<VmConfig> config = VmStore::load(folderOf(u"t1"_s));
        QVERIFY(config.has_value());
        QCOMPARE(config->memory.sizeMiB, 1024);
        QCOMPARE(config->cpu.cores, 2);
        QVERIFY(config->lifecycle.autostart);
        QCOMPARE(config->description, u"A test machine"_s);
        // Written once when it was created, then once per setting.
        QCOMPARE(config->revision, 4);

        QCOMPARE(run({u"set"_s, u"t1"_s, u"colour"_s, u"blue"_s}).exitCode, 2);
        QCOMPARE(run({u"set"_s, u"t1"_s, u"autostart"_s, u"maybe"_s}).exitCode, 2);
        QCOMPARE(run({u"set"_s, u"t1"_s, u"cpus"_s, u"0"_s}).exitCode, 6);
        QCOMPARE(run({u"set"_s, u"t1"_s, u"machine-version"_s, u"pc-q35-1.0"_s}).exitCode, 2);
        // A long timeout is accepted with a warning.
        const Outcome longTimeout = run({u"set"_s, u"t1"_s, u"shutdown-timeout"_s, u"300"_s});
        QCOMPARE(longTimeout.exitCode, 0);
        QVERIFY(longTimeout.out.contains(u"Warning"_s));
        QCOMPARE(run({u"set"_s, u"t1"_s, u"shutdown-timeout"_s, u"90"_s}).exitCode, 0);
    }

    void disks()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        QCOMPARE(run({u"disk"_s, u"add"_s, u"t1"_s}).exitCode, 2);
        QCOMPARE(run({u"disk"_s, u"add"_s, u"t1"_s, u"--create"_s, u"32M"_s}).exitCode, 0);
        const QString image = folderOf(u"t1/disks/disk1.qcow2"_s);
        QVERIFY(QFileInfo(image).isFile());

        QJsonArray disks = run({u"disk"_s, u"list"_s, u"t1"_s, u"--json"_s}).json().value("disks"_L1).toArray();
        QCOMPARE(disks.size(), 2);
        // Only the first disk is a boot disk.
        QVERIFY(disks.at(0).toObject().contains("bootIndex"_L1));
        QVERIFY(!disks.at(1).toObject().contains("bootIndex"_L1));

        // STO-6: a disk only becomes larger.
        const auto sizeOf = [](const QString &file) {
            return QemuImg::info(u"qemu-img"_s, file)->virtualSizeBytes / (1024 * 1024);
        };
        QCOMPARE(run({u"disk"_s, u"grow"_s, u"t1"_s, u"disk1"_s, u"48M"_s}).exitCode, 0);
        QCOMPARE(sizeOf(image), 48);
        QCOMPARE(run({u"disk"_s, u"grow"_s, u"t1"_s, u"disk1"_s, u"+16M"_s}).exitCode, 0);
        QCOMPARE(sizeOf(image), 64);
        for (const QString &size : {u"64M"_s, u"32M"_s, u"999999T"_s, u"large"_s}) {
            QCOMPARE(run({u"disk"_s, u"grow"_s, u"t1"_s, u"disk1"_s, size}).exitCode, 2);
        }
        QCOMPARE(run({u"disk"_s, u"grow"_s, u"t1"_s, u"disk7"_s, u"1G"_s}).exitCode, 3);
        QCOMPARE(sizeOf(image), 64);

        // An image outside the folder is attached in place, with its detected format.
        const QString outside = m_home.filePath(u"outside.img"_s);
        QFile raw(outside);
        QVERIFY(raw.open(QIODevice::WriteOnly));
        QVERIFY(raw.resize(1024 * 1024));
        raw.close();
        QCOMPARE(run({u"disk"_s, u"add"_s, u"t1"_s, u"--file"_s, outside, u"--readonly"_s}).exitCode, 0);
        const Result<VmConfig> config = VmStore::load(folderOf(u"t1"_s));
        QCOMPARE(config->disks.at(2).file, outside);
        QVERIFY(config->disks.at(2).format == DiskFormat::Raw);
        QVERIFY(config->disks.at(2).readOnly);

        // STO-3: removing keeps the file unless asked; outside files are never deleted.
        QCOMPARE(run({u"disk"_s, u"grow"_s, u"t1"_s, u"disk2"_s, u"2M"_s}).exitCode, 4);
        QCOMPARE(run({u"disk"_s, u"remove"_s, u"t1"_s, u"disk2"_s, u"--delete-file"_s, u"--yes"_s}).exitCode, 2);
        QCOMPARE(run({u"disk"_s, u"remove"_s, u"t1"_s, u"disk2"_s}).exitCode, 0);
        QVERIFY(QFileInfo::exists(outside));
        // CLI-4: no terminal and no --yes means no deletion.
        QCOMPARE(run({u"disk"_s, u"remove"_s, u"t1"_s, u"disk1"_s, u"--delete-file"_s}).exitCode, 2);
        QVERIFY(QFileInfo::exists(image));
        QCOMPARE(run({u"disk"_s, u"remove"_s, u"t1"_s, u"disk1"_s, u"--delete-file"_s, u"--yes"_s}).exitCode, 0);
        QVERIFY(!QFileInfo::exists(image));
        QCOMPARE(run({u"disk"_s, u"remove"_s, u"t1"_s, u"disk1"_s}).exitCode, 3);
    }

    // CLI-12: the hardware of format 3 at the command line.
    void hardware()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const auto load = [this] {
            return *VmStore::load(folderOf(u"old"_s));
        };
        const Outcome created =
            run({u"create"_s, u"old"_s, u"--os"_s, u"winxp"_s, u"--disk"_s, u"16M"_s, u"--location"_s, m_location, u"--sound"_s, u"es1370"_s});
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        QVERIFY(load().machine.chipset == Chipset::I440fx);
        QVERIFY(load().disks.at(0).bus == DiskBus::Ide);
        QVERIFY(load().sound.model == SoundModel::Es1370 && load().sound.output == SoundOutput::Off);

        QCOMPARE(run({u"disk"_s, u"add"_s, u"old"_s, u"--create"_s, u"1M"_s, u"--bus"_s, u"virtio-scsi"_s}).exitCode, 0);
        QCOMPARE(run({u"disk"_s, u"bus"_s, u"old"_s, u"disk1"_s, u"ide"_s}).exitCode, 0);
        QVERIFY(load().disks.at(1).bus == DiskBus::Ide);
        QVERIFY(!load().scsiController);
        const Outcome sas = run({u"disk"_s, u"bus"_s, u"old"_s, u"disk0"_s, u"lsi-sas"_s});
        QCOMPARE(sas.exitCode, 0);
        QVERIFY2(sas.out.contains(u"cannot start"_s), qPrintable(sas.out));
        QCOMPARE(load().scsiCards.size(), 1);
        const Outcome mega = run({u"disk"_s, u"bus"_s, u"old"_s, u"disk0"_s, u"megasas"_s});
        QCOMPARE(mega.exitCode, 0);
        QVERIFY2(!mega.out.contains(u"Warning"_s), qPrintable(mega.out));
        QVERIFY(load().scsiCards.size() == 1 && load().scsiCards.at(0).model == DiskBus::MegaSas);
        QCOMPARE(run({u"disk"_s, u"bus"_s, u"old"_s, u"disk0"_s, u"ide"_s}).exitCode, 0);
        QVERIFY(load().scsiCards.isEmpty());
        // The error names what is possible.
        const Outcome wrongBus = run({u"disk"_s, u"bus"_s, u"old"_s, u"disk1"_s, u"nvme"_s});
        QCOMPARE(wrongBus.exitCode, 2);
        QVERIFY2(wrongBus.err.contains(u"virtio-scsi"_s), qPrintable(wrongBus.err));
        QCOMPARE(run({u"nic"_s, u"model"_s, u"old"_s, u"net0"_s, u"pcnet"_s}).exitCode, 0);
        QVERIFY(load().nics.at(0).model == NicModel::Pcnet);

        const QString floppy = m_home.filePath(u"floppy.img"_s);
        QFile image(floppy);
        QVERIFY(image.open(QIODevice::WriteOnly) && image.resize(1474560));
        image.close();
        const auto drives = load().floppies.size();
        QCOMPARE(run({u"floppy"_s, u"add"_s, u"old"_s}).exitCode, 0);
        QCOMPARE(load().floppies.size(), drives + 1);
        QCOMPARE(run({u"floppy"_s, u"insert"_s, u"old"_s, u"fd0"_s, floppy, u"--readonly"_s}).exitCode, 0);
        QVERIFY(load().floppies.at(0).readOnly);
        QCOMPARE(load().floppies.at(0).file, floppy);
        QCOMPARE(run({u"floppy"_s, u"insert"_s, u"old"_s, u"fd0"_s, m_home.filePath(u"none.img"_s)}).exitCode, 3);
        QCOMPARE(run({u"floppy"_s, u"eject"_s, u"old"_s, u"fd0"_s}).exitCode, 0);
        QVERIFY(load().floppies.at(0).file.isEmpty());
        QCOMPARE(run({u"floppy"_s, u"eject"_s, u"old"_s, u"fd7"_s}).exitCode, 3);

        for (const auto &[key, value] : {std::pair{u"cpu"_s, u"EPYC-Rome"_s},
                                         {u"cpu"_s, u"pentium3"_s},
                                         {u"clock"_s, u"localtime"_s},
                                         {u"video"_s, u"cirrus"_s},
                                         {u"usb"_s, u"uhci"_s},
                                         {u"sound"_s, u"none"_s}}) {
            const Outcome set = run({u"set"_s, u"old"_s, key, value});
            QVERIFY2(set.exitCode == 0, qPrintable(key + set.err));
        }
        QCOMPARE(run({u"set"_s, u"old"_s, u"cpu"_s, u"z80"_s}).exitCode, 2);
        // HW-12, HW-13.
        for (const auto &[key, value] : {std::pair{u"sockets"_s, u"2"_s}, {u"cores"_s, u"3"_s}, {u"threads"_s, u"2"_s}, {u"numa"_s, u"on"_s}}) {
            QCOMPARE(run({u"set"_s, u"old"_s, key, value}).exitCode, 0);
        }
        QCOMPARE(load().cpu.total(), 12);
        QVERIFY(load().cpu.numa);
        QVERIFY(run({u"status"_s, u"old"_s}).out.contains(u"12 (sockets: 2, cores for each: 3, threads for each core: 2, NUMA)"_s));
        QCOMPARE(run({u"set"_s, u"old"_s, u"sockets"_s, u"9"_s}).exitCode, 6);
        QCOMPARE(run({u"set"_s, u"old"_s, u"cores"_s, u"many"_s}).exitCode, 2);
        QCOMPARE(run({u"create"_s, u"both"_s, u"--cpus"_s, u"2"_s, u"--sockets"_s, u"2"_s}).exitCode, 2);
        // HW-14 to HW-16, LIFE-15.
        for (const auto &[key, value] : {std::pair{u"balloon"_s, u"on"_s},
                                         {u"rng"_s, u"off"_s},
                                         {u"start-order"_s, u"2"_s},
                                         {u"start-delay"_s, u"5"_s},
                                         {u"video"_s, u"none"_s},
                                         {u"video"_s, u"vga"_s}}) {
            const Outcome set = run({u"set"_s, u"old"_s, key, value});
            QVERIFY2(set.exitCode == 0, qPrintable(key + set.err));
        }
        QVERIFY(load().memory.balloon.has_value() && !load().rng.enabled);
        QCOMPARE(load().lifecycle.startOrder, 2);
        QCOMPARE(load().lifecycle.startDelaySec, 5);
        QCOMPARE(run({u"set"_s, u"old"_s, u"start-delay"_s, u"soon"_s}).exitCode, 2);
        // ADV-11.
        for (const auto &[key, value] : {std::pair{u"cpu-functions"_s, u"aes=on,vmx=off"_s},
                                         {u"cpu-limit"_s, u"1.5"_s},
                                         {u"host-cpus"_s, u"0-1,3"_s},
                                         {u"watchdog"_s, u"pause"_s},
                                         {u"generation-id"_s, u"on"_s},
                                         {u"smbios-serial"_s, u"S/N 1"_s},
                                         {u"smbios-manufacturer"_s, u"Example, Inc."_s}}) {
            const Outcome set = run({u"set"_s, u"old"_s, key, value});
            QVERIFY2(set.exitCode == 0, qPrintable(key + set.err));
        }
        const VmConfig special = load();
        QCOMPARE(special.cpu.features, (QList<CpuFeature>{{u"aes"_s, true}, {u"vmx"_s, false}}));
        QCOMPARE(special.hostShare, (HostShareConfig{150, {0, 1, 3}}));
        QCOMPARE(run({u"set"_s, u"old"_s, u"iommu"_s, u"intel"_s}).exitCode, 6);
        QVERIFY(special.machine.generationId && special.watchdog.pci && special.watchdog.enabled && special.watchdog.action == WatchdogAction::Pause);
        QCOMPARE(special.smbios.manufacturer, u"Example, Inc."_s);
        QCOMPARE(run({u"set"_s, u"old"_s, u"generation-id"_s, u"on"_s}).exitCode, 0);
        QCOMPARE(load().machine.generationId, special.machine.generationId);
        for (const auto &[key, value] : {std::pair{u"cpu-functions"_s, u"nonsense=on"_s},
                                         {u"cpu-limit"_s, u"0"_s},
                                         {u"host-cpus"_s, u"x"_s},
                                         {u"iommu"_s, u"amd"_s},
                                         {u"watchdog"_s, u"on"_s}}) {
            QCOMPARE(run({u"set"_s, u"old"_s, key, value}).exitCode, 2);
        }
        for (const auto &[key, value] : {std::pair{u"cpu-functions"_s, u"none"_s},
                                         {u"cpu-limit"_s, u"off"_s},
                                         {u"host-cpus"_s, u"all"_s},
                                         {u"iommu"_s, u"none"_s},
                                         {u"watchdog"_s, u"off"_s},
                                         {u"generation-id"_s, u"off"_s},
                                         {u"smbios-serial"_s, QString()},
                                         {u"smbios-manufacturer"_s, QString()}}) {
            QCOMPARE(run({u"set"_s, u"old"_s, key, value}).exitCode, 0);
        }
        QVERIFY(load().cpu.features.isEmpty() && load().hostShare == HostShareConfig{} && load().smbios == SmbiosConfig{} && !load().watchdog.enabled
                && !load().machine.generationId);
        // ADV-12, ADV-13, HW-20.
        for (const auto &[key, value] : {std::pair{u"parallel-port"_s, u"on"_s},
                                         {u"smbios-board-serial"_s, u"B1"_s},
                                         {u"smbios-firmware-release"_s, u"4.2"_s},
                                         {u"smbios-chassis-asset"_s, u"Tag"_s},
                                         {u"smbios-texts"_s, u"one\ntwo"_s},
                                         {u"hyperv-functions"_s, u"hv-crash,evmcs"_s}}) {
            const Outcome set = run({u"set"_s, u"old"_s, key, value});
            QVERIFY2(set.exitCode == 0, qPrintable(key + set.err));
        }
        const VmConfig thirteen = load();
        QVERIFY(thirteen.parallelPort && thirteen.cpu.hyperv);
        QCOMPARE(thirteen.cpu.hypervFunctions, (QStringList{u"hv-evmcs"_s, u"hv-crash"_s}));
        QCOMPARE(thirteen.smbios.board.serial, u"B1"_s);
        QCOMPARE(thirteen.smbios.chassis.asset, u"Tag"_s);
        QCOMPARE(thirteen.smbios.texts, (QStringList{u"one"_s, u"two"_s}));
        QCOMPARE(run({u"set"_s, u"old"_s, u"hyperv-functions"_s, u"syndbg"_s}).exitCode, 2);
        QCOMPARE(run({u"set"_s, u"old"_s, u"smbios-firmware-release"_s, u"x"_s}).exitCode, 6);
        QCOMPARE(run({u"set"_s, u"old"_s, u"hyperv"_s, u"off"_s}).exitCode, 0);
        QVERIFY(load().cpu.hypervFunctions.isEmpty());
        // CLI-31.
        for (const auto &[key, value] : {std::pair{u"spice"_s, u"on"_s},
                                         {u"vsock"_s, u"on"_s},
                                         {u"shared-memory"_s, u"lab:16"_s},
                                         {u"usb"_s, u"uhci"_s},
                                         {u"smartcard"_s, u"/invented/cards"_s},
                                         {u"smartcard-certificates"_s, u"a,b,c"_s}}) {
            const Outcome set = run({u"set"_s, u"old"_s, key, value});
            QVERIFY2(set.exitCode == 0, qPrintable(key + set.err));
        }
        const VmConfig linked = load();
        QVERIFY(linked.spiceScreen && linked.vsock.number == 3);
        QVERIFY(linked.memoryBlock.name == "lab"_L1 && linked.memoryBlock.sizeMiB == 16);
        QCOMPARE(linked.smartcard, (SmartcardConfig{CardSource::Certificates, u"/invented/cards"_s, {u"a"_s, u"b"_s, u"c"_s}, linked.smartcard.pci}));
        QCOMPARE(run({u"set"_s, u"old"_s, u"vsock"_s, u"99"_s}).exitCode, 0);
        QCOMPARE(run({u"set"_s, u"old"_s, u"vsock"_s, u"on"_s}).exitCode, 0);
        QCOMPARE(load().vsock.number, 99);
        for (const auto &[key, value, code] : {std::tuple{u"spice"_s, u"5900"_s, 2},
                                               {u"vsock"_s, u"2"_s, 6},
                                               {u"shared-memory"_s, u"lab"_s, 2},
                                               {u"shared-memory"_s, u"lab:17"_s, 6},
                                               {u"smartcard-certificates"_s, u"a,b"_s, 6}}) {
            QCOMPARE(run({u"set"_s, u"old"_s, key, value}).exitCode, code);
        }
        const Outcome viewer = run({u"viewer"_s, u"old"_s});
        QVERIFY(viewer.exitCode != 0 && viewer.err.contains(u"does not offer its screen"_s));
        for (const QString &key : {u"spice"_s, u"vsock"_s, u"shared-memory"_s, u"smartcard"_s}) {
            QCOMPARE(run({u"set"_s, u"old"_s, key, u"off"_s}).exitCode, 0);
        }
        QCOMPARE(run({u"set"_s, u"old"_s, u"smartcard-certificates"_s, u"a,b,c"_s}).exitCode, 2);
        QVERIFY(!load().spiceScreen && load().vsock == VsockConfig{} && load().memoryBlock == MemoryBlockConfig{} && load().smartcard == SmartcardConfig{});
        // It asks a running guest only.
        QVERIFY(run({u"balloon"_s, u"old"_s, u"256M"_s}).exitCode != 0);
        // SER-12.
        QCOMPARE(run({u"serial"_s, u"add"_s, u"old"_s}).exitCode, 0);
        QCOMPARE(run({u"serial"_s, u"add"_s, u"old"_s, u"/dev/ttyUSB7"_s}).exitCode, 0);
        QCOMPARE(run({u"serial"_s, u"remove"_s, u"old"_s, u"serial1"_s}).exitCode, 0);
        QCOMPARE(load().serials.size(), 2);
        QCOMPARE(load().serials.at(1).device, u"/dev/ttyUSB7"_s);
        QCOMPARE(run({u"serial"_s, u"remove"_s, u"old"_s, u"serial3"_s}).exitCode, 3);
        // STO-8, STO-9.
        const QString disk = load().disks.at(0).id;
        QCOMPARE(run({u"disk"_s, u"set"_s, u"old"_s, disk, u"cache"_s, u"writethrough"_s}).exitCode, 0);
        QCOMPARE(run({u"disk"_s, u"set"_s, u"old"_s, disk, u"discard"_s, u"off"_s}).exitCode, 0);
        QVERIFY(load().disks.at(0).cache == DiskCache::WriteThrough && !load().disks.at(0).discard);
        QCOMPARE(run({u"disk"_s, u"set"_s, u"old"_s, disk, u"cache"_s, u"fast"_s}).exitCode, 2);
        QCOMPARE(run({u"disk"_s, u"set"_s, u"old"_s, disk, u"colour"_s, u"red"_s}).exitCode, 2);
        QCOMPARE(run({u"disk"_s, u"set"_s, u"old"_s, disk, u"iothread"_s, u"on"_s}).exitCode, 6);
        // STO-10.
        const auto limits = [&](const QString &key, const QString &value) {
            const Outcome set = run({u"disk"_s, u"set"_s, u"old"_s, disk, key, value});
            return std::pair{set.exitCode, load().disks.at(0).limits};
        };
        QCOMPARE(limits(u"limit"_s, u"20M"_s), (std::pair{0, DiskLimits{.totalKiB = 20480}}));
        QCOMPARE(limits(u"limit-read"_s, u"1G"_s).first, 6);
        QCOMPARE(limits(u"limit"_s, u"none"_s), (std::pair{0, DiskLimits{}}));
        QCOMPARE(limits(u"limit-read"_s, u"100"_s), (std::pair{0, DiskLimits{.readKiB = 102400}}));
        QCOMPARE(limits(u"limit-write-ops"_s, u"500"_s), (std::pair{0, DiskLimits{.readKiB = 102400, .writeOperations = 500}}));
        QCOMPARE(limits(u"limit-ops"_s, u"many"_s).first, 2);
        QCOMPARE(limits(u"limit-ops"_s, u"-5"_s).first == 0, false);
        QCOMPARE(limits(u"limit-read"_s, u"none"_s).first, 0);
        QCOMPARE(limits(u"limit-write-ops"_s, u"none"_s), (std::pair{0, DiskLimits{}}));
        // NET-26, NET-27.
        const QString nic = load().nics.at(0).id;
        QCOMPARE(run({u"nic"_s, u"set"_s, u"old"_s, nic, u"mac"_s, u"52:54:00:AB:CD:EF"_s}).exitCode, 0);
        QCOMPARE(load().nics.at(0).mac, u"52:54:00:ab:cd:ef"_s);
        QCOMPARE(run({u"nic"_s, u"set"_s, u"old"_s, nic, u"mac"_s, u"53:54:00:ab:cd:ef"_s}).exitCode, 6);
        QCOMPARE(run({u"nic"_s, u"set"_s, u"old"_s, nic, u"mtu"_s, u"100"_s}).exitCode, 6);
        // SLP-5: the switch of one VM and the one for all.
        QVERIFY(load().lifecycle.pauseAtSleep);
        QCOMPARE(run({u"set"_s, u"old"_s, u"pause-at-sleep"_s, u"off"_s}).exitCode, 0);
        QVERIFY(!load().lifecycle.pauseAtSleep);
        QCOMPARE(run({u"set"_s, u"old"_s, u"pause-at-sleep"_s, u"on"_s}).exitCode, 0);
        QVERIFY(run({u"sleep-pause"_s}).out.contains(u"are paused"_s));
        QVERIFY(run({u"sleep-pause"_s, u"off"_s}).out.contains(u"are not paused"_s));
        QVERIFY(run({u"sleep-pause"_s}).out.contains(u"are not paused"_s));
        QCOMPARE(run({u"sleep-pause"_s, u"perhaps"_s}).exitCode, 2);
        QVERIFY(run({u"sleep-pause"_s, u"on"_s}).out.contains(u"are paused"_s));
        // LIFE-16: neither the VM nor an image of it goes away.
        QCOMPARE(run({u"set"_s, u"old"_s, u"protected"_s, u"on"_s}).exitCode, 0);
        const QString diskImage = VmStore::resolvePath(folderOf(u"old"_s), load().disks.at(0).file);
        QVERIFY(run({u"delete"_s, u"old"_s, u"--yes"_s}).exitCode != 0);
        QVERIFY(run({u"disk"_s, u"remove"_s, u"old"_s, disk, u"--delete-file"_s, u"--yes"_s}).exitCode != 0);
        QVERIFY(QFile::exists(diskImage) && load().disks.size() > 0);
        QCOMPARE(run({u"set"_s, u"old"_s, u"protected"_s, u"off"_s}).exitCode, 0);
        // AGT-2, AGT-6, SND-7.
        QCOMPARE(run({u"set"_s, u"old"_s, u"agent"_s, u"on"_s}).exitCode, 0);
        QCOMPARE(run({u"set"_s, u"old"_s, u"qemu-agent"_s, u"on"_s}).exitCode, 0);
        QVERIFY(VmStore::load(folderOf(u"old"_s))->agents.pci.has_value());
        QCOMPARE(run({u"set"_s, u"old"_s, u"agent"_s, u"off"_s}).exitCode, 0);
        QCOMPARE(run({u"set"_s, u"old"_s, u"qemu-agent"_s, u"maybe"_s}).exitCode, 2);
        QVERIFY(VmStore::load(folderOf(u"old"_s))->agents.qemu);
        QCOMPARE(run({u"set"_s, u"old"_s, u"qemu-agent"_s, u"off"_s}).exitCode, 0);
        QVERIFY(!VmStore::load(folderOf(u"old"_s))->agents.pci);
        // Without a sound card there is nothing to listen with.
        QVERIFY(run({u"set"_s, u"old"_s, u"microphone"_s, u"on"_s}).exitCode != 0);
        // SCR-24: only VirtIO has more than one screen.
        QCOMPARE(run({u"set"_s, u"old"_s, u"screens"_s, u"2"_s}).exitCode, 6);
        QCOMPARE(run({u"set"_s, u"old"_s, u"screens"_s, u"5"_s}).exitCode, 2);
        QCOMPARE(run({u"set"_s, u"old"_s, u"video"_s, u"virtio"_s}).exitCode, 0);
        QCOMPARE(run({u"set"_s, u"old"_s, u"screens"_s, u"2"_s}).exitCode, 0);
        QCOMPARE(load().video.screens, 2);
        QCOMPARE(run({u"set"_s, u"old"_s, u"video"_s, u"vga"_s}).exitCode, 6);
        QCOMPARE(run({u"set"_s, u"old"_s, u"screens"_s, u"1"_s}).exitCode, 0);
        QVERIFY(load().cpu.model == CpuModel::Pentium3);
        QVERIFY(load().sound.model == SoundModel::None);
        // A TPM needs the newer chipset, and floppies the older one.
        QCOMPARE(run({u"set"_s, u"old"_s, u"tpm"_s, u"on"_s}).exitCode, 6);
        while (!load().floppies.isEmpty()) {
            QCOMPARE(run({u"floppy"_s, u"remove"_s, u"old"_s, load().floppies.constLast().id}).exitCode, 0);
        }
        QCOMPARE(run({u"set"_s, u"old"_s, u"machine"_s, u"q35"_s}).exitCode, 0);
        QVERIFY(load().disks.at(0).bus == DiskBus::Sata);
        QCOMPARE(run({u"set"_s, u"old"_s, u"tpm"_s, u"on"_s}).exitCode, 0);
        // Switching it off throws its keys away, so that asks first.
        QCOMPARE(run({u"set"_s, u"old"_s, u"tpm"_s, u"off"_s}).exitCode, 2);
        QCOMPARE(run({u"set"_s, u"old"_s, u"tpm"_s, u"off"_s, u"--yes"_s}).exitCode, 0);
        QCOMPARE(run({u"delete"_s, u"old"_s, u"--yes"_s}).exitCode, 0);

        const QJsonObject shown = run({u"os"_s, u"show"_s, u"win11"_s, u"--drivers"_s, u"--json"_s}).json();
        QVERIFY(!shown.isEmpty());
        QCOMPARE(run({u"os"_s, u"show"_s, u"none-such"_s}).exitCode, 3);
    }

    // CLI-10: import, CD drives and boot order.
    void importAndCds()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const QString source = m_home.filePath(u"from elsewhere.vdi"_s);
        QCOMPARE(QProcess::execute(u"qemu-img"_s, {u"create"_s, u"-q"_s, u"-f"_s, u"vdi"_s, source, u"8M"_s}), 0);
        const Outcome imported = run({u"create"_s, u"cds"_s, u"--import"_s, source, u"--nic"_s, u"none"_s, u"--video"_s, u"virtio"_s});
        QVERIFY2(imported.exitCode == 0, qPrintable(imported.err));
        QVERIFY(QFileInfo(folderOf(u"cds/disks/disk0.qcow2"_s)).isFile());

        // WIZ-13: a CD with drivers does not put them in a system that is on the disk already.
        const QString drivers = m_home.filePath(u"virtio-win.iso"_s);
        TestSupport::writeTestFile(drivers, "iso");
        const QStringList
            installed{u"create"_s, u"old"_s, u"--import"_s, source, u"--os"_s, u"win10"_s, u"--firmware"_s, u"bios"_s, u"--drivers-iso"_s, drivers};
        const Outcome kept = run(installed);
        QVERIFY2(kept.exitCode == 0 && !kept.out.contains(u"installer"_s), qPrintable(kept.out + kept.err));
        QVERIFY(VmStore::load(folderOf(u"old"_s))->disks.constFirst().bus == DiskBus::Sata);
        QCOMPARE(run({u"delete"_s, u"old"_s, u"--yes"_s}).exitCode, 0);
        QCOMPARE(run(installed + QStringList{u"--disk-bus"_s, u"virtio-blk"_s}).exitCode, 0);
        QVERIFY(VmStore::load(folderOf(u"old"_s))->disks.constFirst().bus == DiskBus::VirtioBlk);
        QCOMPARE(run({u"delete"_s, u"old"_s, u"--yes"_s}).exitCode, 0);
        QCOMPARE(run({u"disk"_s, u"import"_s, u"cds"_s, source}).exitCode, 0);

        const QString iso = m_home.filePath(u"some.iso"_s);
        QFile file(iso);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.resize(65536));
        file.close();
        // Not an image, and not confirmed to be raw content.
        QCOMPARE(run({u"disk"_s, u"import"_s, u"cds"_s, iso}).exitCode, 2);

        QCOMPARE(run({u"cd"_s, u"add"_s, u"cds"_s}).exitCode, 0);
        QCOMPARE(run({u"cd"_s, u"insert"_s, u"cds"_s, u"cd0"_s, iso}).exitCode, 0);
        QCOMPARE(run({u"cd"_s, u"insert"_s, u"cds"_s, u"cd0"_s, m_home.filePath(u"missing.iso"_s)}).exitCode, 3);
        QCOMPARE(run({u"cd"_s, u"insert"_s, u"cds"_s, u"cd3"_s, iso}).exitCode, 3);
        const QJsonArray drives = run({u"cd"_s, u"list"_s, u"cds"_s, u"--json"_s}).json().value("cdroms"_L1).toArray();
        QCOMPARE(drives.size(), 1);
        QCOMPARE(drives.at(0).toObject().value("file"_L1).toString(), iso);

        QCOMPARE(run({u"boot-order"_s, u"cds"_s}).out.trimmed(), u"disk0 cd0"_s);
        QCOMPARE(run({u"boot-order"_s, u"cds"_s, u"cd0"_s, u"disk1"_s}).exitCode, 0);
        QCOMPARE(run({u"boot-order"_s, u"cds"_s}).out.trimmed(), u"cd0 disk1"_s);
        QCOMPARE(run({u"boot-order"_s, u"cds"_s, u"disk7"_s}).exitCode, 3);

        QCOMPARE(run({u"cd"_s, u"eject"_s, u"cds"_s, u"cd0"_s}).exitCode, 0);
        QCOMPARE(run({u"cd"_s, u"remove"_s, u"cds"_s, u"cd0"_s}).exitCode, 0);
        QCOMPARE(run({u"cd"_s, u"remove"_s, u"cds"_s, u"cd0"_s}).exitCode, 3);
        const Result<VmConfig> config = VmStore::load(folderOf(u"cds"_s));
        QVERIFY(config->video.model == VideoModel::Virtio);
        QVERIFY(config->input.tablet);
        QVERIFY(config->cdroms.isEmpty());

        // Not running: these say so.
        QCOMPARE(run({u"screenshot"_s, u"cds"_s, m_home.filePath(u"s.png"_s)}).exitCode, 4);
        QCOMPARE(run({u"send-keys"_s, u"cds"_s, u"ctrl-alt-delete"_s}).exitCode, 4);
        QCOMPARE(run({u"send-keys"_s, u"cds"_s, u"a b"_s}).exitCode, 2);
        QCOMPARE(run({u"delete"_s, u"cds"_s, u"--yes"_s}).exitCode, 0);
        QVERIFY(QFileInfo::exists(source));
        QVERIFY(!QFileInfo::exists(folderOf(u"cds"_s)));
    }

    // WIZ-4: nothing is left behind.
    void failedCreateLeavesNothing()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        QCOMPARE(run({u"create"_s, u"half"_s, u"--iso"_s, m_home.filePath(u"none.iso"_s)}).exitCode, 3);
        QVERIFY(run({u"create"_s, u"half"_s, u"--import"_s, m_home.filePath(u"none.vdi"_s)}).exitCode != 0);
        QCOMPARE(run({u"create"_s, u"half"_s, u"--import"_s, u"a"_s, u"--disk"_s, u"1G"_s}).exitCode, 2);
        QVERIFY(!QFileInfo::exists(folderOf(u"half"_s)));
    }

    void operatingSystems()
    {
        const Outcome list = run({u"os"_s, u"list"_s, u"linux"_s, u"--json"_s});
        QCOMPARE(list.exitCode, 0);
        QVERIFY(!list.json().value("systems"_L1).toArray().isEmpty());
        QCOMPARE(run({u"os"_s, u"detect"_s, m_home.filePath(u"none.iso"_s)}).exitCode, 3);
    }

    void networkCards()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        QCOMPARE(run({u"nic"_s, u"add"_s, u"t1"_s, u"--forward"_s, u"tcp:2222:22"_s, u"--forward"_s, u"udp:5353:53"_s}).exitCode, 0);
        QCOMPARE(run({u"nic"_s, u"add"_s, u"t1"_s, u"--type"_s, u"none"_s, u"--forward"_s, u"tcp:1:2"_s}).exitCode, 2);
        QCOMPARE(run({u"nic"_s, u"add"_s, u"t1"_s, u"--forward"_s, u"nonsense"_s}).exitCode, 2);
        // The same host port twice is refused by validation.
        QCOMPARE(run({u"nic"_s, u"forward"_s, u"add"_s, u"t1"_s, u"net0"_s, u"tcp:2222:80"_s}).exitCode, 6);
        QCOMPARE(run({u"nic"_s, u"forward"_s, u"add"_s, u"t1"_s, u"net0"_s, u"tcp:[::1]:8080:80"_s}).exitCode, 0);

        const QJsonArray nics = run({u"nic"_s, u"list"_s, u"t1"_s, u"--json"_s}).json().value("nics"_L1).toArray();
        QCOMPARE(nics.size(), 2);
        QCOMPARE(nics.at(0).toObject().value("forwards"_L1).toArray().size(), 1);
        QCOMPARE(nics.at(1).toObject().value("forwards"_L1).toArray().size(), 2);
        QVERIFY(nics.at(0).toObject().value("mac"_L1).toString() != nics.at(1).toObject().value("mac"_L1).toString());

        QCOMPARE(run({u"nic"_s, u"forward"_s, u"remove"_s, u"t1"_s, u"net0"_s, u"tcp:[::1]:8080:80"_s}).exitCode, 0);
        QCOMPARE(run({u"nic"_s, u"forward"_s, u"remove"_s, u"t1"_s, u"net0"_s, u"tcp:[::1]:8080:80"_s}).exitCode, 3);
        QCOMPARE(run({u"nic"_s, u"remove"_s, u"t1"_s, u"net1"_s}).exitCode, 0);
        QCOMPARE(run({u"nic"_s, u"remove"_s, u"t1"_s, u"net1"_s}).exitCode, 3);
    }

    // GEN-8.
    void showCommand()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const Outcome asJson = run({u"show-command"_s, u"t1"_s, u"--json"_s});
        QCOMPARE(asJson.exitCode, 0);
        const QJsonArray qemu = asJson.json().value("qemu"_L1).toArray();
        QVERIFY(qemu.contains(u"-nodefaults"_s));
        QVERIFY(qemu.at(0).toString().endsWith(u"qemu-system-x86_64"_s));
        QCOMPARE(asJson.json().value("helpers"_L1).toArray().size(), 2);

        const Outcome shell = run({u"show-command"_s, u"t1"_s, u"--shell"_s});
        QCOMPARE(shell.exitCode, 0);
        QCOMPARE(shell.out.count(u'\n'), 3);

        // HW-22: only for Microsoft Windows, and only when QEMU knows the name.
        const auto processor = [this](const QString &vm) {
            const QJsonArray arguments = run({u"show-command"_s, vm, u"--json"_s}).json().value("qemu"_L1).toArray();
            const auto option = std::ranges::find(arguments, QJsonValue(u"-cpu"_s));
            return option == arguments.end() ? QString() : (option + 1)->toString();
        };
        const Outcome made = run({u"create"_s, u"mbec"_s, u"--os"_s, u"win11"_s, u"--disk"_s, u"64M"_s});
        QVERIFY2(made.exitCode == 0, qPrintable(made.err));
        const Result<QemuInfo> info = QemuProbe::cached(Paths::qemuBinary());
        QVERIFY(info.has_value());
        QCOMPARE(processor(u"mbec"_s).contains(u"vmx-mbec=off"_s), info->cpuFunctions.contains(u"vmx-mbec"_s));
        QVERIFY(!processor(u"t1"_s).contains(u"mbec"_s));
        QCOMPARE(run({u"delete"_s, u"mbec"_s, u"--yes"_s}).exitCode, 0);
    }

    void status()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const Outcome outcome = run({u"status"_s, u"t1"_s, u"--json"_s});
        QVERIFY2(outcome.exitCode == 0, qPrintable(outcome.err));
        QCOMPARE(outcome.json().value("state"_L1).toString(), u"stopped"_s);
        QCOMPARE(outcome.json().value("pendingChanges"_L1).toBool(), false);
        QCOMPARE(run({u"stop"_s, u"t1"_s}).exitCode, 4);
        QCOMPARE(run({u"pause"_s, u"t1"_s}).exitCode, 4);
        QCOMPARE(run({u"console"_s, u"t1"_s}).exitCode, 4);
    }

    void configValidate()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        QCOMPARE(run({u"config"_s, u"validate"_s, folderOf(u"t1"_s)}).exitCode, 0);
        const QString damaged = m_home.filePath(u"damaged.json"_s);
        QFile file(damaged);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{\"formatVersion\": 1, \"name\": 5}");
        file.close();
        const Outcome outcome = run({u"config"_s, u"validate"_s, damaged});
        QCOMPARE(outcome.exitCode, 6);
        QVERIFY(outcome.err.contains(u"$.name"_s));
        QCOMPARE(run({u"config"_s, u"validate"_s, m_home.filePath(u"missing.json"_s)}).exitCode, 3);
    }

    // A guest that stops reading must neither freeze the console nor hide its output.
    void consoleWithABusyGuest()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        FakeSerialPort port(folderOf(u"t1"_s));
        QVERIFY2(port.listen(), "cannot create the fake serial port");
        QProcess console;
        console.setProcessEnvironment(toolEnvironment());
        console.start(QStringLiteral(PVM_CLI_BINARY), {u"console"_s, u"t1"_s});
        QVERIFY(console.waitForStarted(10000));
        QLocalSocket *guest = port.accept();
        QVERIFY(guest != nullptr);
        guest->setReadBufferSize(1);

        // Far more than the socket can hold, and the guest takes none of it.
        console.write(QByteArray(1024 * 1024, 'x'));
        QTest::qWait(300);
        guest->write("still alive");
        guest->flush();
        // Collected separately: the QTRY macros evaluate their expression more than once.
        QByteArray shown;
        connect(&console, &QProcess::readyReadStandardOutput, &console, [&console, &shown] {
            shown += console.readAllStandardOutput();
        });
        shown += console.readAllStandardOutput();
        QTRY_VERIFY_WITH_TIMEOUT(shown.contains("still alive"), 8000);

        guest->abort();
        QTRY_COMPARE_WITH_TIMEOUT(console.state(), QProcess::NotRunning, 8000);
        QCOMPARE(console.exitStatus(), QProcess::NormalExit);
    }

    // Typing at the moment the VM stops must end the console, not kill it with SIGPIPE
    // and leave the terminal in raw mode.
    void consoleWhenTheGuestStopsReading()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        FakeSerialPort port(folderOf(u"t1"_s));
        QVERIFY2(port.listen(), "cannot create the fake serial port");
        QProcess console;
        console.setProcessEnvironment(toolEnvironment());
        console.start(QStringLiteral(PVM_CLI_BINARY), {u"console"_s, u"t1"_s});
        QVERIFY(console.waitForStarted(10000));
        QLocalSocket *guest = port.accept();
        QVERIFY(guest != nullptr);

        // Only the reading side is closed, so the console finds out by writing.
        QCOMPARE(::shutdown(static_cast<int>(guest->socketDescriptor()), SHUT_RD), 0);
        console.write("x");
        QTRY_COMPARE_WITH_TIMEOUT(console.state(), QProcess::NotRunning, 8000);
        QCOMPARE(console.exitStatus(), QProcess::NormalExit);
        QCOMPARE(console.exitCode(), 0);
    }

    // CFG-4: a copied folder carries the same UUID and so the same unit name, but its
    // commands must never reach the machine that runs from the original folder.
    void copiedFolderDoesNotControlTheOriginal()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const QString original = folderOf(u"t1"_s);
        const Result<VmConfig> config = VmStore::load(original);
        QVERIFY(config.has_value());
        const QString unit = u"plasma-vm-clitest-"_s + Paths::uuidText(config->uuid) + u".service"_s;
        // A stand-in for the running machine: the same unit name, but only a sleep.
        const Result<ProcessOutput> started = runProcess(u"systemd-run"_s, {u"--user"_s, u"--quiet"_s, u"--collect"_s, u"--unit"_s, unit, u"sleep"_s, u"60"_s});
        if (!started || started->exitCode != 0) {
            QSKIP("no systemd user manager");
        }
        const auto stopUnit = qScopeGuard([&unit] {
            (void)runProcess(u"systemctl"_s, {u"--user"_s, u"stop"_s, unit});
        });
        const Result<QString> runtimeDir = Paths::runtimeDir(config->uuid);
        QVERIFY(runtimeDir.has_value());
        QVERIFY(QDir().mkpath(*runtimeDir));
        const auto removeRuntimeDir = qScopeGuard([&runtimeDir] {
            QDir(*runtimeDir).removeRecursively();
        });
        LaunchPlan plan;
        plan.vmUuid = config->uuid;
        plan.vmFolder = original;
        plan.qemuProgram = u"/usr/bin/qemu-system-x86_64"_s;
        QFile planFile(LaunchPlan::filePath(*runtimeDir));
        QVERIFY(planFile.open(QIODevice::WriteOnly));
        planFile.write(plan.toJson());
        planFile.close();

        const QString copy = m_home.filePath(u"copy-of-t1"_s);
        QVERIFY(QDir().mkpath(copy));
        QVERIFY(QFile::copy(VmStore::configPath(original), VmStore::configPath(copy)));
        QCOMPARE(run({u"register"_s, copy}).exitCode, 0);
        for (const QString &command : {u"stop"_s, u"pause"_s, u"reset"_s}) {
            const Outcome outcome = run({command, copy});
            QVERIFY2(outcome.exitCode == 4, qPrintable(command + u": "_s + QString::number(outcome.exitCode) + u' ' + outcome.err));
        }
        QCOMPARE(run({u"stop"_s, copy, u"--force"_s}).exitCode, 4);
        const Result<ProcessOutput> active = runProcess(u"systemctl"_s, {u"--user"_s, u"is-active"_s, unit});
        QVERIFY(active.has_value());
        QCOMPARE(active->standardOutput.trimmed(), QByteArray("active"));
        QCOMPARE(run({u"unregister"_s, copy}).exitCode, 0);
        QVERIFY(QDir(copy).removeRecursively());
    }

    // CFG-4.
    void copiedFolder()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const QString copy = folderOf(u"t1-copy"_s);
        QVERIFY(QDir().mkpath(copy));
        QVERIFY(QFile::copy(VmStore::configPath(folderOf(u"t1"_s)), VmStore::configPath(copy)));

        QJsonArray vms = run({u"list"_s, u"--json"_s}).json().value("vms"_L1).toArray();
        QCOMPARE(vms.size(), 2);
        QCOMPARE(vms.at(0).toObject().value("state"_L1).toString(), u"duplicate"_s);
        QCOMPARE(vms.at(1).toObject().value("state"_L1).toString(), u"duplicate"_s);
        // By name it is ambiguous; neither can be started.
        QCOMPARE(run({u"status"_s, u"t1"_s}).exitCode, 2);
        QCOMPARE(run({u"start"_s, copy}).exitCode, 5);
        QCOMPARE(run({u"start"_s, folderOf(u"t1"_s)}).exitCode, 5);

        QCOMPARE(run({u"new-identity"_s, copy}).exitCode, 4);
        VmConfig copied = VmStore::load(copy).value();
        const QUuid generation = QUuid::createUuid();
        copied.machine.generationId = generation;
        QVERIFY(VmStore::save(copy, copied).has_value());
        QCOMPARE(run({u"new-identity"_s, copy, u"--name"_s, u"t3"_s}).exitCode, 0);
        // ADV-10: Windows has to notice that it was copied.
        const std::optional<QUuid> renewed = VmStore::load(copy).value().machine.generationId;
        QVERIFY(renewed.has_value() && *renewed != generation);
        const Result<VmConfig> original = VmStore::load(folderOf(u"t1"_s));
        const Result<VmConfig> renamed = VmStore::load(copy);
        QVERIFY(original.has_value() && renamed.has_value());
        QVERIFY(original->uuid != renamed->uuid);
        QVERIFY(original->nics.at(0).mac != renamed->nics.at(0).mac);
        QCOMPARE(renamed->name, u"t3"_s);

        vms = run({u"list"_s, u"--json"_s}).json().value("vms"_L1).toArray();
        QCOMPARE(vms.at(0).toObject().value("state"_L1).toString(), u"stopped"_s);
        QCOMPARE(vms.at(1).toObject().value("state"_L1).toString(), u"stopped"_s);
    }

    void rename()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        QCOMPARE(run({u"rename"_s, u"t1"_s, u"t3"_s}).exitCode, 4);
        QCOMPARE(run({u"rename"_s, u"t1"_s, u"bad name"_s}).exitCode, 2);
        QCOMPARE(run({u"rename"_s, u"t1"_s, u"t2"_s}).exitCode, 0);
        // The folder followed the name.
        QVERIFY(!QFileInfo::exists(folderOf(u"t1"_s)));
        QCOMPARE(VmStore::load(folderOf(u"t2"_s))->name, u"t2"_s);
        // A folder that did not carry the old name keeps its own.
        QCOMPARE(run({u"rename"_s, u"t3"_s, u"t4"_s}).exitCode, 0);
        QCOMPARE(VmStore::load(folderOf(u"t1-copy"_s))->name, u"t4"_s);
    }

    // ORD-1, ORD-2, CLI-31.
    void orderOfAGroup()
    {
        for (const QString &name : {u"g1"_s, u"g2"_s, u"g3"_s}) {
            QCOMPARE(run({u"create"_s, name}).exitCode, 0);
        }
        const auto listed = [this] {
            return run({u"group"_s, u"list"_s, u"--json"_s}).json().value("groups"_L1).toArray().at(0).toObject();
        };
        QCOMPARE(run({u"group"_s, u"set"_s, u"g1"_s, u"Lab"_s}).exitCode, 0);
        QCOMPARE(run({u"group"_s, u"set"_s, u"g2"_s, u"Lab"_s}).exitCode, 0);
        QVERIFY(!listed().value("ordered"_L1).toBool());
        QVERIFY(run({u"group"_s, u"order"_s, u"Lab"_s, u"g3"_s, u"g1"_s}).exitCode != 0);
        QCOMPARE(run({u"group"_s, u"order"_s, u"Lab"_s, u"g1"_s, u"g1"_s}).exitCode, 2);
        QCOMPARE(run({u"group"_s, u"order"_s, u"lab"_s, u"g2"_s, u"g1"_s}).exitCode, 0);
        QCOMPARE(run({u"group"_s, u"wait"_s, u"g2"_s, u"agent"_s}).exitCode, 0);
        QVERIFY(run({u"group"_s, u"wait"_s, u"g2"_s, u"soon"_s}).exitCode != 0);
        QVERIFY(run({u"group"_s, u"wait"_s, u"g3"_s, u"5"_s}).exitCode != 0);
        QJsonObject lab = listed();
        QVERIFY(lab.value("ordered"_L1).toBool());
        QCOMPARE(lab.value("vms"_L1).toArray(), (QJsonArray{u"g2"_s, u"g1"_s}));
        QVERIFY(lab.value("order"_L1).toArray().at(0).toObject().value("waitForAgent"_L1).toBool());
        // GRP-1: in one file and back.
        const QString file = m_home.filePath(u"lab.pvm"_s);
        QVERIFY(run({u"group"_s, u"export"_s, u"nogroup"_s, file}).exitCode != 0);
        const Outcome exported = run({u"group"_s, u"export"_s, u"lab"_s, file});
        QVERIFY2(exported.exitCode == 0 && exported.out.contains(u"Lab is in"_s), qPrintable(exported.err));
        QVERIFY(run({u"import"_s, file, u"--show"_s}).out.contains(u"g2-2"_s));
        const Outcome imported = run({u"import"_s, file, u"Lab two"_s, u"--keep-addresses"_s});
        QVERIFY2(imported.exitCode == 0 && imported.out.contains(u"Lab two"_s), qPrintable(imported.err));
        const QJsonObject second = run({u"group"_s, u"list"_s, u"--json"_s}).json().value("groups"_L1).toArray().at(1).toObject();
        QCOMPARE(second.value("vms"_L1).toArray(), (QJsonArray{u"g2-2"_s, u"g1-2"_s}));
        for (const QString &name : {u"g1-2"_s, u"g2-2"_s}) {
            QCOMPARE(run({u"delete"_s, name, u"--yes"_s}).exitCode, 0);
        }
        // Waiting for an agent that has no channel ends before anything starts.
        const Outcome refused = run({u"group"_s, u"start"_s, u"Lab"_s});
        QVERIFY(refused.exitCode != 0);
        QVERIFY2(refused.err.contains(u"guest agent of g2"_s), qPrintable(refused.err));
        QCOMPARE(run({u"group"_s, u"order"_s, u"Lab"_s}).exitCode, 0);
        lab = listed();
        QVERIFY(!lab.value("ordered"_L1).toBool());
        QCOMPARE(lab.value("vms"_L1).toArray(), (QJsonArray{u"g1"_s, u"g2"_s}));
        for (const QString &name : {u"g1"_s, u"g2"_s, u"g3"_s}) {
            QCOMPARE(run({u"delete"_s, name, u"--yes"_s}).exitCode, 0);
        }
        QVERIFY(listed().isEmpty());
    }

    void locations()
    {
        const QString extra = m_home.filePath(u"more"_s);
        QCOMPARE(run({u"location"_s, u"add"_s, extra}).exitCode, 0);
        QCOMPARE(run({u"location"_s, u"add"_s, extra}).exitCode, 4);
        QJsonArray locations = run({u"location"_s, u"list"_s, u"--json"_s}).json().value("locations"_L1).toArray();
        QVERIFY(locations.contains(extra));
        // A missing location is reported in the list, not hidden (REG-4).
        const QJsonArray problems = run({u"list"_s, u"--json"_s}).json().value("problems"_L1).toArray();
        QCOMPARE(problems.size(), 1);
        QCOMPARE(run({u"location"_s, u"remove"_s, extra}).exitCode, 0);
        QCOMPARE(run({u"location"_s, u"remove"_s, extra}).exitCode, 3);
        QCOMPARE(run({u"register"_s, m_home.path()}).exitCode, 3);
    }

    // CLI-12, NIC-10 to NIC-13, SER-11.
    void networksAndSerialPorts()
    {
        const auto load = [this] {
            return *VmStore::load(folderOf(u"fw"_s));
        };
        const auto ids = [&load] {
            QStringList result;
            for (const NicConfig &nic : load().nics) {
                result.append(nic.id);
            }
            return result.join(u' ');
        };
        const Outcome created = run({u"create"_s, u"fw"_s, u"--location"_s, m_location, u"--bridge"_s, u"br0"_s});
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        QVERIFY(load().nics.at(0).backend == NicBackend::Bridge && load().nics.at(0).bridge == u"br0"_s);
        QCOMPARE(run({u"nic"_s, u"add"_s, u"fw"_s, u"--network"_s, u"dmz"_s, u"--host-interface"_s, u"vmhost0"_s}).exitCode, 0);
        QCOMPARE(run({u"nic"_s, u"add"_s, u"fw"_s, u"--type"_s, u"none"_s}).exitCode, 0);
        QCOMPARE(ids(), u"net0 net1 net2"_s);
        QCOMPARE(run({u"nic"_s, u"move"_s, u"fw"_s, u"net2"_s, u"1"_s}).exitCode, 0);
        QCOMPARE(ids(), u"net2 net0 net1"_s);
        QCOMPARE(Hardware::guestNicOrder(load()).join(u' '), ids());
        QCOMPARE(run({u"nic"_s, u"move"_s, u"fw"_s, u"net2"_s, u"4"_s}).exitCode, 2);
        QCOMPARE(run({u"nic"_s, u"connect"_s, u"fw"_s, u"net2"_s, u"--network"_s, u"lan"_s}).exitCode, 0);
        QVERIFY(load().nics.at(0).backend == NicBackend::Internal && load().nics.at(0).network == u"lan"_s);
        // NET-24.
        QCOMPARE(run({u"nic"_s, u"connect"_s, u"fw"_s, u"net2"_s, u"--network"_s, u"lan"_s, u"--vlan"_s, u"30"_s}).exitCode, 0);
        QCOMPARE(load().nics.at(0).port.vlan, 30);
        QVERIFY(run({u"nic"_s, u"list"_s, u"fw"_s}).out.contains(u"internal lan vlan 30"_s));
        // NET-31, NET-33, NET-34.
        const auto connected = [this](const QStringList &options) {
            const Outcome outcome = run(QStringList{u"nic"_s, u"connect"_s, u"fw"_s, u"net2"_s, u"--network"_s, u"lan"_s} + options);
            return outcome.exitCode == 0 ? outcome.out : u"exit %1"_s.arg(outcome.exitCode);
        };
        QVERIFY(connected({u"--trunk"_s, u"20-30,10"_s, u"--untagged"_s, u"5"_s}).contains(u"internal lan trunk 10,20-30 untagged 5"_s));
        QCOMPARE(connected({u"--trunk"_s, u"20-30,10"_s, u"--untagged"_s, u"25"_s}), u"exit 6"_s);
        QCOMPARE(connected({u"--trunk"_s, u"lan"_s}), u"exit 2"_s);
        QCOMPARE(connected({u"--untagged"_s, u"5"_s}), u"exit 2"_s);
        QCOMPARE(connected({u"--trunk"_s, u"10"_s, u"--vlan"_s, u"5"_s}), u"exit 2"_s);
        QVERIFY(connected({u"--mirror-vlan"_s, u"30"_s}).contains(u"internal lan mirror of vlan 30"_s));
        QVERIFY(connected({u"--mirror"_s, u"fw:net1"_s}).contains(u":net1"_s));
        QVERIFY(load().nics.at(0).port.mirror == (MirrorSource{0, load().uuid, u"net1"_s}));
        QCOMPARE(connected({u"--mirror"_s, u"fw:net0"_s}), u"exit 3"_s);
        QCOMPARE(connected({u"--mirror"_s, u"fw"_s}), u"exit 2"_s);
        QVERIFY(connected({u"--vlan"_s, u"30"_s}).contains(u"vlan 30"_s));
        const auto quality = [this](const QStringList &options) {
            return run(QStringList{u"nic"_s, u"quality"_s, u"fw"_s, u"net2"_s} + options).exitCode;
        };
        QCOMPARE(quality({u"--delay"_s, u"20"_s, u"--jitter"_s, u"5"_s, u"--loss"_s, u"1.5"_s, u"--rate"_s, u"10M"_s}), 0);
        QVERIFY(load().nics.at(0).port.toGuest == (LinkQuality{20, 5, 15, 10000}) && load().nics.at(0).port.fromGuest == load().nics.at(0).port.toGuest);
        QCOMPARE(quality({u"--direction"_s, u"from-guest"_s}), 0);
        QVERIFY(load().nics.at(0).port.toGuest.delayMs == 20 && load().nics.at(0).port.fromGuest == LinkQuality{} && load().nics.at(0).port.vlan == 30);
        for (const QStringList &wrong : {QStringList{u"--delay"_s, u"10001"_s},
                                         {u"--delay"_s, u"5"_s, u"--jitter"_s, u"6"_s},
                                         {u"--loss"_s, u"101"_s},
                                         {u"--loss"_s, u"0.55"_s},
                                         {u"--loss"_s, u"nan"_s},
                                         {u"--rate"_s, u"7K"_s},
                                         {u"--rate"_s, u"10"_s},
                                         {u"--rate"_s, u"11G"_s},
                                         {u"--rate"_s, u""_s},
                                         {u"--direction"_s, u"up"_s}}) {
            QVERIFY2(quality(wrong) == 2, qPrintable(wrong.join(u' ')));
        }
        QCOMPARE(run({u"nic"_s, u"quality"_s, u"fw"_s, u"net0"_s, u"--delay"_s, u"5"_s}).exitCode, 2);
        QCOMPARE(quality({}), 0);
        QCOMPARE(run({u"nic"_s, u"cable"_s, u"fw"_s, u"net0"_s, u"out"_s}).exitCode, 0);
        QVERIFY(!load().nics.at(1).cable);
        QCOMPARE(run({u"nic"_s, u"cable"_s, u"fw"_s, u"net0"_s, u"half"_s}).exitCode, 2);
        // Options that do not belong together.
        for (const QStringList &wrong : {QStringList{u"--type"_s, u"bridge"_s},
                                         {u"--type"_s, u"internal"_s},
                                         {u"--bridge"_s, u"br0"_s, u"--network"_s, u"lan"_s},
                                         {u"--host-interface"_s, u"vmhost0"_s},
                                         {u"--type"_s, u"passt"_s, u"--bridge"_s, u"br0"_s},
                                         {u"--network"_s, u"a b"_s},
                                         {u"--network"_s, u"lan"_s, u"--vlan"_s, u"0"_s},
                                         {u"--network"_s, u"lan"_s, u"--vlan"_s, u"4095"_s},
                                         {u"--bridge"_s, u"br0"_s, u"--vlan"_s, u"5"_s},
                                         {u"--type"_s, u"tap"_s}}) {
            QVERIFY2(run(QStringList{u"nic"_s, u"add"_s, u"fw"_s} + wrong).exitCode != 0, qPrintable(wrong.join(u' ')));
        }
        const QJsonArray nics = run({u"nic"_s, u"list"_s, u"fw"_s, u"--json"_s}).json().value("nics"_L1).toArray();
        QCOMPARE(nics.at(2).toObject().value("hostInterface"_L1).toString(), u"vmhost0"_s);
        QCOMPARE(nics.at(2).toObject().value("guestPosition"_L1).toInt(), 3);
        const QJsonArray networks = run({u"network"_s, u"list"_s, u"--json"_s}).json().value("networks"_L1).toArray();
        QCOMPARE(networks.size(), 2);
        QCOMPARE(networks.at(0).toObject().value("cards"_L1).toArray().at(0).toString(), u"fw:net1"_s);

        // NET-22, NET-25: refused before anything of the computer is touched.
        qputenv("PLASMA_VM_NMCLI", "/nonexistent/nmcli");
        qputenv("PLASMA_VM_PKEXEC", "/nonexistent/pkexec");
        QVERIFY(run({u"network"_s, u"allow-bridge"_s, u"pvmnotthere"_s}).exitCode != 0);
        QVERIFY(run({u"network"_s, u"create-interface"_s, u"lo"_s}).exitCode != 0);
        QVERIFY(run({u"network"_s, u"create-interface"_s, u"pvmnotthere"_s, u"--address"_s, u"nonsense"_s}).exitCode != 0);
        QVERIFY(run({u"network"_s, u"create-interface"_s, u"pvmnotthere"_s}).exitCode != 0);
        qunsetenv("PLASMA_VM_NMCLI");
        qunsetenv("PLASMA_VM_PKEXEC");

        QCOMPARE(run({u"serial"_s, u"connect"_s, u"fw"_s, u"serial0"_s, u"/dev/pvm-not-there"_s}).exitCode, 0);
        QVERIFY(load().serials.at(0).backend == SerialBackend::Host);
        QVERIFY(run({u"serial"_s, u"connect"_s, u"fw"_s, u"serial0"_s, u"/etc/passwd"_s}).exitCode != 0);
        const Outcome console = run({u"console"_s, u"fw"_s});
        QVERIFY2(console.exitCode != 0 && console.err.contains(u"/dev/pvm-not-there"_s), qPrintable(console.err));
        QCOMPARE(run({u"serial"_s, u"connect"_s, u"fw"_s, u"serial0"_s, u"console"_s}).exitCode, 0);
        QVERIFY(load().serials.at(0).backend == SerialBackend::Socket && load().serials.at(0).device.isEmpty());
        QCOMPARE(run({u"delete"_s, u"fw"_s, u"--yes"_s}).exitCode, 0);
    }

    // STO-4.
    // CFG-37, USB-1, USB-2, USB-6, with an invented computer (TST-31).
    void usbDevices()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const QString root = m_home.filePath(u"computer"_s);
        const TestSupport::InventedHost host(root);
        host.addUsb(u"1-2"_s, {{u"product"_s, "Stick"}, {u"serial"_s, "A1"}});
        host.addUsb(u"1-3"_s,
                    {{u"product"_s, "Keys"},
                     {u"idProduct"_s, "0002"},
                     {u"1.0/bInterfaceClass"_s, "03"},
                     {u"1.0/bInterfaceSubClass"_s, "01"},
                     {u"1.0/bInterfaceProtocol"_s, "01"}});
        qputenv("PLASMA_VM_HOST_ROOT", root.toUtf8());
        const auto forget = qScopeGuard([] {
            qunsetenv("PLASMA_VM_HOST_ROOT");
        });
        const QJsonArray devices = run({u"usb"_s, u"list"_s, u"--json"_s}).json().value("usbDevices"_L1).toArray();
        QCOMPARE(devices.size(), 2);
        // The maker can come from the hardware database of this computer.
        QVERIFY(devices.at(0).toObject().value("name"_L1).toString().endsWith(u"Stick"_s));
        Outcome outcome = run({u"usb"_s, u"add"_s, u"t2"_s, u"1234:0001"_s});
        QVERIFY2(outcome.exitCode == 0 && outcome.out.contains(u"usbdev0"_s), qPrintable(outcome.err));
        // Without a terminal the question about a keyboard needs --yes.
        QCOMPARE(run({u"usb"_s, u"add"_s, u"t2"_s, u"1-3"_s}).exitCode, 2);
        // USB-6: also for a port, when such a device is in it now.
        QCOMPARE(run({u"usb"_s, u"add"_s, u"t2"_s, u"1-3"_s, u"--port"_s}).exitCode, 2);
        QCOMPARE(run({u"usb"_s, u"add"_s, u"t2"_s, u"1-3"_s, u"--port"_s, u"--yes"_s}).exitCode, 0);
        QCOMPARE(run({u"usb"_s, u"add"_s, u"t2"_s, u"7-1"_s}).exitCode, 3);
        const QJsonArray wanted = run({u"usb"_s, u"show"_s, u"t2"_s, u"--json"_s}).json().value("usbDevices"_L1).toArray();
        QCOMPARE(wanted.size(), 2);
        QVERIFY(!wanted.at(0).toObject().value("connected"_L1).toBool());
        QCOMPARE(wanted.at(1).toObject().value("port"_L1).toString(), u"1-3"_s);
        QCOMPARE(run({u"usb"_s, u"connect"_s, u"t2"_s, u"1-2"_s}).exitCode, 4);
        QCOMPARE(run({u"usb"_s, u"disconnect"_s, u"t2"_s, u"1-2"_s}).exitCode, 4);
        QCOMPARE(run({u"usb"_s, u"remove"_s, u"t2"_s, u"usbdev0"_s}).exitCode, 0);
        QCOMPARE(run({u"usb"_s, u"remove"_s, u"t2"_s, u"usbdev1"_s}).exitCode, 0);
        QCOMPARE(run({u"usb"_s, u"remove"_s, u"t2"_s, u"usbdev1"_s}).exitCode, 3);
    }

    // PHY-1, PHY-3, PHY-7 to PHY-9, with an invented computer (TST-31).
    void physicalDisks()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const QString root = m_home.filePath(u"computer-disks"_s);
        const TestSupport::InventedHost host(root);
        host.addDisk(u"sda"_s, "8:0", u"pci/ata1"_s, 1LL << 30, "ID_SERIAL_SHORT=1\nDEVLINKS=/dev/disk/by-id/ata-Used_1\n");
        host.addDisk(u"sdb"_s, "8:16", u"pci/ata2"_s, 1LL << 30, "ID_SERIAL_SHORT=2\nDEVLINKS=/dev/disk/by-id/ata-Free_2\n");
        host.mount("8:0", "/dev/sda", "/data");
        qputenv("PLASMA_VM_HOST_ROOT", root.toUtf8());
        const auto forget = qScopeGuard([] {
            qunsetenv("PLASMA_VM_HOST_ROOT");
        });
        const QJsonArray disks = run({u"disk"_s, u"physical"_s, u"--json"_s}).json().value("physicalDisks"_L1).toArray();
        QCOMPARE(disks.size(), 2);
        QCOMPARE(disks.at(1).toObject().value("name"_L1).toString(), u"/dev/disk/by-id/ata-Free_2"_s);
        QVERIFY(!disks.at(0).toObject().value("problem"_L1).toString().isEmpty());

        QVERIFY(run({u"disk"_s, u"add"_s, u"t2"_s, u"--physical"_s, u"sda"_s, u"--yes"_s}).exitCode != 0);
        QCOMPARE(run({u"disk"_s, u"add"_s, u"t2"_s, u"--physical"_s, u"sdc"_s, u"--yes"_s}).exitCode, 3);
        // The question needs an answer.
        QCOMPARE(run({u"disk"_s, u"add"_s, u"t2"_s, u"--physical"_s, u"/dev/sdb"_s}).exitCode, 2);
        const Outcome added = run({u"disk"_s, u"add"_s, u"t2"_s, u"--physical"_s, u"ata-Free_2"_s, u"--yes"_s});
        QVERIFY2(added.exitCode == 0, qPrintable(added.err));
        const QJsonObject disk = run({u"disk"_s, u"list"_s, u"t2"_s, u"--json"_s}).json().value("disks"_L1).toArray().last().toObject();
        QCOMPARE(disk.value("file"_L1).toString(), u"/dev/disk/by-id/ata-Free_2"_s);
        QVERIFY(disk.value("physical"_L1).toBool());
        const QString id = disk.value("id"_L1).toString();

        Outcome refused = run({u"disk"_s, u"grow"_s, u"t2"_s, id, u"4G"_s});
        QVERIFY2(refused.exitCode == 4 && refused.err.contains(u"physical disk"_s), qPrintable(refused.err));
        refused = run({u"snapshot"_s, u"take"_s, u"t2"_s, u"no"_s});
        QVERIFY2(refused.exitCode != 0 && refused.err.contains(u"physical disk"_s), qPrintable(refused.err));
        QVERIFY(run({u"disk"_s, u"remove"_s, u"t2"_s, id, u"--delete-file"_s, u"--yes"_s}).exitCode != 0);
        // Another disk with the same name, and then in use: the VM does not start.
        host.addDisk(u"sdb"_s, "8:16", u"pci/ata2"_s, 2LL << 30, "ID_SERIAL_SHORT=2\nDEVLINKS=/dev/disk/by-id/ata-Free_2\n");
        refused = run({u"start"_s, u"t2"_s});
        QVERIFY2(refused.exitCode != 0 && refused.err.contains(u"another size"_s), qPrintable(refused.err));
        // PHY-7: from read-only to writable is asked too.
        QCOMPARE(run({u"disk"_s, u"set"_s, u"t2"_s, id, u"readonly"_s, u"on"_s}).exitCode, 0);
        QCOMPARE(run({u"disk"_s, u"set"_s, u"t2"_s, id, u"readonly"_s, u"off"_s}).exitCode, 2);
        QCOMPARE(run({u"disk"_s, u"set"_s, u"t2"_s, id, u"readonly"_s, u"off"_s, u"--yes"_s}).exitCode, 0);
        const Outcome removed = run({u"disk"_s, u"remove"_s, u"t2"_s, id});
        QVERIFY2(removed.exitCode == 0 && removed.out.contains(u"Nothing on the physical disk"_s), qPrintable(removed.err));
    }

    // LNG-1, LNG-2: texts follow the language of the user, what programs read does not.
    void language()
    {
        const QByteArray locale = std::setlocale(LC_MESSAGES, nullptr);
        const bool isThere = std::setlocale(LC_MESSAGES, "nl_NL.UTF-8") != nullptr;
        std::setlocale(LC_MESSAGES, locale.constData());
        if (!isThere) {
            QSKIP("this computer has no Dutch locale");
        }
        const auto dutch = [this](const QStringList &arguments) {
            QProcessEnvironment environment = toolEnvironment();
            environment.insert(u"LC_ALL"_s, u"nl_NL.UTF-8"_s);
            environment.insert(u"XDG_DATA_DIRS"_s, QStringLiteral(PVM_DATA_DIRS) + u':' + environment.value(u"XDG_DATA_DIRS"_s, u"/usr/share"_s));
            QProcess process;
            process.setProcessEnvironment(environment);
            process.start(QStringLiteral(PVM_CLI_BINARY), arguments);
            process.waitForFinished();
            return QString::fromUtf8(process.readAllStandardOutput());
        };
        QVERIFY(dutch({u"--help"_s}).contains(u"Opdrachten:"_s));
        QVERIFY(dutch({u"version"_s}).contains(u"Formaat van de configuratie"_s));
        for (const QStringList &arguments :
             {QStringList{u"version"_s, u"--json"_s}, QStringList{u"list"_s, u"--json"_s}, QStringList{u"doctor"_s, u"--json"_s}}) {
            const Outcome english = run(arguments);
            QCOMPARE(english.exitCode < 2, true);
            QCOMPARE(dutch(arguments), english.out);
        }
    }

    // CFG-36: what came with a copy is not given before the user agreed.
    void copiedVm()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const QString folder = m_home.filePath(u"to-share"_s);
        QVERIFY(QDir().mkpath(folder));
        const auto back = qScopeGuard([before = qgetenv("XDG_CONFIG_HOME")] {
            qputenv("XDG_CONFIG_HOME", before);
        });
        qputenv("XDG_CONFIG_HOME", m_home.filePath(u"config"_s).toUtf8());
        QVERIFY(Paths::configDir().startsWith(m_home.path()));
        const QString vmFolder = folderOf(u"t2"_s);
        VmConfig config = *VmStore::load(vmFolder);
        // Added with the application: that is the agreement.
        QCOMPARE(run({u"share"_s, u"add"_s, u"t2"_s, folder, u"--name"_s, u"own"_s}).exitCode, 0);
        VmConfig own = *VmStore::load(vmFolder);
        QVERIFY(LocalAccess::open(vmFolder, own).isEmpty());
        // The same settings in another folder, or something else in this one, are not.
        const qsizetype others = LocalAccess::open(m_home.path(), config).size();
        QCOMPARE(LocalAccess::open(m_home.path(), own).size(), others + 1);
        VmConfig other = own;
        other.sharedFolders[0].path = m_home.path();
        other.usbDevices.append(UsbDeviceConfig{u"usbdev0"_s, UsbMatch::Port, {}, {}, {}, u"1-2"_s, {}});
        QCOMPARE(LocalAccess::open(vmFolder, other).size(), 2);
        own.sharedFolders[0].readOnly = true;
        QCOMPARE(LocalAccess::open(vmFolder, own).size(), 1);

        QVERIFY(VmStore::save(vmFolder, other).has_value());
        const Outcome refused = run({u"start"_s, u"t2"_s});
        QCOMPARE(refused.exitCode, 2);
        // An unrelated change agrees to nothing.
        QCOMPARE(run({u"set"_s, u"t2"_s, u"description"_s, u"x"_s}).exitCode, 0);
        other = *VmStore::load(vmFolder);
        QCOMPARE(LocalAccess::open(vmFolder, other).size(), 2);
        QVERIFY(LocalAccess::agree(vmFolder, other).has_value());
        QVERIFY(LocalAccess::open(vmFolder, other).isEmpty());
        // Another VM in the same folder.
        VmConfig stranger = other;
        stranger.uuid = QUuid::createUuid();
        QCOMPARE(LocalAccess::open(vmFolder, stranger).size(), others + 2);
        LocalAccess::forget(vmFolder);
        QCOMPARE(LocalAccess::open(vmFolder, other).size(), others + 2);
        // Options for QEMU can do everything, and a serial port is a thing of this computer too.
        VmConfig options = config;
        options.extraArgs = {u"-virtfs"_s, u"local,path=/home"_s};
        options.serials = {SerialConfig{u"serial0"_s, SerialBackend::Host, true, u"/dev/ttyUSB0"_s}};
        QCOMPARE(LocalAccess::open(vmFolder, options).size(), 2);
        QVERIFY(LocalAccess::agree(vmFolder, options).has_value());
        QVERIFY(LocalAccess::open(vmFolder, options).isEmpty());
        options.extraArgs.append(u"-S"_s);
        QCOMPARE(LocalAccess::open(vmFolder, options).size(), 1);
        QVERIFY(LocalAccess::agree(vmFolder, config).has_value());
        config.revision = other.revision;
        QVERIFY(VmStore::save(vmFolder, config).has_value());
    }

    // CFG-36: files outside the folder of the VM, named by its settings or by one of its images.
    void imagesElsewhere()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const auto write = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(QByteArray(65536, 'x')) == 65536;
        };
        const auto image = [](const QStringList &arguments) {
            const Result<ProcessOutput> made = runProcess(u"qemu-img"_s, QStringList{u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s} + arguments);
            return made && made->exitCode == 0;
        };
        const auto back = qScopeGuard([before = qgetenv("XDG_CONFIG_HOME")] {
            qputenv("XDG_CONFIG_HOME", before);
        });
        qputenv("XDG_CONFIG_HOME", m_home.filePath(u"config"_s).toUtf8());
        const QString iso = m_home.filePath(u"system.iso"_s);
        const QString secret = m_home.filePath(u"secret.raw"_s);
        const QString base = m_home.filePath(u"base.qcow2"_s);
        const QString overlay = m_home.filePath(u"overlay.qcow2"_s);
        QVERIFY(write(iso) && write(secret));
        QVERIFY(image({u"-b"_s, secret, u"-F"_s, u"raw"_s, base}) && image({u"-b"_s, base, u"-F"_s, u"qcow2"_s, overlay}));

        // What the user names is agreed. What the image refers to is asked, over every step.
        const Outcome created = run({u"create"_s, u"files"_s, u"--location"_s, m_location, u"--image"_s, overlay});
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        QCOMPARE(run({u"cd"_s, u"add"_s, u"files"_s, iso}).exitCode, 0);
        const QString vmFolder = folderOf(u"files"_s);
        const VmConfig made = *VmStore::load(vmFolder);
        const QStringList references = LocalAccess::open(vmFolder, made);
        QCOMPARE(references.size(), 2);
        QVERIFY(references.at(0).contains(base) && references.at(1).contains(secret));
        const Outcome refused = run({u"start"_s, u"files"_s});
        QCOMPARE(refused.exitCode, 2);
        // What a running VM has already is not asked again.
        QVERIFY(LocalAccess::open(vmFolder, made, &made).isEmpty());
        QVERIFY(LocalAccess::agree(vmFolder, made).has_value());
        QVERIFY(LocalAccess::open(vmFolder, made).isEmpty());

        // The same VM as a copy: all four files.
        VmConfig copy = made;
        copy.uuid = QUuid::createUuid();
        QCOMPARE(LocalAccess::open(vmFolder, copy).size(), 4);

        // Another CD is agreed by putting it in, and files in the folder need nothing.
        const QString other = m_home.filePath(u"other.iso"_s);
        QVERIFY(write(other) && write(vmFolder + u"/own.iso"_s));
        QCOMPARE(run({u"cd"_s, u"insert"_s, u"files"_s, u"cd0"_s, other}).exitCode, 0);
        VmConfig present = *VmStore::load(vmFolder);
        QCOMPARE(present.cdroms.at(0).file, other);
        QVERIFY(LocalAccess::open(vmFolder, present).isEmpty());
        copy.disks.clear();
        copy.cdroms[0].file = u"own.iso"_s;
        QVERIFY(LocalAccess::open(vmFolder, copy).isEmpty());

        // A link in the folder shows where it leads, and ".." does not hide anything.
        QVERIFY(QFile::link(secret, vmFolder + u"/link.iso"_s));
        for (const QString &file : {u"link.iso"_s, u"../../secret.raw"_s}) {
            copy.cdroms[0].file = file;
            const QStringList things = LocalAccess::open(vmFolder, copy);
            QCOMPARE(things.size(), 1);
            QVERIFY2(things.at(0).contains(QFileInfo(secret).canonicalFilePath()), qPrintable(things.at(0)));
        }

        // A name in an image that is no plain path, and one in the variables of the firmware.
        copy.cdroms[0].file.clear();
        const QString strange = vmFolder + u"/strange.qcow2"_s;
        QVERIFY(image({u"-u"_s, u"-b"_s, u"nbd://localhost/x"_s, u"-F"_s, u"raw"_s, strange, u"1M"_s}));
        copy.uefi = UefiConfig{false, u"strange.qcow2"_s, DiskFormat::Qcow2};
        QStringList things = LocalAccess::open(vmFolder, copy);
        QCOMPARE(things.size(), 1);
        QVERIFY(things.at(0).contains(u"nbd://localhost/x"_s));
        // An image that cannot be examined is not passed over.
        QVERIFY(write(strange));
        QCOMPARE(LocalAccess::open(vmFolder, copy).size(), 1);
        // Characters that would make the question look different are not shown.
        copy.uefi.reset();
        copy.cdroms[0].file = u"/srv/a\u202Eb.iso"_s;
        things = LocalAccess::open(vmFolder, copy);
        QCOMPARE(things.size(), 1);
        QVERIFY(!things.at(0).contains(QChar(0x202E)));
        QCOMPARE(run({u"delete"_s, u"files"_s, u"--yes"_s}).exitCode, 0);
    }

    // CFG-37, SHR-1, SHR-7, SHR-8.
    void sharedFolders()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const QString work = m_home.filePath(u"My work"_s);
        QVERIFY(QDir().mkpath(work));
        Outcome outcome = run({u"share"_s, u"add"_s, u"t2"_s, work, u"--read-only"_s});
        QVERIFY2(outcome.exitCode == 0, qPrintable(outcome.err));
        QVERIFY2(outcome.out.contains(u"mount -t virtiofs My-work /mnt"_s) && outcome.out.contains(u"/etc/fstab"_s), qPrintable(outcome.out));
        QVERIFY(run({u"share"_s, u"add"_s, u"t2"_s, work, u"--way"_s, u"9p"_s}).out.contains(u"My-work-2"_s));
        const QJsonArray folders = run({u"share"_s, u"list"_s, u"t2"_s, u"--json"_s}).json().value("sharedFolders"_L1).toArray();
        QCOMPARE(folders.size(), 2);
        QCOMPARE(folders.at(0).toObject().value("path"_L1).toString(), work);
        QVERIFY(folders.at(0).toObject().value("readOnly"_L1).toBool());
        QCOMPARE(folders.at(1).toObject().value("way"_L1).toString(), u"9p"_s);
        QCOMPARE(run({u"share"_s, u"add"_s, u"t2"_s, work + u"/none"_s}).exitCode, 3);
        QCOMPARE(run({u"share"_s, u"add"_s, u"t2"_s, work, u"--name"_s, u"a,b"_s}).exitCode, 6);
        // Without a terminal the question about a folder that holds a lot needs --yes.
        for (const QString &much : {u"/"_s, m_location, m_home.path()}) {
            QCOMPARE(run({u"share"_s, u"add"_s, u"t2"_s, much}).exitCode, 2);
        }
        QVERIFY(run({u"share"_s, u"help"_s, u"t2"_s, u"My-work-2"_s}).out.contains(u"trans=virtio"_s));
        QCOMPARE(run({u"share"_s, u"remove"_s, u"t2"_s, u"My-work"_s}).exitCode, 0);
        QCOMPARE(run({u"share"_s, u"remove"_s, u"t2"_s, u"My-work"_s}).exitCode, 3);
        QCOMPARE(run({u"share"_s, u"remove"_s, u"t2"_s, u"My-work-2"_s}).exitCode, 0);
        QVERIFY(QFileInfo(work).isDir());
    }

    void deleteVm()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const QString folder = folderOf(u"t2"_s);
        // CLI-4: without a terminal, deletion needs --yes.
        QCOMPARE(run({u"delete"_s, u"t2"_s}).exitCode, 2);
        QVERIFY(QFileInfo::exists(VmStore::configPath(folder)));

        // A file the tool did not create keeps the folder alive.
        QFile note(QDir(folder).filePath(u"notes.txt"_s));
        QVERIFY(note.open(QIODevice::WriteOnly));
        note.close();
        const Outcome kept = run({u"delete"_s, u"t2"_s, u"--yes"_s});
        QCOMPARE(kept.exitCode, 0);
        QVERIFY(!QFileInfo::exists(VmStore::configPath(folder)));
        QVERIFY(!QFileInfo::exists(folder + u"/disks/disk0.qcow2"_s));
        QVERIFY(QFileInfo::exists(folder + u"/notes.txt"_s));

        // With --keep-disks nothing in disks/ is touched; here there are none, so the
        // folder goes away completely.
        QCOMPARE(run({u"delete"_s, u"t4"_s, u"--keep-disks"_s, u"--yes"_s}).exitCode, 0);
        QVERIFY(!QFileInfo::exists(folderOf(u"t1-copy"_s)));
        QVERIFY(run({u"list"_s, u"--json"_s}).json().value("vms"_L1).toArray().isEmpty());
    }

    // STO-11, STO-12, STO-15, CFG-43.
    /// A QEMU that is asked what it can do does not stay when this program is killed meanwhile.
    void probeEndsWithItsCaller()
    {
        const QTemporaryDir folder;
        const QString started = folder.filePath(u"pid"_s);
        const QString script = folder.filePath(u"qemu"_s);
        QFile file(script);
        QVERIFY(file.open(QIODevice::WriteOnly));
        // Never answers, and does not notice that nobody listens.
        file.write("#!/bin/sh\necho $$ > '" + started.toLocal8Bit() + ".new'\nmv '" + started.toLocal8Bit() + ".new' '" + started.toLocal8Bit()
                   + "'\nexec sleep 60\n");
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QProcessEnvironment environment = toolEnvironment();
        environment.insert(u"PLASMA_VM_QEMU"_s, script);
        QProcess process;
        process.setProcessEnvironment(environment);
        process.start(QStringLiteral(PVM_CLI_BINARY), {u"doctor"_s});
        QVERIFY(process.waitForStarted(10000));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(started), 9000);
        QFile pidFile(started);
        QVERIFY(pidFile.open(QIODevice::ReadOnly));
        const QString qemu = u"/proc/"_s + QString::fromLatin1(pidFile.readAll().trimmed());
        QVERIFY(QFileInfo::exists(qemu));
        process.kill();
        QVERIFY(process.waitForFinished(5000));
        QTRY_VERIFY(!QFileInfo::exists(qemu));
    }

    /// TPL-1 to TPL-5, TPL-8.
    void templates()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        const auto load = [this](const QString &name) {
            return VmStore::load(folderOf(name)).value_or(VmConfig());
        };
        QCOMPARE(run({u"create"_s, u"base"_s, u"--disk"_s, u"64M"_s, u"--os"_s, u"debian13"_s, u"--memory"_s, u"512M"_s}).exitCode, 0);
        QCOMPARE(run({u"template"_s, u"new"_s, u"base"_s, u"n1"_s}).exitCode, 4);
        QCOMPARE(run({u"template"_s, u"undo"_s, u"base"_s}).exitCode, 4);
        // It has room for more processors than it starts with.
        QCOMPARE(run({u"set"_s, u"base"_s, u"cores"_s, u"4"_s}).exitCode, 0);
        QCOMPARE(run({u"set"_s, u"base"_s, u"cpus-in-use"_s, u"2"_s}).exitCode, 0);
        const Outcome made = run({u"template"_s, u"make"_s, u"base"_s, u"--yes"_s});
        QVERIFY2(made.exitCode == 0, qPrintable(made.err));
        QVERIFY2(made.out.contains(u"machine-id"_s) && made.out.contains(u"SSH"_s), qPrintable(made.out));
        QVERIFY(load(u"base"_s).isTemplate);
        QCOMPARE(run({u"template"_s, u"make"_s, u"base"_s, u"--yes"_s}).exitCode, 4);
        QVERIFY(run({u"list"_s}).out.contains(u"template"_s));

        // It cannot be started or changed, but it can get another name.
        QCOMPARE(run({u"set"_s, u"base"_s, u"description"_s, u"To make others from"_s}).exitCode, 0);
        const Outcome started = run({u"start"_s, u"base"_s});
        QVERIFY(started.exitCode != 0);
        QVERIFY2(started.err.contains(u"template"_s), qPrintable(started.err));
        const VmConfig before = load(u"base"_s);
        QCOMPARE(run({u"set"_s, u"base"_s, u"memory"_s, u"1G"_s}).exitCode, 4);
        QCOMPARE(run({u"disk"_s, u"add"_s, u"base"_s, u"--create"_s, u"64M"_s}).exitCode, 4);
        QCOMPARE(run({u"disk"_s, u"grow"_s, u"base"_s, u"disk0"_s, u"128M"_s}).exitCode, 4);
        QCOMPARE(run({u"snapshot"_s, u"take"_s, u"base"_s, u"first"_s}).exitCode, 4);
        // The variables of the firmware are files, so they need to stay as well.
        const auto firmware = [this] {
            return QDir(folderOf(u"base/uefi"_s)).entryInfoList(QDir::Files);
        };
        const QFileInfoList variables = firmware();
        const bool uefi = before.uefi.has_value();
        QCOMPARE(
            run({u"set"_s, u"base"_s, uefi ? u"secure-boot"_s : u"firmware"_s, uefi ? (before.uefi->secureBoot ? u"off"_s : u"on"_s) : u"uefi"_s}).exitCode,
            4);
        QVERIFY(run({u"uefi"_s, u"reset"_s, u"base"_s, u"--yes"_s}).exitCode != 0);
        QCOMPARE(firmware(), variables);
        QCOMPARE(load(u"base"_s), before);
        QCOMPARE(QDir(folderOf(u"base/disks"_s)).entryList(QDir::Files), QStringList{u"disk0.qcow2"_s});

        // TPL-2, TPL-3.
        const Outcome first = run({u"template"_s, u"new"_s, u"base"_s, u"n1"_s, u"--cores"_s, u"3"_s, u"--memory"_s, u"768M"_s, u"--network"_s, u"lab"_s});
        QVERIFY2(first.exitCode == 0, qPrintable(first.err));
        const VmConfig one = load(u"n1"_s);
        QVERIFY(!one.isTemplate && one.uuid != before.uuid && one.nics.at(0).mac != before.nics.at(0).mac);
        QCOMPARE(one.cpu.cores, 3);
        QCOMPARE(one.cpu.atStart(), 3);
        QCOMPARE(one.memory.sizeMiB, 768);
        QCOMPARE(one.nics.at(0).network, u"lab"_s);
        QVERIFY(load(u"base"_s).isTemplate);
        QCOMPARE(run({u"template"_s, u"new"_s, u"base"_s, u"bad"_s, u"--cores"_s, u"100000"_s}).exitCode, 6);
        QVERIFY(!QFileInfo::exists(folderOf(u"bad"_s)));

        // One more linked VM adds no layer, and the template cannot go while they need it (TPL-4).
        const QStringList layers = QDir(folderOf(u"base/disks"_s)).entryList(QDir::Files);
        QCOMPARE(run({u"template"_s, u"new"_s, u"base"_s, u"n2"_s}).exitCode, 0);
        QCOMPARE(QDir(folderOf(u"base/disks"_s)).entryList(QDir::Files), layers);
        QCOMPARE(run({u"delete"_s, u"base"_s, u"--yes"_s}).exitCode, 4);
        const Outcome full = run({u"template"_s, u"new"_s, u"base"_s, u"n3"_s, u"--full"_s});
        QVERIFY2(full.exitCode == 0, qPrintable(full.err));
        const Result<ImageInfo> image = QemuImg::info(Paths::qemuImgBinary(), folderOf(u"n3/disks/disk0.qcow2"_s), u"qcow2"_s);
        QVERIFY(image && !image->hasBackingFile);

        // TPL-8.
        const QString file = m_home.filePath(u"base.pvm"_s);
        const Outcome exported = run({u"export"_s, u"base"_s, file});
        QVERIFY2(exported.exitCode == 0, qPrintable(exported.err));
        const Outcome imported = run({u"import"_s, file, u"again"_s});
        QVERIFY2(imported.exitCode == 0, qPrintable(imported.err));
        QVERIFY(load(u"again"_s).isTemplate);

        // Back, and what was made from it still works.
        QCOMPARE(run({u"template"_s, u"undo"_s, u"base"_s}).exitCode, 0);
        QVERIFY(!load(u"base"_s).isTemplate);
        QCOMPARE(run({u"set"_s, u"base"_s, u"memory"_s, u"1G"_s}).exitCode, 0);
        for (const QString &name : {u"n1"_s, u"n2"_s, u"n3"_s, u"again"_s, u"base"_s}) {
            const Outcome gone = run({u"delete"_s, name, u"--yes"_s});
            QVERIFY2(gone.exitCode == 0, qPrintable(name + gone.err));
        }
    }

    void unattendedInstallation()
    {
        if (!m_toolsPresent) {
            QSKIP("QEMU is not installed");
        }
        using namespace InventedMedia;
        const QString iso = m_home.filePath(u"windows.iso"_s);
        QFile file(iso);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(InventedMedia::iso(wim(description(image(u"Windows 11 Pro"_s, u"Windows 11 Pro"_s, 26100)))));
        file.close();
        const QStringList
            base{u"create"_s, u"win"_s, u"--iso"_s, iso, u"--os"_s, u"win11"_s, u"--firmware"_s, u"bios"_s, u"--secure-boot"_s, u"off"_s, u"--tpm"_s, u"off"_s};
        const QByteArray secret = "Invented-Password-7\n";
        const auto create = [&](const QStringList &more) {
            return run(base + more + QStringList{u"--password-stdin"_s}, secret);
        };
        QCOMPARE(create({u"--user"_s, u"tester"_s}).exitCode, 2);
        QCOMPARE(create({u"--unattended"_s, u"Windows 11 Pro"_s}).exitCode, 2);
        const Outcome other = create({u"--unattended"_s, u"Windows 11 Home"_s, u"--user"_s, u"tester"_s});
        QCOMPARE(other.exitCode, 3);
        QVERIFY2(other.err.contains(u"Windows 11 Pro"_s), qPrintable(other.err));
        QCOMPARE(create({u"--unattended"_s, u"Windows 11 Pro"_s, u"--user"_s, u"a/b"_s}).exitCode, 2);
        QCOMPARE(create({u"--unattended"_s, u"Windows 11 Pro"_s, u"--user"_s, u"tester"_s, u"--keyboard"_s, u"xx"_s}).exitCode, 2);
        QCOMPARE(create({u"--unattended"_s, u"Windows 11 Pro"_s, u"--user"_s, u"tester"_s, u"--disk-bus"_s, u"virtio-scsi"_s}).exitCode, 2);
        QVERIFY(!QFileInfo::exists(folderOf(u"win"_s)));

        const Outcome made =
            create({u"--unattended"_s, u"windows 11 pro"_s, u"--user"_s, u"tester"_s, u"--keyboard"_s, u"us(intl)"_s, u"--time-zone"_s, u"Europe/London"_s});
        QVERIFY2(made.exitCode == 0, qPrintable(made.err));
        // UNA-7, UNA-8.
        const QString disc = folderOf(u"win/unattended.iso"_s);
        QCOMPARE(QFile::permissions(disc) & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther), QFile::Permissions());
        const auto content = [](const QString &path) {
            QFile opened(path);
            return opened.open(QIODevice::ReadOnly) ? opened.readAll() : QByteArray();
        };
        const QByteArray password = secret.trimmed();
        QVERIFY(content(disc).contains(password));
        QVERIFY(!content(folderOf(u"win/vm.json"_s)).contains(password) && !content(folderOf(u"win/unattended.json"_s)).contains(password));
        QVERIFY(!made.out.contains(QString::fromLatin1(password)) && !made.err.contains(QString::fromLatin1(password)));
        Result<VmConfig> config = VmStore::load(folderOf(u"win"_s));
        QVERIFY(config.has_value());
        QCOMPARE(config->cdroms.size(), 2);
        QCOMPARE(config->cdroms.at(1).file, u"unattended.iso"_s);
        QVERIFY(!config->cdroms.at(1).bootIndex);
        QCOMPARE(config->input.keyboardLayout, u"us(intl)"_s);
        // Local time is that of this computer.
        const bool isHere = WindowsRegional::timeZoneFor(QTimeZone::systemTimeZoneId()) == u"GMT Standard Time"_s;
        QVERIFY(config->machine.clock == (isHere ? ClockBase::LocalTime : ClockBase::Utc));
        QCOMPARE(run({u"unattended"_s, u"status"_s, u"win"_s, u"--json"_s}).json().value("state"_L1).toString(), u"installing"_s);

        // A copy would have the password in it.
        QCOMPARE(run({u"clone"_s, u"win"_s, u"copy"_s}).exitCode, 4);
        QCOMPARE(run({u"export"_s, u"win"_s, m_home.filePath(u"win.pvm"_s)}).exitCode, 4);
        QCOMPARE(run({u"snapshot"_s, u"take"_s, u"win"_s, u"first"_s}).exitCode, 4);

        // UNA-10: the VM is off, so the drive goes at once.
        const Outcome ready = run({u"unattended"_s, u"ready"_s, u"win"_s});
        QVERIFY2(ready.exitCode == 0, qPrintable(ready.err));
        QVERIFY(!QFileInfo::exists(disc) && !QFileInfo::exists(folderOf(u"win/unattended.json"_s)));
        config = VmStore::load(folderOf(u"win"_s));
        QVERIFY(config.has_value());
        QCOMPARE(config->cdroms.size(), 1);
        QVERIFY(config->cdroms.constFirst().file.isEmpty());
        QCOMPARE(run({u"unattended"_s, u"status"_s, u"win"_s, u"--json"_s}).json().value("state"_L1).toString(), u"none"_s);
        QCOMPARE(run({u"unattended"_s, u"ready"_s, u"win"_s}).exitCode, 4);
        QCOMPARE(run({u"delete"_s, u"win"_s, u"--yes"_s}).exitCode, 0);

        // Nothing with the password stays behind, also when the disks are kept.
        QCOMPARE(create({u"--unattended"_s, u"Windows 11 Pro"_s, u"--user"_s, u"tester"_s}).exitCode, 0);
        QVERIFY(QFileInfo::exists(disc));
        QCOMPARE(run({u"delete"_s, u"win"_s, u"--keep-disks"_s, u"--yes"_s}).exitCode, 0);
        QVERIFY(!QFileInfo::exists(disc));
        QVERIFY(QDir(folderOf(u"win"_s)).removeRecursively());
    }

    void encryptedDisks()
    {
        const QStringList first{u"create"_s, u"safe"_s, u"--disk"_s, u"16M"_s, u"--encrypt"_s};
        // Never without a password, and never one that is too short.
        QVERIFY(run(first).exitCode != 0);
        QVERIFY(run(first + QStringList{u"--password-stdin"_s}, "short\n").exitCode != 0);
        QVERIFY(run(first + QStringList{u"--password-stdin"_s}).exitCode != 0);
        QCOMPARE(run({u"config"_s, u"show"_s, u"safe"_s}).exitCode, 3);
        const Outcome made = run(first + QStringList{u"--password-stdin"_s}, "correct horse 7\n");
        QVERIFY2(made.exitCode == 0, qPrintable(made.err));
        const Outcome listed = run({u"disk"_s, u"list"_s, u"safe"_s});
        QVERIFY2(listed.exitCode == 0 && listed.out.contains(u"encrypted"_s), qPrintable(listed.out + listed.err));
        QCOMPARE(run({u"disk"_s, u"password"_s, u"safe"_s}).exitCode, 5);
        const Outcome refused = run({u"disk"_s, u"password"_s, u"safe"_s, u"--password-stdin"_s}, "wrong wrong\nbattery staple 8\n");
        QCOMPARE(refused.exitCode, 5);
        QVERIFY2(!refused.err.contains(u"wrong wrong"_s) && !refused.out.contains(u"wrong wrong"_s), qPrintable(refused.err));
        const Outcome changed = run({u"disk"_s, u"password"_s, u"safe"_s, u"--password-stdin"_s}, "correct horse 7\nbattery staple 8\n");
        QVERIFY2(changed.exitCode == 0, qPrintable(changed.err));
        QCOMPARE(run({u"disk"_s, u"grow"_s, u"safe"_s, u"disk0"_s, u"32M"_s, u"--password-stdin"_s}, "correct horse 7\n").exitCode, 5);
        const Outcome grown = run({u"disk"_s, u"grow"_s, u"safe"_s, u"disk0"_s, u"32M"_s, u"--password-stdin"_s}, "battery staple 8\n");
        QVERIFY2(grown.exitCode == 0, qPrintable(grown.err));

        // TPL-7: what is made from an encrypted template has its password until it is changed there.
        const Outcome made2 = run({u"template"_s, u"make"_s, u"safe"_s, u"--yes"_s});
        QVERIFY2(made2.exitCode == 0 && made2.out.contains(u"password"_s), qPrintable(made2.out + made2.err));
        const Outcome fresh = run({u"template"_s, u"new"_s, u"safe"_s, u"safe2"_s, u"--password-stdin"_s}, "battery staple 8\n");
        QVERIFY2(fresh.exitCode == 0 && fresh.out.contains(u"complete copies"_s), qPrintable(fresh.out + fresh.err));
        const Outcome own = run({u"disk"_s, u"password"_s, u"safe2"_s, u"--password-stdin"_s}, "battery staple 8\nanother one 9\n");
        QVERIFY2(own.exitCode == 0, qPrintable(own.err));
        QCOMPARE(run({u"disk"_s, u"password"_s, u"safe2"_s, u"--password-stdin"_s}, "battery staple 8\nanother one 9\n").exitCode, 5);
        QCOMPARE(run({u"template"_s, u"undo"_s, u"safe"_s}).exitCode, 0);
        QCOMPARE(run({u"disk"_s, u"grow"_s, u"safe"_s, u"disk0"_s, u"48M"_s, u"--password-stdin"_s}, "battery staple 8\n").exitCode, 0);
        QCOMPARE(run({u"delete"_s, u"safe2"_s, u"--yes"_s}).exitCode, 0);
        QCOMPARE(run({u"delete"_s, u"safe"_s, u"--yes"_s}).exitCode, 0);
    }
};

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    CliTest test;
    // Some long functions only need the VM of create(), so they can run next to the others, which do need each other.
    const QStringList apart{u"hardware"_s, u"encryptedDisks"_s, u"unattendedInstallation"_s, u"templates"_s};
    const QString part = qEnvironmentVariable("PVM_TEST_PART");
    if (part.isEmpty() || argc > 1) {
        return QTest::qExec(&test, argc, argv);
    }
    const QStringList functions = part == "others"_L1 ? TestSupport::functionsOf(test, apart) : QStringList{u"create"_s, part};
    return QTest::qExec(&test, QStringList{QString::fromLocal8Bit(argv[0])} + functions);
}

#include "clitest.moc"
