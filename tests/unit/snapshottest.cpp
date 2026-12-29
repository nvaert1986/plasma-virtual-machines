// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config/vmstore.h"
#include "lifecycle/userunits.h"
#include "lifecycle/vmcontrol.h"
#include "manage/vmmanager.h"
#include "qemu/qemuimg.h"
#include "snapshot/autosnapshots.h"
#include "snapshot/snapshots.h"
#include "testsupport.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;
using namespace Qt::StringLiterals;

class SnapshotTest : public QObject
{
    Q_OBJECT

private:
    static Snapshot snapshot(const QString &id, const QString &name)
    {
        Snapshot result;
        result.id = id;
        result.name = name;
        result.created = QDateTime(QDate(2026, 12, 25), QTime(10, 0), QTimeZone::UTC);
        return result;
    }

    static SnapshotIndex sampleIndex()
    {
        SnapshotIndex index;
        index.append(snapshot(u"00000001"_s, u"One"_s));
        index.append(snapshot(u"00000002"_s, u"Two"_s));
        index.append(snapshot(u"00000003"_s, u"Three"_s));
        return index;
    }

    /// Writes one byte pattern to the start of an image.
    static bool fill(const QString &image, int pattern)
    {
        const Result<ProcessOutput> output = runProcess(u"qemu-io"_s, {u"-f"_s, u"qcow2"_s, u"-c"_s, u"write -P %1 0 64k"_s.arg(pattern), image});
        return output && output->exitCode == 0;
    }

    static bool isFilled(const QString &image, int pattern)
    {
        const Result<ProcessOutput> output = runProcess(u"qemu-io"_s, {u"-f"_s, u"qcow2"_s, u"-c"_s, u"read -P %1 0 64k"_s.arg(pattern), image});
        return output && output->exitCode == 0 && !output->standardOutput.contains("failed");
    }

    /// A VM folder with a disk, a TPM and UEFI variables in a raw file.
    static KnownVm makeVm(const QString &folder)
    {
        KnownVm vm;
        vm.folder = folder;
        VmConfig config = sampleConfig();
        config.uuid = QUuid::createUuid();
        config.machine.firmware = Firmware::Uefi;
        config.uefi = UefiConfig{false, u"uefi-vars.fd"_s, DiskFormat::Raw};
        config.tpm.enabled = true;
        writeTestFile(folder + u"/tpm/state"_s, "tpm one");
        writeTestFile(folder + u"/uefi-vars.fd"_s, "variables one");
        QDir().mkpath(folder + u"/disks"_s);
        (void)QemuImg::createQcow2(Paths::qemuImgBinary(), folder + u"/disks/disk0.qcow2"_s, 1024 * 1024);
        (void)VmStore::create(folder, config);
        vm.config = config;
        return vm;
    }

    static QByteArray read(const QString &path)
    {
        return readFileLimited(path, 4096).value_or(QByteArray());
    }

private Q_SLOTS:
    void initTestCase()
    {
        qputenv("PLASMA_VM_UNIT_PREFIX", "plasma-vm-snapshottest-");
    }

    // SNAP-9.
    void tree()
    {
        SnapshotIndex index = sampleIndex();
        QCOMPARE(index.current, u"00000003"_s);
        QCOMPARE(index.find(u"00000003"_s)->parent, u"00000002"_s);
        index.current = u"00000001"_s;
        index.append(snapshot(u"00000004"_s, u"Branch"_s));
        QCOMPARE(index.find(u"00000004"_s)->parent, u"00000001"_s);
        index.remove(u"00000001"_s);
        QVERIFY(index.find(u"00000002"_s)->parent.isEmpty() && index.find(u"00000004"_s)->parent.isEmpty());
        index.remove(u"00000004"_s);
        QVERIFY(index.current.isEmpty());
        QCOMPARE(*SnapshotIndex::fromJson(index.toJson()), index);

        QCOMPARE(index.lookUp(u"two"_s)->id, u"00000002"_s);
        QCOMPARE(index.lookUp(u"00000003"_s)->name, u"Three"_s);
        QVERIFY(!index.lookUp(u"Four"_s).has_value());
        QVERIFY(!index.checkName(u"TWO"_s).has_value());
        QVERIFY(index.checkName(u"TWO"_s, u"00000002"_s).has_value());
        QVERIFY(!index.checkName(u" x"_s).has_value() && !index.checkName({}).has_value() && !index.checkName(u"a\nb"_s).has_value());
        QVERIFY(!index.checkName(QString(101, u'a')).has_value());
        QCOMPARE(index.newId().size(), 8);
    }

    // SNAP-11.
    void untrustedIndex()
    {
        const QJsonObject good = QJsonDocument::fromJson(sampleIndex().toJson()).object();
        QVERIFY(SnapshotIndex::fromJson(toBytes(good)).has_value());
        const QList<std::pair<QString, QJsonValue>> damage{
            {u"formatVersion"_s, 2},
            {u"current"_s, u"00000009"_s},
            {u"snapshots.0.id"_s, u"../../x"_s},
            {u"snapshots.0.id"_s, u"00000002"_s},
            {u"snapshots.0.id"_s, u"00000001\n"_s},
            {u"snapshots.0.name"_s, QString()},
            {u"snapshots.0.name"_s, 5},
            {u"snapshots.0.created"_s, u"yesterday"_s},
            {u"snapshots.0.parent"_s, u"00000003"_s},
            {u"snapshots.0.parent"_s, u"00000001"_s},
            {u"snapshots.1.parent"_s, u"0000000a"_s},
            {u"snapshots.0.description"_s, QString(5000, u'a')},
            {u"snapshots.0.unknown"_s, true},
        };
        for (const auto &[path, value] : damage) {
            QVERIFY2(!SnapshotIndex::fromJson(toBytes(withValue(good, path, value))).has_value(), qPrintable(path));
        }
        QVERIFY(!SnapshotIndex::fromJson({}).has_value());
    }

    // SNAP-1, SNAP-6, SNAP-9, for a VM that is off.
    void takeAndRestore()
    {
        if (QStandardPaths::findExecutable(u"qemu-io"_s).isEmpty()) {
            QSKIP("qemu-io is missing");
        }
        QTemporaryDir temp;
        KnownVm vm = makeVm(temp.filePath(u"vm"_s));
        const QString image = vm.folder + u"/disks/disk0.qcow2"_s;
        const QUuid generation = QUuid::createUuid();
        vm.config->machine.generationId = generation;
        QVERIFY(VmStore::save(vm.folder, *vm.config).has_value());
        vm.config = *VmStore::load(vm.folder);
        QVERIFY(fill(image, 1));
        const Snapshots::Ability ability = Snapshots::ability(vm);
        QVERIFY(ability.obstacle.isEmpty() && !ability.stateObstacle.isEmpty() && !ability.active);
        const Result<Snapshots::Outcome> first = Snapshots::take(vm, {u"First"_s, u"Two\nlines"_s, false});
        QVERIFY2(first.has_value(), qPrintable(first ? QString() : first.error().fullText()));
        QVERIFY(!Snapshots::take(vm, {u"first"_s, {}, false}).has_value());
        QVERIFY(!Snapshots::take(vm, {u"Live"_s, {}, true}).has_value());

        // What changes afterwards.
        QVERIFY(fill(image, 2));
        writeTestFile(vm.folder + u"/tpm/state"_s, "tpm two");
        writeTestFile(vm.folder + u"/tpm/more"_s, "new");
        writeTestFile(vm.folder + u"/uefi-vars.fd"_s, "variables two");
        vm.config->memory.sizeMiB = 4096;
        vm.config->name = u"renamed"_s;
        vm.config->lifecycle.autostart = true;
        vm.config->hostShare.limitPercent = 50;
        QVERIFY(VmStore::save(vm.folder, *vm.config).has_value());
        const Result<Snapshots::Outcome> second = Snapshots::take(vm, {u"Second"_s, {}, false});
        QVERIFY(second.has_value());
        QCOMPARE(second->snapshot.parent, first->snapshot.id);

        const Result<Snapshots::Outcome> restored = Snapshots::restore(vm, {vm}, first->snapshot.id, {});
        QVERIFY2(restored.has_value(), qPrintable(restored ? QString() : restored.error().fullText()));
        QVERIFY(isFilled(image, 1));
        QCOMPARE(read(vm.folder + u"/tpm/state"_s), "tpm one");
        QVERIFY(!QFile::exists(vm.folder + u"/tpm/more"_s));
        QCOMPARE(read(vm.folder + u"/uefi-vars.fd"_s), "variables one");
        const Result<VmConfig> now = VmStore::load(vm.folder);
        QVERIFY(now.has_value());
        QCOMPARE(now->memory.sizeMiB, 2048);
        QCOMPARE(now->name, u"renamed"_s);
        QVERIFY(now->lifecycle.autostart);
        QVERIFY(now->revision > vm.config->revision);
        // ADV-10. What this computer gives is not part of a snapshot.
        QVERIFY(now->machine.generationId && *now->machine.generationId != generation);
        QCOMPARE(now->hostShare.limitPercent, 50);
        QCOMPARE(Snapshots::list(vm.folder)->current, first->snapshot.id);

        // SNAP-10.
        QVERIFY(!Snapshots::checkUnused(vm.folder, image).has_value());
        QVERIFY(Snapshots::checkUnused(vm.folder, vm.folder + u"/disks/other.qcow2"_s).has_value());

        vm.config = *now;
        QVERIFY(Snapshots::edit(vm.folder, first->snapshot.id, u"Start"_s, u"changed"_s).has_value());
        QVERIFY(!Snapshots::edit(vm.folder, first->snapshot.id, u"second"_s, {}).has_value());
        const Result<Snapshots::Outcome> removed = Snapshots::remove(vm, first->snapshot.id);
        QVERIFY(removed.has_value() && removed->notes.isEmpty());
        QVERIFY(isFilled(image, 1));
        QVERIFY(!QFile::exists(vm.folder + u"/snapshots/"_s + first->snapshot.id));
        QVERIFY(Snapshots::restore(vm, {vm}, second->snapshot.id, {}).has_value());
        QVERIFY(isFilled(image, 2));
        QCOMPARE(read(vm.folder + u"/tpm/more"_s), "new");
        QVERIFY(Snapshots::remove(vm, second->snapshot.id).has_value());
        QVERIFY(Snapshots::checkUnused(vm.folder, image).has_value());
    }

    // SNAP-8 to SNAP-11: what a review found. Each of these lost data or blocked a VM.
    void dangers()
    {
        if (QStandardPaths::findExecutable(u"qemu-io"_s).isEmpty()) {
            QSKIP("qemu-io is missing");
        }
        QTemporaryDir temp;
        KnownVm vm = makeVm(temp.filePath(u"vm"_s));
        const QString image = vm.folder + u"/disks/disk0.qcow2"_s;
        QVERIFY(!Snapshots::take(vm, {u"Escape"_s, u"a\x1b[0m"_s, false}).has_value());
        QVERIFY(!Snapshots::take(vm, {u"Lines"_s, QString(SnapshotIndex::MaxDescriptionLength + 1, u'\n'), false}).has_value());
        QVERIFY(Snapshots::list(vm.folder).has_value());
        QVERIFY(fill(image, 1));
        const Result<Snapshots::Outcome> taken = Snapshots::take(vm, {u"Good"_s, {}, false});
        QVERIFY2(taken.has_value(), qPrintable(taken ? QString() : taken.error().fullText()));
        QVERIFY(fill(image, 2));

        // The image belongs to another VM now, also when that one reaches it through a link.
        KnownVm other;
        other.folder = temp.filePath(u"other"_s);
        other.config = vm.config;
        other.config->uuid = QUuid::createUuid();
        QVERIFY(QDir().mkpath(other.folder));
        QVERIFY(QFile::link(image, other.folder + u"/link.qcow2"_s));
        other.config->disks[0].file = u"link.qcow2"_s;
        const Result<Snapshots::Outcome> taboo = Snapshots::restore(vm, {vm, other}, taken->snapshot.id, {});
        QVERIFY(!taboo.has_value());
        QVERIFY(isFilled(image, 2));

        // Without the copy of the TPM nothing is touched.
        const QString copy = vm.folder + u"/snapshots/"_s + taken->snapshot.id + u"/tpm"_s;
        QVERIFY(QFile::rename(copy, copy + u".away"_s));
        QVERIFY(!Snapshots::restore(vm, {vm}, taken->snapshot.id, {}).has_value());
        QVERIFY(isFilled(image, 2));
        QCOMPARE(read(vm.folder + u"/tpm/state"_s), "tpm one");
        QVERIFY(QFile::rename(copy + u".away"_s, copy));

        // Interrupted halfway: only another attempt helps.
        writeTestFile(vm.folder + u"/snapshots/unfinished"_s, taken->snapshot.id.toUtf8());
        QVERIFY(!Snapshots::checkFinished(vm.folder).has_value());
        QVERIFY(!Snapshots::take(vm, {u"More"_s, {}, false}).has_value());
        QVERIFY(!Snapshots::remove(vm, taken->snapshot.id).has_value());
        QVERIFY(!VmControl::start(vm, {vm}).has_value());
        QVERIFY(Snapshots::restore(vm, {vm}, taken->snapshot.id, {}).has_value());
        QVERIFY(Snapshots::checkFinished(vm.folder).has_value());
        QVERIFY(isFilled(image, 1));
        QVERIFY(!QFileInfo::exists(vm.folder + u"/tpm.old"_s) && !QFileInfo::exists(vm.folder + u"/tpm.new"_s));

        // An image that is in use fails before anything changed, and the VM stays usable.
        QProcess user;
        user.start(u"qemu-io"_s, {u"-f"_s, u"qcow2"_s, image});
        QVERIFY(user.waitForStarted());
        user.write("read 0 512\n");
        QVERIFY(user.waitForReadyRead());
        QVERIFY(!Snapshots::restore(vm, {vm}, taken->snapshot.id, {}).has_value());
        QVERIFY(Snapshots::checkFinished(vm.folder).has_value());
        user.closeWriteChannel();
        QVERIFY(user.waitForFinished());

        // The folder of a stranger must not lead to other files.
        writeTestFile(temp.filePath(u"mine/precious"_s), "x");
        QVERIFY(QFile::link(temp.filePath(u"mine"_s), temp.filePath(u"trap"_s)));
        removeFolder(temp.filePath(u"trap"_s));
        QVERIFY(!QFileInfo::exists(temp.filePath(u"trap"_s)) && QFileInfo::exists(temp.filePath(u"mine/precious"_s)));
        const QString store = vm.folder + u"/uefi-vars.fd"_s;
        QVERIFY(QFile::rename(store, store + u".away"_s));
        QVERIFY(QFile::link(temp.filePath(u"mine/precious"_s), store));
        QVERIFY(!Snapshots::restore(vm, {vm}, taken->snapshot.id, {}).has_value());
        QCOMPARE(read(temp.filePath(u"mine/precious"_s)), "x");
        QVERIFY(QFile::remove(store) && QFile::rename(store + u".away"_s, store));
        VmConfig outside = *vm.config;
        outside.uefi->variables = temp.filePath(u"mine/precious"_s);
        QVERIFY(writeFileAtomic(VmStore::configPath(vm.folder + u"/snapshots/"_s + taken->snapshot.id), outside.toJson()).has_value());
        QVERIFY(!Snapshots::restore(vm, {vm}, taken->snapshot.id, {}).has_value());
        QCOMPARE(read(temp.filePath(u"mine/precious"_s)), "x");
    }

    // SNAP-10: the file with the variables holds the snapshot, so it cannot be replaced.
    void variablesInAnImage()
    {
        QTemporaryDir temp;
        KnownVm vm = makeVm(temp.filePath(u"vm"_s));
        const QString store = vm.folder + u"/uefi/variables.fd"_s;
        QVERIFY(QDir().mkpath(QFileInfo(store).path()));
        QVERIFY(QemuImg::createQcow2(Paths::qemuImgBinary(), store, 1024 * 1024).has_value());
        vm.config->uefi = UefiConfig{false, u"uefi/variables.fd"_s, DiskFormat::Qcow2, 1024 * 1024};
        const Status saved = VmStore::save(vm.folder, *vm.config);
        QVERIFY2(saved.has_value(), qPrintable(saved ? QString() : saved.error().fullText()));
        const Result<Snapshots::Outcome> taken = Snapshots::take(vm, {u"First"_s, {}, false});
        QVERIFY2(taken.has_value(), qPrintable(taken ? QString() : taken.error().fullText()));
        const Result<QString> reset = VmManager::resetUefi(vm);
        QVERIFY(!reset.has_value());
        QVERIFY2(reset.error().fullText().contains(store), qPrintable(reset.error().fullText()));
        VmConfig next = *vm.config;
        QVERIFY(!VmManager::setFirmware(next, vm.folder, Firmware::Uefi, true).has_value());
        QVERIFY(QFile::exists(store) && !QFile::exists(store + u".1.bak"_s));
    }

    // SNAP-4, SNAP-8: a failure leaves everything as it was.
    void failures()
    {
        if (QStandardPaths::findExecutable(u"qemu-io"_s).isEmpty()) {
            QSKIP("qemu-io is missing");
        }
        QTemporaryDir temp;
        KnownVm vm = makeVm(temp.filePath(u"vm"_s));
        const QString image = vm.folder + u"/disks/disk0.qcow2"_s;
        DiskConfig other = vm.config->disks.constFirst();
        other.id = u"disk1"_s;
        other.file = u"disks/disk1.qcow2"_s;
        other.bootIndex.reset();
        other.bus = DiskBus::Sata;
        other.pci = {};
        vm.config->disks.append(other);
        QVERIFY(VmStore::save(vm.folder, *vm.config).has_value());

        // Nothing can be written next to the VM.
        QVERIFY(QemuImg::createQcow2(Paths::qemuImgBinary(), vm.folder + u"/disks/disk1.qcow2"_s, 1024 * 1024).has_value());
        writeTestFile(vm.folder + u"/snapshots/x"_s, {});
        QVERIFY(QFile::setPermissions(vm.folder + u"/snapshots"_s, QFile::ReadOwner | QFile::ExeOwner));
        QVERIFY(!Snapshots::take(vm, {u"Unwritable"_s, {}, false}).has_value());
        QVERIFY(QFile::setPermissions(vm.folder + u"/snapshots"_s, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::remove(vm.folder + u"/disks/disk1.qcow2"_s));

        // The second image does not exist: the snapshot in the first one is taken back.
        QVERIFY(!Snapshots::take(vm, {u"Broken"_s, {}, false}).has_value());
        QVERIFY(Snapshots::list(vm.folder)->snapshots.isEmpty());
        QCOMPARE(QDir(vm.folder + u"/snapshots"_s).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 0);
        const Result<ProcessOutput> tags = runProcess(Paths::qemuImgBinary(), {u"snapshot"_s, u"-l"_s, image});
        QVERIFY(tags && !tags->standardOutput.contains("pvm-"));

        const QString second = vm.folder + u"/disks/disk1.qcow2"_s;
        QVERIFY(QemuImg::createQcow2(Paths::qemuImgBinary(), second, 1024 * 1024).has_value());
        QVERIFY(fill(image, 1));
        const Result<Snapshots::Outcome> taken = Snapshots::take(vm, {u"Good"_s, {}, false});
        QVERIFY(taken.has_value());
        QVERIFY(fill(image, 2));
        QVERIFY(QFile::rename(second, second + u".away"_s));
        const Result<Snapshots::Outcome> refused = Snapshots::restore(vm, {vm}, taken->snapshot.id, {});
        QVERIFY(!refused.has_value());
        QVERIFY(refused.error().fullText().contains(second));
        QVERIFY(isFilled(image, 2));

        vm.config->disks[1].format = DiskFormat::Raw;
        QVERIFY(Snapshots::ability(vm).obstacle.contains(u"disk1"_s));
        VmConfig saved = VmStore::load(vm.folder).value();
        saved.disks[1].format = DiskFormat::Raw;
        QVERIFY(VmStore::save(vm.folder, saved).has_value());
        QVERIFY(!Snapshots::take(vm, {u"Raw"_s, {}, false}).has_value());
    }

    // ASN-1, ASN-3: the first moment of a new hour, day or week.
    void automaticDue()
    {
        const auto at = [](int month, int day, int hour, int minute) {
            return QDateTime(QDate(2026, month, day), QTime(hour, minute));
        };
        const QDateTime monday = at(12, 28, 9, 59);
        for (const SnapshotSchedule schedule : {SnapshotSchedule::Off, SnapshotSchedule::Start}) {
            QVERIFY(!AutoSnapshots::isDue(schedule, {}, monday));
        }
        for (const SnapshotSchedule schedule : {SnapshotSchedule::Hour, SnapshotSchedule::Day, SnapshotSchedule::Week}) {
            QVERIFY(AutoSnapshots::isDue(schedule, {}, monday));
            QVERIFY(!AutoSnapshots::isDue(schedule, monday, monday));
            // The computer was off for weeks: one, and not one for each missed moment.
            QVERIFY(AutoSnapshots::isDue(schedule, at(11, 2, 9, 0), monday));
            // The clock was wrong for a while.
            QVERIFY(AutoSnapshots::isDue(schedule, QDateTime(QDate(2030, 1, 1), QTime(0, 0)), monday));
        }
        QVERIFY(AutoSnapshots::isDue(SnapshotSchedule::Hour, monday, at(12, 28, 10, 0)));
        QVERIFY(!AutoSnapshots::isDue(SnapshotSchedule::Day, monday, at(12, 28, 23, 59)));
        QVERIFY(AutoSnapshots::isDue(SnapshotSchedule::Day, monday, at(12, 29, 0, 0)));
        QVERIFY(!AutoSnapshots::isDue(SnapshotSchedule::Week, monday, QDateTime(QDate(2027, 1, 3), QTime(23, 0))));
        QVERIFY(AutoSnapshots::isDue(SnapshotSchedule::Week, monday, QDateTime(QDate(2027, 1, 4), QTime(0, 5))));
        QVERIFY(AutoSnapshots::isTooFull(9, 100));
        QVERIFY(!AutoSnapshots::isTooFull(10, 100));
    }

    // ASN-2: nothing of the user goes, whatever the number is.
    void automaticSurplus()
    {
        SnapshotIndex index;
        const auto add = [&index](int number, bool automatic) {
            Snapshot one = snapshot(u"%1"_s.arg(number, 8, 16, u'0'), u"Number %1"_s.arg(number));
            one.automatic = automatic;
            index.append(one);
            return one.id;
        };
        QVERIFY(AutoSnapshots::surplus(index, 1).isEmpty());
        const QString first = add(1, true);
        const QString second = add(2, true);
        const QString third = add(3, true);
        const QString fourth = add(4, true);
        QCOMPARE(AutoSnapshots::surplus(index, 4), QStringList());
        QCOMPARE(AutoSnapshots::surplus(index, 2), QStringList({first, second}));
        QCOMPARE(AutoSnapshots::surplus(index, 1), QStringList({first, second, third}));
        // Also with a number that no file can have.
        QCOMPARE(AutoSnapshots::surplus(index, 0), QStringList({first, second, third}));
        QCOMPARE(AutoSnapshots::surplus(index, -5), QStringList({first, second, third}));

        // One of the user follows on the fourth.
        const QString own = add(5, false);
        QCOMPARE(AutoSnapshots::surplus(index, 1), QStringList({first, second}));
        const QString sixth = add(6, true);
        const QString seventh = add(7, true);
        QCOMPARE(AutoSnapshots::surplus(index, 1), QStringList({first, second, third, sixth}));
        // The user went back to the second and goes on from there: the row splits.
        index.current = second;
        const QString eighth = add(8, true);
        QCOMPARE(AutoSnapshots::surplus(index, 1), QStringList({first, third, sixth, seventh}));
        // The present state comes from an old one.
        index.current = first;
        QCOMPARE(AutoSnapshots::surplus(index, 1), QStringList({third, sixth, seventh}));
        QVERIFY(index.find(own) != nullptr && index.find(eighth) != nullptr && index.find(fourth) != nullptr);

        // The mark is in the file only for those that have it, so older files stay as they are.
        const Result<SnapshotIndex> read = SnapshotIndex::fromJson(index.toJson());
        QVERIFY(read.has_value());
        QCOMPARE(*read, index);
        QCOMPARE(index.toJson().count("\"automatic\""), 7);
        QVERIFY(!sampleIndex().toJson().contains("automatic"));
    }

    // ASN-1, ASN-2 with real images.
    void automaticOfAVm()
    {
        QTemporaryDir dir;
        KnownVm vm = makeVm(dir.filePath(u"vm"_s));
        QVERIFY(vm.config.has_value());
        vm.config->lifecycle.autoSnapshots = {SnapshotSchedule::Day, 2};
        QVERIFY(VmStore::save(vm.folder, *vm.config).has_value());
        const QString image = VmStore::resolvePath(vm.folder, vm.config->disks.constFirst().file);
        const auto automatic = [&vm] {
            QStringList names;
            for (const Snapshot &one : Snapshots::list(vm.folder)->snapshots) {
                names.append((one.automatic ? u"auto:"_s : u"own:"_s) + one.id);
            }
            return names;
        };
        if (AutoSnapshots::isTooFull(QStorageInfo(dir.path()).bytesAvailable(), QStorageInfo(dir.path()).bytesTotal())) {
            QSKIP("The drive for temporary files is nearly full.");
        }
        Result<bool> made = AutoSnapshots::make(vm);
        QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error().fullText()));
        QVERIFY(*made);
        QCOMPARE(automatic().size(), 1);
        // Off and unchanged: nothing, so that a week without use does not push out the useful ones.
        made = AutoSnapshots::make(vm);
        QVERIFY(made.has_value() && !*made);
        QCOMPARE(automatic().size(), 1);

        const QString first = automatic().constFirst();
        for (int i = 0; i < 3; ++i) {
            QVERIFY(fill(image, 40 + i));
            made = AutoSnapshots::make(vm);
            QVERIFY2(made.has_value() && *made, qPrintable(made ? QString() : made.error().fullText()));
        }
        QCOMPARE(automatic().size(), 2);
        QVERIFY(!automatic().contains(first));

        // One with a name of the user stays from then on, and does not count.
        const Snapshot kept = Snapshots::list(vm.folder)->snapshots.constFirst();
        QVERIFY(Snapshots::edit(vm.folder, kept.id, u"Before the experiment"_s, kept.description).has_value());
        for (int i = 0; i < 4; ++i) {
            QVERIFY(fill(image, 50 + i));
            QVERIFY(AutoSnapshots::make(vm).value_or(false));
        }
        QVERIFY(automatic().contains(u"own:"_s + kept.id));
        QCOMPARE(automatic().filter(u"auto:"_s).size(), 2);
        QVERIFY(isFilled(image, 53));
        QVERIFY(Snapshots::restore(vm, {vm}, kept.id, {}).has_value());
        QVERIFY(isFilled(image, 41));
    }

    // ASN-3, ASN-4.
    void automaticTimer()
    {
        QTemporaryDir dir;
        const QString told = dir.filePath(u"told"_s);
        qputenv("PLASMA_VM_NOTICE_FILE", told.toUtf8());
        const auto clean = qScopeGuard([] {
            qunsetenv("PLASMA_VM_NOTICE_FILE");
        });
        KnownVm vm = makeVm(dir.filePath(u"vm"_s));
        const QString timer = UserUnits::filePath(AutoSnapshots::timerName());
        const QString service = UserUnits::filePath(AutoSnapshots::serviceName());
        QVERIFY(AutoSnapshots::fitTimer({vm}).has_value());
        QVERIFY(!QFile::exists(timer));
        vm.config->lifecycle.autoSnapshots = {SnapshotSchedule::Start, 2};
        QVERIFY(AutoSnapshots::fitTimer({vm}).has_value());
        QVERIFY(!QFile::exists(timer));
        vm.config->lifecycle.autoSnapshots = {SnapshotSchedule::Week, 2};
        QVERIFY(VmStore::save(vm.folder, *vm.config).has_value());
        const Status fitted = AutoSnapshots::fitTimer({vm});
        QVERIFY2(fitted.has_value(), qPrintable(fitted ? QString() : fitted.error().fullText()));
        QVERIFY(QFile::exists(timer) && QFile::exists(service));
        QVERIFY(AutoSnapshots::timerContent().contains(u"Persistent=true"_s));
        QVERIFY(AutoSnapshots::serviceContent(u"/opt/my tools/plasma-vm"_s).contains(u"ExecStart=\"/opt/my tools/plasma-vm\" internal snapshots-due\n"_s));

        // A VM on a drive that is not there now may need it.
        KnownVm away;
        away.folder = u"/nonexistent/vm"_s;
        QVERIFY(AutoSnapshots::fitTimer({away}).has_value());
        QVERIFY(QFile::exists(timer));

        const QDateTime now = QDateTime::currentDateTime();
        AutoSnapshots::runDue({vm, away}, now);
        QCOMPARE(Snapshots::list(vm.folder)->snapshots.size(), 1);
        AutoSnapshots::runDue({vm}, now.addSecs(60));
        QCOMPARE(Snapshots::list(vm.folder)->snapshots.size(), 1);
        QVERIFY(!QFile::exists(told));

        // What does not work is told once.
        writeTestFile(Snapshots::indexPath(vm.folder), "{");
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"."_s));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"."_s));
        AutoSnapshots::runDue({vm}, now.addDays(8));
        AutoSnapshots::runDue({vm}, now.addDays(16));
        QFile notices(told);
        QVERIFY(notices.open(QIODevice::ReadOnly));
        const QByteArray text = notices.readAll();
        QCOMPARE(text.count('\n'), 1);
        QVERIFY2(text.startsWith("snapshotFailed|") && text.contains(vm.config->name.toUtf8()), text.constData());

        vm.config->lifecycle.autoSnapshots = {};
        QVERIFY(AutoSnapshots::fitTimer({vm}).has_value());
        QVERIFY(!QFile::exists(timer) && !QFile::exists(service));
    }
};

QTEST_GUILESS_MAIN(SnapshotTest)

#include "snapshottest.moc"
