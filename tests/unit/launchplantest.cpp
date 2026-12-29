// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "testsupport.h"

#include "lifecycle/autostart.h"
#include "lifecycle/lastexit.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/throwaway.h"
#include "qemu/commandline.h"
#include "qemu/qemuimg.h"
#include "util/paths.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;

class LaunchPlanTest : public QObject
{
    Q_OBJECT

private:
    static LaunchPlan samplePlan()
    {
        const VmConfig config = sampleConfig();
        const GenContext context{u"/vms/sample"_s, u"/run/user/1000/plasma-virtual-machines/x"_s};
        LaunchPlan plan;
        plan.vmUuid = config.uuid;
        plan.vmFolder = context.vmFolder;
        plan.shutdownTimeoutSec = 45;
        plan.helpers = CommandLine::helperCommands(config, context, {u"/usr/bin/passt"_s, u"/usr/bin/swtpm"_s, u"/opt/plasma-vm-launch"_s});
        plan.qemuProgram = u"/usr/bin/qemu-system-x86_64"_s;
        plan.qemuArguments = CommandLine::qemuArguments(config, context);
        return plan;
    }

    static QJsonObject sampleObject()
    {
        return QJsonDocument::fromJson(samplePlan().toJson()).object();
    }

private Q_SLOTS:
    void roundTrip()
    {
        const LaunchPlan plan = samplePlan();
        QCOMPARE(plan.helpers.size(), 1);
        const Result<LaunchPlan> parsed = LaunchPlan::fromJson(plan.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, plan);
    }

    // STO-12: the plan says that there is a password, and never which.
    void diskKey()
    {
        LaunchPlan plan = samplePlan();
        QVERIFY(!plan.toJson().contains("diskKeyFd"));
        plan.diskKeyFd = CommandLine::DiskKeyFd;
        const Result<LaunchPlan> parsed = LaunchPlan::fromJson(plan.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, plan);
        for (const int bad : {0, 2, 100000}) {
            plan.diskKeyFd = bad;
            QVERIFY2(!LaunchPlan::fromJson(plan.toJson()), qPrintable(QString::number(bad)));
        }
    }

    // SND-5.
    void streamProperties()
    {
        LaunchPlan plan = samplePlan();
        QVERIFY(!plan.toJson().contains("streamProperties"));
        plan.streamProperties = u"{\"media.name\":\"one \\\"two\\\"\"}"_s;
        const Result<LaunchPlan> parsed = LaunchPlan::fromJson(plan.toJson());
        QVERIFY(parsed.has_value());
        QCOMPARE(*parsed, plan);
    }

    // NET-11.
    void bridgePorts()
    {
        LaunchPlan plan = samplePlan();
        plan.bridgeHelper = u"/usr/libexec/qemu-bridge-helper"_s;
        plan.bridgePorts = {BridgePort{u"net0"_s, u"br0"_s, 50, 51}, BridgePort{u"net1"_s, u"br1"_s, 52, -1}};
        const Result<LaunchPlan> parsed = LaunchPlan::fromJson(plan.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, plan);
        // Numbers of files that the launcher itself uses, or that are out of range.
        for (const int number : {-1, 0, 2, 49, 201}) {
            LaunchPlan wrong = plan;
            wrong.bridgePorts[0].tapFd = number;
            QVERIFY2(!LaunchPlan::fromJson(wrong.toJson()).has_value(), qPrintable(QString::number(number)));
        }
        LaunchPlan without = plan;
        without.bridgeHelper.clear();
        QVERIFY(!LaunchPlan::fromJson(without.toJson()).has_value());
    }

    // PHY-2, PHY-5.
    void physicalDisks()
    {
        LaunchPlan plan = samplePlan();
        plan.physicalDisks = {PhysicalDiskFile{u"disk1"_s, u"/dev/disk/by-id/ata-Example_1"_s, true, {1 << 30, u"1"_s}, 120},
                              PhysicalDiskFile{u"disk2"_s, u"/dev/disk/by-id/wwn-0x5"_s, false, {1 << 30, {}}, 121}};
        const Result<LaunchPlan> parsed = LaunchPlan::fromJson(plan.toJson());
        QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error().fullText()));
        QCOMPARE(*parsed, plan);
        LaunchPlan wrong = plan;
        wrong.physicalDisks[1].fd = 120;
        QVERIFY(!LaunchPlan::fromJson(wrong.toJson()).has_value());
        for (const QString &name : {u"../sda"_s, u"/dev/sda"_s, QString()}) {
            wrong = plan;
            wrong.physicalDisks[0].device = name;
            QVERIFY2(!LaunchPlan::fromJson(wrong.toJson()).has_value(), qPrintable(name));
        }
    }

    // THR-2: what is made for a start that keeps nothing, and that only this goes away again.
    void throwaway()
    {
        const QString qemuImg = Paths::qemuImgBinary();
        if (qemuImg.isEmpty()) {
            QSKIP("qemu-img is not installed");
        }
        QTemporaryDir temp;
        const QDir folder(temp.path());
        QVERIFY(folder.mkpath(u"disks"_s) && folder.mkpath(u"tpm"_s) && folder.mkpath(u"elsewhere"_s));
        const auto write = [&folder](const QString &name, const QByteArray &content) {
            QFile file(folder.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
        };
        const auto read = [&folder](const QString &name) {
            QFile file(folder.filePath(name));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        QVERIFY(QemuImg::createQcow2(qemuImg, folder.filePath(u"disks/a.qcow2"_s), 64LL * 1024 * 1024).has_value());
        QVERIFY(write(u"disks/b.raw"_s, QByteArray(3 * 1024 * 1024, 'b')));
        QVERIFY(write(u"vars"_s, "variables") && write(u"tpm/tpm2-00.permall"_s, "secrets") && write(u"tpm/.lock"_s, ""));
        QVERIFY(write(u"elsewhere/precious"_s, "stays"));

        VmConfig config;
        DiskConfig disk;
        disk.id = u"disk0"_s;
        disk.file = u"disks/a.qcow2"_s;
        disk.format = DiskFormat::Qcow2;
        config.disks.append(disk);
        disk.id = u"disk1"_s;
        disk.file = u"disks/b.raw"_s;
        disk.format = DiskFormat::Raw;
        config.disks.append(disk);
        disk.id = u"disk2"_s;
        disk.readOnly = true;
        config.disks.append(disk);
        config.uefi.emplace();
        config.uefi->variables = u"vars"_s;
        config.tpm.enabled = true;

        // Something from elsewhere can have a link in its place. That goes, and not what it points to.
        const QString layers = CommandLine::throwawayDir(temp.path());
        QVERIFY(QFile::link(folder.filePath(u"elsewhere"_s), layers));
        const Status made = Throwaway::prepare(temp.path(), config);
        QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error().fullText()));
        QCOMPARE(read(u"elsewhere/precious"_s), QByteArray("stays"));
        QVERIFY(!QFileInfo(layers).isSymLink());
        QCOMPARE(QDir(layers).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name),
                 QStringList({u"disk0.qcow2"_s, u"disk1.qcow2"_s, u"tpm"_s, u"uefi-vars"_s}));
        QCOMPARE(QDir(layers + u"/tpm"_s).entryList(QDir::Files | QDir::Hidden), QStringList{u"tpm2-00.permall"_s});
        const Result<ImageInfo> layer = QemuImg::info(qemuImg, CommandLine::throwawayImage(temp.path(), u"disk1"_s));
        QVERIFY(layer.has_value());
        QCOMPARE(layer->virtualSizeBytes, 3LL * 1024 * 1024);
        const QFileDevice::Permissions others = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ReadOther | QFileDevice::WriteOther;
        for (const QString &name : {QString(), u"/disk0.qcow2"_s, u"/uefi-vars"_s, u"/tpm"_s, u"/tpm/tpm2-00.permall"_s}) {
            QVERIFY2(!(QFile::permissions(layers + name) & others), qPrintable(name));
        }
        QVERIFY(Throwaway::remove(temp.path()).has_value());
        QVERIFY(!QFileInfo::exists(layers));
        QVERIFY(Throwaway::remove(temp.path()).has_value());

        // One that cannot be made leaves nothing.
        config.disks[1].file = u"disks/missing.raw"_s;
        QVERIFY(!Throwaway::prepare(temp.path(), config).has_value());
        QVERIFY(!QFileInfo::exists(layers));
        QCOMPARE(read(u"vars"_s), QByteArray("variables"));
        QCOMPARE(read(u"disks/b.raw"_s), QByteArray(3 * 1024 * 1024, 'b'));
    }

    // THR-4.
    void unprotected()
    {
        VmConfig config;
        QVERIFY(Throwaway::unprotected(config).isEmpty());
        DiskConfig disk;
        disk.id = u"disk0"_s;
        disk.file = u"/dev/disk/by-id/ata-Example_1"_s;
        disk.physical.emplace();
        config.disks.append(disk);
        SharedFolderConfig folder;
        folder.path = u"/srv/example"_s;
        config.sharedFolders.append(folder);
        QCOMPARE(Throwaway::unprotected(config).size(), 2);
        config.disks[0].readOnly = true;
        config.sharedFolders[0].readOnly = true;
        QVERIFY(Throwaway::unprotected(config).isEmpty());
    }

    void fileRoundTrip()
    {
        QTemporaryDir temp;
        const LaunchPlan plan = samplePlan();
        QFile file(LaunchPlan::filePath(temp.path()));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(plan.toJson());
        file.close();
        const Result<LaunchPlan> loaded = LaunchPlan::load(temp.path());
        QVERIFY(loaded.has_value());
        QCOMPARE(*loaded, plan);
        QCOMPARE(LaunchPlan::load(temp.filePath(u"missing"_s)).error().code, ErrorCode::NotFound);
    }

    // The launcher executes what the plan says, so a damaged plan must be refused whole.
    void rejectsBadPlans_data()
    {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QJsonValue>("value");
        const auto row = [](const char *name, const QString &path, const QJsonValue &value) {
            QTest::newRow(name) << path << value;
        };
        row("other plan version", u"planVersion"_s, 2);
        row("uuid malformed", u"vmUuid"_s, u"abc"_s);
        row("folder relative", u"vmFolder"_s, u"vms/sample"_s);
        row("timeout zero", u"shutdownTimeoutSec"_s, 0);
        row("qemu relative", u"qemuProgram"_s, u"qemu-system-x86_64"_s);
        row("qemu empty", u"qemuProgram"_s, QString());
        row("argument not a string", u"qemuArguments.0"_s, 5);
        row("argument with newline", u"qemuArguments.0"_s, u"-name\n-snapshot"_s);
        row("arguments not a list", u"qemuArguments"_s, u"-name"_s);
        row("helper not an object", u"helpers.0"_s, u"passt"_s);
        row("helper program relative", u"helpers.0.program"_s, u"passt"_s);
        row("helper flag as text", u"helpers.0.daemonizes"_s, u"yes"_s);
        row("stream properties not a text", u"streamProperties"_s, 1);
        row("stream properties with newline", u"streamProperties"_s, u"{\n}"_s);
        row("unknown key", u"extra"_s, 1);
        row("unknown helper key", u"helpers.0.extra"_s, 1);
    }

    void rejectsBadPlans()
    {
        QFETCH(QString, path);
        QFETCH(QJsonValue, value);
        const Result<LaunchPlan> parsed = LaunchPlan::fromJson(toBytes(withValue(sampleObject(), path, value)));
        QVERIFY2(!parsed.has_value(), "a damaged plan was accepted");
        QCOMPARE(parsed.error().code, ErrorCode::InvalidConfig);
    }

    void rejectsNonJsonAndOversized()
    {
        QVERIFY(!LaunchPlan::fromJson("nope").has_value());
        QVERIFY(!LaunchPlan::fromJson("[]").has_value());
        QVERIFY(!LaunchPlan::fromJson(QByteArray(MaxPlanBytes + 1, ' ')).has_value());
    }

    // LIFE-6.
    void lastExitRoundTrip()
    {
        LastExit exit;
        exit.time = QDateTime(QDate(2026, 1, 31), QTime(12, 0, 5), QTimeZone::UTC);
        exit.reason = LastExit::Reason::Timeout;
        exit.serviceResult = u"success"_s;
        exit.exitCode = u"exited"_s;
        exit.exitStatus = u"0"_s;
        const Result<LastExit> parsed = LastExit::fromJson(exit.toJson());
        QVERIFY(parsed.has_value());
        QCOMPARE(*parsed, exit);
    }

    void lastExitJudgement_data()
    {
        QTest::addColumn<QString>("serviceResult");
        QTest::addColumn<int>("reason");
        QTest::addColumn<bool>("clean");
        QTest::newRow("guest powered off") << u"success"_s << static_cast<int>(LastExit::Reason::Unrequested) << true;
        QTest::newRow("stopped on request") << u"success"_s << static_cast<int>(LastExit::Reason::Requested) << true;
        QTest::newRow("timeout") << u"success"_s << static_cast<int>(LastExit::Reason::Timeout) << false;
        QTest::newRow("forced") << u"success"_s << static_cast<int>(LastExit::Reason::Forced) << false;
        QTest::newRow("crash") << u"signal"_s << static_cast<int>(LastExit::Reason::Unrequested) << false;
        QTest::newRow("error exit") << u"exit-code"_s << static_cast<int>(LastExit::Reason::Requested) << false;
    }

    void lastExitJudgement()
    {
        QFETCH(QString, serviceResult);
        QFETCH(int, reason);
        QFETCH(bool, clean);
        LastExit exit;
        exit.time = QDateTime::currentDateTimeUtc();
        exit.serviceResult = serviceResult;
        exit.reason = static_cast<LastExit::Reason>(reason);
        exit.exitCode = serviceResult == u"signal"_s ? u"killed"_s : u"exited"_s;
        exit.exitStatus = serviceResult == u"signal"_s ? u"KILL"_s : u"1"_s;
        QCOMPARE(exit.clean(), clean);
        QVERIFY(!exit.summary().isEmpty());
    }

    void lastExitRejectsDamage()
    {
        QVERIFY(!LastExit::fromJson("{}").has_value());
        QVERIFY(!LastExit::fromJson("garbage").has_value());
        QVERIFY(!LastExit::fromJson(R"({"time":"2026-01-31T12:00:05Z","reason":"invented","serviceResult":"success","exitCode":"exited","exitStatus":"0"})")
                     .has_value());
        QVERIFY(!LastExit::fromJson(R"({"time":"never","reason":"forced","serviceResult":"success","exitCode":"exited","exitStatus":"0"})").has_value());
    }

    // LIFE-15.
    void startSequence()
    {
        QList<KnownVm> vms;
        const auto add = [&vms](const QString &name, bool autostart, int order) {
            VmConfig config = TestSupport::sampleConfig();
            config.name = name;
            config.lifecycle.autostart = autostart;
            config.lifecycle.startOrder = order;
            KnownVm vm;
            vm.folder = u"/nonexistent/"_s + name;
            vm.config = config;
            vms.append(vm);
        };
        add(u"no number"_s, true, 0);
        add(u"third"_s, true, 3);
        add(u"not marked"_s, false, 1);
        add(u"first"_s, true, 1);
        add(u"no number either"_s, true, 0);
        QStringList names;
        const QList<KnownVm> sequence = Autostart::startSequence(vms);
        for (const KnownVm &vm : sequence) {
            names.append(vm.config->name);
        }
        QCOMPARE(names, (QStringList{u"first"_s, u"third"_s, u"no number"_s, u"no number either"_s}));
    }

    // LIFE-13: the unit file quotes the program path.
    void autostartUnitFile()
    {
        const QString content = Autostart::unitFileContent(u"/opt/my tools/plasma-vm"_s);
        QVERIFY(content.contains(u"ExecStart=\"/opt/my tools/plasma-vm\" autostart run\n"_s));
        QVERIFY(content.contains(u"WantedBy=default.target"_s));
        QVERIFY(content.contains(u"Type=oneshot"_s));
        QVERIFY(Autostart::unitFileContent(u"/a%h$x"_s).contains(u"ExecStart=\"/a%%h$$x\" autostart run"_s));
        QVERIFY(Autostart::unitFileContent(u"/a\"b\\c"_s).contains(u"ExecStart=\"/a\\\"b\\\\c\" autostart run"_s));
    }
};

QTEST_GUILESS_MAIN(LaunchPlanTest)

#include "launchplantest.moc"
