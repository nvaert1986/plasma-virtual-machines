// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "testsupport.h"

#include "config/allocator.h"
#include "config/forwardspec.h"
#include "config/vmstore.h"
#include "host/hostcheck.h"
#include "lifecycle/vmcontrol.h"
#include "manage/diskfiles.h"
#include "manage/groupexport.h"
#include "manage/inventory.h"
#include "manage/sharedimages.h"
#include "manage/vmcopy.h"
#include "manage/vmexport.h"
#include "manage/vmimport.h"
#include "manage/vmmanager.h"
#include "osinfo/oslist.h"
#include "profile/profile.h"
#include "qemu/commandline.h"
#include "qemu/qemuimg.h"
#include "registry/localaccess.h"
#include "snapshot/snapshots.h"
#include "storage/tararchive.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"

#include <KCompressionDevice>

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

class ManageTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_home;

    VmManager::CreateRequest request(const QString &name) const
    {
        VmManager::CreateRequest request;
        request.options.name = name;
        request.options.machineVersion = u"pc-q35-10.0"_s;
        request.options.memoryMiB = 256;
        request.location = m_home.filePath(u"VM"_s);
        return request;
    }

    static VmManager::DiskSource newDisk(qint64 size)
    {
        return VmManager::DiskSource{VmManager::DiskSource::Kind::New, size, {}, {}};
    }

    static KnownVm known(const QString &folder)
    {
        KnownVm vm;
        vm.folder = folder;
        if (const Result<VmConfig> config = VmStore::load(folder)) {
            vm.config = *config;
        }
        return vm;
    }

    /// A VM with a disk that has something on it.
    QString originalWithData(const QString &name) const
    {
        const QString source = m_home.filePath(name + u".raw"_s);
        QByteArray data;
        for (int i = 0; i < 65536; ++i) {
            data += QByteArray::number(i) + ' ';
        }
        data.resize(4 * 1024 * 1024);
        (void)writeFileAtomic(source, data);
        VmManager::CreateRequest wanted = request(name);
        wanted.disk = VmManager::DiskSource{VmManager::DiskSource::Kind::Import, 0, source, u"raw"_s};
        const Result<QString> folder = VmManager::create(wanted);
        return folder ? *folder : folder.error().fullText();
    }

    /// What the guest sees on the first disk.
    QByteArray contentOf(const QString &folder) const
    {
        const Result<VmConfig> config = VmStore::load(folder);
        const QString raw = m_home.filePath(u"content.raw"_s);
        QFile::remove(raw);
        const DiskConfig disk = config ? config->disks.at(0) : DiskConfig{};
        const Result<ProcessOutput> done =
            runProcess(Paths::qemuImgBinary(), {u"convert"_s, u"-f"_s, toString(disk.format), u"-O"_s, u"raw"_s, VmStore::resolvePath(folder, disk.file), raw});
        QFile file(raw);
        return done && done->exitCode == 0 && file.open(QIODevice::ReadOnly) ? QByteArray::number(static_cast<qulonglong>(qHash(file.readAll(), 1)))
                                                                             : QByteArray("unreadable: ") + QUuid::createUuid().toByteArray();
    }

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(false);
        qputenv("XDG_CONFIG_HOME", m_home.filePath(u"config"_s).toUtf8());
        qputenv("XDG_CACHE_HOME", m_home.filePath(u"cache"_s).toUtf8());
        qputenv("PLASMA_VM_UNIT_PREFIX", "plasma-vm-managetest-");
        if (Paths::qemuImgBinary().isEmpty()) {
            QSKIP("qemu-img is not installed");
        }
    }

    // CD-4, WIZ-5: the disk is tried first, then the CD.
    void installationVm()
    {
        const QString iso = m_home.filePath(u"installer.iso"_s);
        QFile file(iso);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.close();
        VmManager::CreateRequest wanted = request(u"install"_s);
        wanted.disk = newDisk(8LL * 1024 * 1024);
        wanted.iso = iso;
        wanted.options.hardware.video = VideoModel::Virtio;
        const Result<QString> folder = VmManager::create(wanted);
        QVERIFY2(folder.has_value(), qPrintable(folder ? QString() : folder.error().fullText()));
        const Result<VmConfig> config = VmStore::load(*folder);
        QVERIFY(config.has_value());
        QCOMPARE(Allocator::bootOrder(*config), (QStringList{u"disk0"_s, u"cd0"_s}));
        QCOMPARE(config->cdroms.at(0).file, iso);
        QVERIFY(config->input.tablet);
        QVERIFY(config->video.model == VideoModel::Virtio);
        QCOMPARE(config->nics.size(), 1);
        // The location was not known before and is now.
        QCOMPARE(Inventory::load()->discovery.vms.size(), 1);
    }

    // PRO-5: the installers of these systems start from floppy or CD more than once.
    void oldSystemsStartFromFloppyFirst()
    {
        VmManager::CreateRequest wanted = request(u"dos"_s);
        wanted.disk = newDisk(8LL * 1024 * 1024);
        wanted.iso = m_home.filePath(u"installer.iso"_s);
        wanted.options.hardware = Profiles::hardware(*OsList::find(u"msdos6.22"_s), false);
        wanted.options.machineVersion = u"pc-i440fx-10.2"_s;
        const Result<QString> folder = VmManager::create(wanted);
        QVERIFY2(folder.has_value(), qPrintable(folder ? QString() : folder.error().fullText()));
        QCOMPARE(Allocator::bootOrder(*VmStore::load(*folder)), (QStringList{u"fd0"_s, u"cd0"_s, u"disk0"_s}));
        QVERIFY(QDir(*folder).removeRecursively());
    }

    // WIZ-4.
    void failuresLeaveNothing()
    {
        VmManager::CreateRequest wanted = request(u"broken"_s);
        wanted.disk = newDisk(10);
        QVERIFY(!VmManager::create(wanted).has_value());
        QVERIFY(!QDir(m_home.filePath(u"VM/broken"_s)).exists());

        wanted.disk = newDisk(8LL * 1024 * 1024);
        const Result<QString> cancelled = VmManager::create(wanted, TaskControl{{}, [] {
                                                                                    return true;
                                                                                }});
        QVERIFY(!cancelled.has_value());
        QCOMPARE(cancelled.error().code, ErrorCode::Cancelled);
        QVERIFY(!QDir(m_home.filePath(u"VM/broken"_s)).exists());

        // An existing folder is refused and stays as it is.
        QVERIFY(QDir().mkpath(m_home.filePath(u"VM/broken/keep"_s)));
        QCOMPARE(VmManager::create(wanted).error().code, ErrorCode::WrongState);
        QVERIFY(QDir(m_home.filePath(u"VM/broken/keep"_s)).exists());
        QVERIFY(QDir(m_home.filePath(u"VM/broken"_s)).removeRecursively());
    }

    void names()
    {
        const Result<Inventory> inventory = Inventory::load();
        QVERIFY(inventory.has_value());
        QCOMPARE(VmManager::checkRequest(request(u"two words"_s), *inventory).error().code, ErrorCode::Usage);
        QCOMPARE(VmManager::checkRequest(request(u"INSTALL"_s), *inventory).error().code, ErrorCode::WrongState);
        QVERIFY(VmManager::checkRequest(request(u"another"_s), *inventory).has_value());
    }

    // A kept image is not in the way of a new disk.
    void newDiskNextToAKeptImage()
    {
        const QString folder = m_home.filePath(u"VM/install"_s);
        VmConfig config = *VmStore::load(folder);
        config.disks.clear();
        const Result<VmManager::AddedDisk> added = VmManager::addDisk(config, folder, newDisk(8LL * 1024 * 1024), DiskBus::Sata);
        QVERIFY(added.has_value());
        QCOMPARE(QFileInfo(added->imagePath).fileName(), u"disk0-2.qcow2"_s);
        QVERIFY(QFile::remove(added->imagePath));
    }

    // FW-1, FW-5, WIZ-9 and what deleting a VM takes with it (STO-4).
    void firmwareAndDrivers()
    {
        TestSupport::writeFirmware(m_home.filePath(u"fw"_s));
        qputenv("PLASMA_VM_FIRMWARE_DIRS", m_home.filePath(u"fw/system"_s).toUtf8());
        const QString iso = m_home.filePath(u"drivers.iso"_s);
        TestSupport::writeTestFile(iso, "iso");

        VmManager::CreateRequest wanted = request(u"modern"_s);
        wanted.options.hardware = Profiles::hardware(u"win11"_s, true);
        wanted.disk = newDisk(8LL * 1024 * 1024);
        wanted.iso = iso;
        wanted.driversIso = iso;
        const Result<QString> folder = VmManager::create(wanted);
        QVERIFY2(folder.has_value(), folder ? "" : qPrintable(folder.error().fullText()));
        KnownVm vm = known(*folder);
        QVERIFY(vm.config->uefi && vm.config->uefi->secureBoot && vm.config->tpm.enabled);
        QCOMPARE(vm.config->cdroms.size(), 2);
        QCOMPARE(vm.config->cdroms.at(1).file, iso);
        // The installation comes first; the CD with drivers is not started from.
        QVERIFY(!vm.config->cdroms.at(1).bootIndex.has_value());
        const QString store = *folder + u"/uefi/variables.fd"_s;
        QCOMPARE(QFileInfo(store).size(), 256 * 1024);

        const Result<QString> backup = VmManager::resetUefi(vm);
        QVERIFY(backup.has_value());
        QCOMPARE(*backup, store + u".1.bak"_s);
        QVERIFY(QFileInfo::exists(*backup));

        // To BIOS and back to UEFI without Secure Boot: another store, the old one is kept.
        VmConfig config = *VmStore::load(vm.folder);
        QVERIFY(VmManager::setFirmware(config, vm.folder, Firmware::Bios, false).has_value());
        QVERIFY(!config.uefi);
        QVERIFY(VmManager::setFirmware(config, vm.folder, Firmware::Uefi, false).has_value());
        QVERIFY(config.uefi && !config.uefi->secureBoot);
        QCOMPARE(QFileInfo(store).size(), 128 * 1024);
        QVERIFY(QFileInfo::exists(store + u".2.bak"_s));
        QVERIFY(VmStore::save(vm.folder, config).has_value());

        TestSupport::writeTestFile(vm.folder + u"/tpm/tpm2-00.permall"_s, "state");
        QVERIFY(!*VmManager::remove(known(vm.folder), true));
        QVERIFY(QFileInfo::exists(store));
        QVERIFY(QFileInfo::exists(vm.folder + u"/tpm/tpm2-00.permall"_s));
        QVERIFY(VmStore::create(vm.folder, config).has_value() || VmStore::save(vm.folder, config).has_value());
        QVERIFY(*VmManager::remove(known(vm.folder), false));
        QVERIFY(!QFileInfo::exists(vm.folder));
        QVERIFY(QFileInfo::exists(iso));

        // Without a suitable image nothing is made.
        qputenv("PLASMA_VM_FIRMWARE_DIRS", m_home.filePath(u"nothing"_s).toUtf8());
        const Result<QString> refused = VmManager::create(wanted);
        QVERIFY(!refused.has_value());
        QVERIFY(!QFileInfo::exists(m_home.filePath(u"VM/modern"_s)));
        qunsetenv("PLASMA_VM_FIRMWARE_DIRS");
    }

    // TPM-1: the runtime folder has a link to the VM folder, which cleaning up only removes.
    void runtimeFolderLink()
    {
        const QUuid uuid = QUuid::createUuid();
        const QString runtimeDir = *Paths::runtimeDir(uuid);
        const QString target = m_home.filePath(u"linked"_s);
        TestSupport::writeTestFile(target + u"/tpm/state"_s, "state");
        QVERIFY(QDir().mkpath(runtimeDir));
        QVERIFY(QFile::link(target, CommandLine::folderLink(runtimeDir)));
        VmControl::removeRuntimeDir(uuid);
        QVERIFY(!QFileInfo::exists(runtimeDir));
        QVERIFY(QFileInfo::exists(target + u"/tpm/state"_s));
    }

    void renameAndRemove()
    {
        const Result<QString> renamed = VmManager::rename(known(m_home.filePath(u"VM/install"_s)), u"renamed"_s);
        QVERIFY(renamed.has_value());
        QCOMPARE(*renamed, m_home.filePath(u"VM/renamed"_s));
        // The copy kept from an older format goes too, other files stay.
        QFile backup(QDir(*renamed).filePath(u"vm.json.v1.bak"_s));
        QVERIFY(backup.open(QIODevice::WriteOnly));
        backup.close();
        const Result<bool> removed = VmManager::remove(known(*renamed), false);
        QVERIFY(removed.has_value());
        QVERIFY(*removed);
        QVERIFY(!QDir(*renamed).exists());
    }

    // COPY-1, COPY-2, COPY-4: what a clone has and has not.
    void cloneInFull()
    {
        const QString folder = originalWithData(u"source"_s);
        VmConfig config = *VmStore::load(folder);
        config.lifecycle.autostart = true;
        config.lifecycle.isProtected = true;
        config.machine.generationId = QUuid::createUuid();
        config.nics[0].forwards.append(*parsePortForward(u"tcp:2222:22"_s));
        config.tpm.enabled = true;
        QVERIFY(Allocator::setVsock(config, 3).has_value());
        QVERIFY(VmStore::save(folder, config).has_value());
        QVERIFY(writeFileAtomic(folder + u"/disks/driver.iso"_s, "iso").has_value());
        QVERIFY(QDir(folder).mkpath(u"tpm"_s) && writeFileAtomic(folder + u"/tpm/secret"_s, "secret").has_value());
        CdromConfig cdrom = *Allocator::newCdrom(config);
        cdrom.file = u"disks/driver.iso"_s;
        config.cdroms.append(cdrom);
        QVERIFY(VmStore::save(folder, config).has_value());

        QVERIFY(LocalAccess::agree(folder, config).has_value());
        const VmCopy::ClonePreview preview = VmCopy::preview(known(folder));
        QVERIFY(preview.hasTpm && preview.linkObstacle.isEmpty() && preview.shared.size() == 1);
        QCOMPARE(preview.leftOut.size(), 1);
        QList<int> steps;
        TaskControl control;
        control.progress = [&steps](int percent) {
            steps.append(percent);
        };
        const Result<QString> made = VmCopy::clone(known(folder), {u"copy"_s, {}, false}, control);
        QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error().fullText()));
        QVERIFY(!steps.isEmpty() && std::ranges::is_sorted(steps) && steps.constLast() == 100);
        const Result<VmConfig> clone = VmStore::load(*made);
        QVERIFY(clone.has_value());
        QCOMPARE(clone->name, u"copy"_s);
        QVERIFY(clone->uuid != config.uuid && clone->nics.at(0).mac != config.nics.at(0).mac);
        QVERIFY(clone->machine.generationId && clone->machine.generationId != config.machine.generationId);
        QCOMPARE(clone->vsock.number, 4);
        QVERIFY(clone->nics.at(0).forwards.isEmpty() && !clone->lifecycle.autostart && !clone->lifecycle.isProtected);
        QCOMPARE(contentOf(*made), contentOf(folder));
        QVERIFY(SharedImages::chain(*made + u"/disks/disk0.qcow2"_s, u"qcow2"_s).size() == 1);
        QVERIFY(QFileInfo::exists(*made + u"/disks/driver.iso"_s) && !QFileInfo::exists(*made + u"/tpm/secret"_s));
        // The original did not change.
        QCOMPARE(*VmStore::load(folder), config);
        QVERIFY(!VmCopy::clone(known(folder), {u"copy"_s, {}, false}).has_value());

        // COPY-10.
        control.progress = {};
        control.cancelled = [] {
            return true;
        };
        const Result<QString> cancelled = VmCopy::clone(known(folder), {u"never"_s, {}, false}, control);
        QVERIFY(!cancelled && cancelled.error().code == ErrorCode::Cancelled);
        QCOMPARE(QDir(QFileInfo(folder).path()).entryList({u"*never*"_s}, QDir::AllEntries | QDir::Hidden), QStringList());
    }

    // COPY-1, COPY-3: the images that a linked clone builds on stay as long as it is there.
    void cloneLinked()
    {
        const QString folder = originalWithData(u"base"_s);
        const QByteArray before = contentOf(folder);
        const Result<QString> first = VmCopy::clone(known(folder), {u"link1"_s, {}, true});
        QVERIFY2(first.has_value(), qPrintable(first ? QString() : first.error().fullText()));
        const QString base = QFileInfo(folder + u"/disks/disk0.qcow2"_s).canonicalFilePath();
        QCOMPARE(contentOf(*first), before);
        QCOMPARE(contentOf(folder), before);
        QCOMPARE(VmStore::load(folder)->disks.at(0).file, u"disks/disk0-2.qcow2"_s);
        QVERIFY(!(QFile::permissions(base) & QFile::WriteOwner));
        QVERIFY(LocalAccess::open(*first, *VmStore::load(*first)).isEmpty());
        QVERIFY(LocalAccess::open(folder, *VmStore::load(folder)).isEmpty());

        // The original was not written to since, so it gets no further layer.
        const Result<QString> second = VmCopy::clone(known(folder), {u"link2"_s, {}, true});
        QVERIFY(second.has_value());
        QCOMPARE(VmStore::load(folder)->disks.at(0).file, u"disks/disk0-2.qcow2"_s);
        QCOMPARE(SharedImages::chain(*second + u"/disks/disk0.qcow2"_s, u"qcow2"_s).size(), 2);
        QCOMPARE(contentOf(*second), before);

        const QList<KnownVm> all = Inventory::load()->discovery.vms;
        QStringList names = SharedImages::users(folder, {base}, all);
        names.sort();
        QCOMPARE(names, (QStringList{u"link1"_s, u"link2"_s}));
        const Result<bool> refused = VmManager::remove(known(folder), false);
        QVERIFY(!refused && refused.error().fullText().contains(u"link1"_s));
        QVERIFY(QFileInfo::exists(VmStore::configPath(folder)));
        // Its folder is in the images of the clones, so only the name changes.
        QCOMPARE(*VmManager::rename(known(folder), u"base-renamed"_s), folder);

        // One clone goes: the other one and the original stay as they are.
        QVERIFY(*VmManager::remove(known(*first), false));
        QCOMPARE(contentOf(*second), before);
        QVERIFY(!VmManager::remove(known(folder), false).has_value());

        // A clone that the application does not see now still counts; one that is deleted does not.
        QCOMPARE(SharedImages::users(folder, {base}, {}), QStringList{u"link2"_s});
        const QString away = folder + u"-away"_s;
        QVERIFY(QDir().rename(*second, away));
        QCOMPARE(SharedImages::users(folder, {base}, {}), QStringList());
        QVERIFY(QDir().rename(away, *second));

        // Without the original it does not start, and says why.
        QVERIFY(QDir().rename(folder, away));
        QCOMPARE(SharedImages::missingPart(*second + u"/disks/disk0.qcow2"_s, u"qcow2"_s), base);
        const QList<CheckResult> problems = HostCheck::preflight(known(*second), {});
        QVERIFY(std::ranges::any_of(problems, [&base](const CheckResult &problem) {
            return problem.message.contains(base);
        }));
        QVERIFY(QDir().rename(away, folder));
        QCOMPARE(contentOf(folder), before);

        QVERIFY(*VmManager::remove(known(*second), false));
        QVERIFY2(*VmManager::remove(known(folder), false), "nothing is left in the folder");
    }

    // A clone of a clone, before anything was written to the first one: each knows who builds on its images.
    void cloneOfClone()
    {
        const QString folder = originalWithData(u"root"_s);
        const QByteArray content = contentOf(folder);
        const Result<QString> first = VmCopy::clone(known(folder), {u"branch"_s, {}, true});
        QVERIFY(first.has_value());
        const Result<QString> second = VmCopy::clone(known(*first), {u"leaf"_s, {}, true});
        QVERIFY(second.has_value());
        QCOMPARE(contentOf(*second), content);
        const auto needed = [](const QString &vmFolder) {
            return SharedImages::users(vmFolder, SharedImages::neededFiles(vmFolder, *VmStore::load(vmFolder)), {});
        };
        // As when the application does not look in the folder of the clone.
        QCOMPARE(needed(*first), QStringList{u"leaf"_s});
        QVERIFY(!VmManager::remove(known(*first), false).has_value());

        // Another name and another number: the original still knows it.
        const Result<QString> renamed = VmManager::rename(known(*second), u"leaf2"_s);
        QVERIFY(renamed.has_value() && *renamed != *second);
        QCOMPARE(needed(*first), QStringList{u"leaf2"_s});
        QVERIFY(VmManager::newIdentity(known(*renamed), {}).has_value());
        QCOMPARE(needed(*first), QStringList{u"leaf2"_s});
        QCOMPARE(contentOf(*renamed), content);
        QVERIFY(VmStore::load(*renamed).has_value() && FolderLock::acquire(*renamed, 100).has_value());

        QVERIFY(*VmManager::remove(known(*renamed), false));
        QVERIFY(*VmManager::remove(known(*first), false));
        QVERIFY(*VmManager::remove(known(folder), false));
    }

    // A drive that is not connected leaves an empty folder in its place.
    void cloneOnAnotherDrive()
    {
        const QString folder = originalWithData(u"home"_s);
        const Result<QString> clone = VmCopy::clone(known(folder), {u"far"_s, {}, true});
        QVERIFY(clone.has_value());
        const QString file = SharedImages::listFile(folder);
        QList<SharedImages::Clone> clones = *SharedImages::fromJson(*readFileLimited(file, 10000));
        QCOMPARE(clones.size(), 1);
        QVERIFY(!clones.at(0).volume.isEmpty());
        const QStringList images = SharedImages::neededFiles(folder, *VmStore::load(folder));
        const QString away = *clone + u"-away"_s;
        QVERIFY(QDir().rename(*clone, away));
        QCOMPARE(SharedImages::users(folder, images, {}), QStringList());
        clones[0].volume = u"uuid:another-one"_s;
        QVERIFY(writeFileAtomic(file, SharedImages::toJson(clones)).has_value());
        QCOMPARE(SharedImages::users(folder, images, {}), QStringList{u"far"_s});
        QVERIFY(!VmManager::remove(known(folder), false).has_value());
        QVERIFY(QDir().rename(away, *clone));

        // Its own image cannot be read: it still counts.
        const QString own = *clone + u"/disks/disk0.qcow2"_s;
        QVERIFY(QFile::setPermissions(own, {}));
        QCOMPARE(SharedImages::users(folder, images, {known(*clone)}), QStringList{u"far"_s});
        QVERIFY(QFile::setPermissions(own, QFile::ReadOwner | QFile::WriteOwner));
        QVERIFY(*VmManager::remove(known(*clone), false));
        QVERIFY(*VmManager::remove(known(folder), false));
    }

    // Read-only is a setting that the user can change; the image that clones build on is not to be written.
    void cloneOfReadOnlyDisk()
    {
        const QString folder = originalWithData(u"locked"_s);
        VmConfig config = *VmStore::load(folder);
        const QString base = config.disks.at(0).file;
        config.disks[0].readOnly = true;
        QVERIFY(VmStore::save(folder, config).has_value());
        const Result<QString> clone = VmCopy::clone(known(folder), {u"locked-clone"_s, {}, true});
        QVERIFY(clone.has_value());
        config = *VmStore::load(folder);
        QVERIFY(config.disks.at(0).file != base);
        // Even when somebody puts the old image back by hand.
        config.disks[0].readOnly = false;
        config.disks[0].file = base;
        QVERIFY(VmStore::save(folder, config).has_value());
        QVERIFY(QFile::setPermissions(folder + u'/' + base, QFile::ReadOwner | QFile::WriteOwner));
        const QList<CheckResult> problems = HostCheck::preflight(known(folder), {known(*clone)});
        QVERIFY(std::ranges::contains(problems, u"disk-shared"_s, &CheckResult::id));
    }

    // What the guest writes at the begin of a raw disk is not read as an image of its own.
    void rawBaseWithHeader()
    {
        const QString folder = originalWithData(u"forged"_s);
        VmConfig config = *VmStore::load(folder);
        const QString raw = folder + u"/disks/disk0.img"_s;
        QCOMPARE(runProcess(Paths::qemuImgBinary(),
                            {u"create"_s, u"-u"_s, u"-f"_s, u"qcow2"_s, u"-b"_s, VmStore::configPath(folder), u"-F"_s, u"raw"_s, raw, u"4M"_s})
                     ->exitCode,
                 0);
        QVERIFY(QFile::resize(raw, 4 * 1024 * 1024));
        QVERIFY(QFile::remove(VmStore::resolvePath(folder, config.disks.at(0).file)));
        config.disks[0].file = u"disks/disk0.img"_s;
        config.disks[0].format = DiskFormat::Raw;
        QVERIFY(VmStore::save(folder, config).has_value());
        const QByteArray content = contentOf(folder);
        const Result<QString> clone = VmCopy::clone(known(folder), {u"forged-clone"_s, {}, true});
        QVERIFY2(clone.has_value(), qPrintable(clone ? QString() : clone.error().fullText()));
        const QList<SharedImages::Part> parts = SharedImages::parts(*clone + u"/disks/disk0.qcow2"_s, u"qcow2"_s);
        QCOMPARE(parts.size(), 2);
        QCOMPARE(parts.at(1).format, u"raw"_s);
        QVERIFY(*VmManager::remove(known(*clone), false));
        const Result<DiskFiles::Outcome> done = DiskFiles::compact(known(folder), u"disk0"_s);
        QVERIFY2(done.has_value(), qPrintable(done ? QString() : done.error().fullText()));
        QVERIFY(QFileInfo::exists(VmStore::configPath(folder)) && !QFileInfo::exists(raw));
        QCOMPARE(contentOf(folder), content);
    }

    // What was only emptied is a change too.
    void emptiedImage()
    {
        const QString program = QStandardPaths::findExecutable(u"qemu-io"_s);
        if (program.isEmpty()) {
            QSKIP("qemu-io is not installed");
        }
        const QString folder = originalWithData(u"emptied"_s);
        QVERIFY(VmCopy::clone(known(folder), {u"emptied1"_s, {}, true}).has_value());
        const QString image = VmStore::resolvePath(folder, VmStore::load(folder)->disks.at(0).file);
        QVERIFY(QemuImg::isUntouched(Paths::qemuImgBinary(), image));
        QCOMPARE(runProcess(program, {u"-c"_s, u"discard 0 1M"_s, image})->exitCode, 0);
        QVERIFY(!QemuImg::isUntouched(Paths::qemuImgBinary(), image));
        const QByteArray content = contentOf(folder);
        const Result<QString> second = VmCopy::clone(known(folder), {u"emptied2"_s, {}, true});
        QVERIFY(second.has_value());
        QCOMPARE(contentOf(*second), content);
    }

    // A copy can take long; what others add to the list meanwhile stays.
    void locationsOfOthers()
    {
        QVERIFY(Registry::change([this](Registry &registry) {
                    return registry.addLocation(m_home.filePath(u"place-a"_s));
                }).has_value());
        QVERIFY(VmManager::makeLocationKnown(m_home.filePath(u"place-b"_s)).has_value());
        const QStringList locations = Registry::load()->locations();
        QVERIFY(locations.contains(m_home.filePath(u"place-a"_s)) && locations.contains(m_home.filePath(u"place-b"_s)));
        for (const QString &place : {u"place-a"_s, u"place-b"_s}) {
            QVERIFY(Registry::change([&](Registry &registry) {
                        return registry.removeLocation(m_home.filePath(place));
                    }).has_value());
        }
    }

    void cloneObstacles()
    {
        const QString folder = originalWithData(u"snapped"_s);
        QVERIFY(Snapshots::take(known(folder), {u"one"_s, {}, false}).has_value());
        QVERIFY(!VmCopy::preview(known(folder)).linkObstacle.isEmpty());
        const VmConfig before = *VmStore::load(folder);
        QVERIFY(!VmCopy::clone(known(folder), {u"linked-one"_s, {}, true}).has_value());
        QCOMPARE(*VmStore::load(folder), before);
        const Result<QString> full = VmCopy::clone(known(folder), {u"full-one"_s, {}, false});
        QVERIFY(full.has_value());
        QVERIFY(Snapshots::list(*full)->snapshots.isEmpty());
        QCOMPARE(contentOf(*full), contentOf(folder));

        // It names something that nobody agreed to.
        VmConfig config = *VmStore::load(*full);
        QVERIFY(Allocator::addSharedFolder(config, {{}, u"x"_s, m_home.path(), true, ShareWay::NineP, {}}).has_value());
        QVERIFY(VmStore::save(*full, config).has_value());
        const Result<QString> refused = VmCopy::clone(known(*full), {u"third"_s, {}, false});
        QVERIFY(!refused && !refused.error().details.isEmpty());
        QCOMPARE(VmCopy::preview(known(*full)).shared.size(), 1);
        QVERIFY(LocalAccess::agree(*full, config).has_value());
        const Result<QString> third = VmCopy::clone(known(*full), {u"third"_s, {}, false});
        QVERIFY(third.has_value());
        QVERIFY(LocalAccess::open(*third, *VmStore::load(*third)).isEmpty());
    }

    void cloneList()
    {
        const QList<SharedImages::Clone> clones{{QUuid::createUuid(), u"one"_s, u"/a/one"_s, u"uuid:1234"_s}};
        QCOMPARE(*SharedImages::fromJson(SharedImages::toJson(clones)), clones);
        for (const QByteArray bad : {"",
                                      "[]",
                                      "{}",
                                      R"({"version":1,"clones":[{}]})",
                                      R"({"version":1,"clones":[{"uuid":"x","name":"a","folder":"/a"}]})",
                                      R"({"version":2,"clones":[]})"}) {
            QVERIFY2(!SharedImages::fromJson(bad).has_value(), bad.constData());
        }
    }

    // USE-1, USE-2: an image without the space that its content does not need.
    void smallerImage()
    {
        const QString folder = originalWithData(u"wide"_s);
        const QByteArray content = contentOf(folder);
        const QString image = folder + u"/disks/disk0.qcow2"_s;
        // Space that was written once and is empty now.
        const QString fat = m_home.filePath(u"fat.qcow2"_s);
        QCOMPARE(runProcess(Paths::qemuImgBinary(), {u"convert"_s, u"-S"_s, u"0"_s, u"-O"_s, u"qcow2"_s, image, fat})->exitCode, 0);
        QVERIFY(QFile::remove(image) && QFile::rename(fat, image));
        QVERIFY(QFile::setPermissions(image, QFile::ReadOwner | QFile::WriteOwner));
        const QByteArray settings = VmStore::load(folder)->toJson();
        QList<int> steps;
        TaskControl control;
        control.progress = [&steps](int percent) {
            steps.append(percent);
        };
        const Result<DiskFiles::Outcome> done = DiskFiles::compact(known(folder), u"disk0"_s, control);
        QVERIFY2(done.has_value(), qPrintable(done ? QString() : done.error().fullText()));
        QVERIFY2(done->usedAfter < done->usedBefore, qPrintable(u"%1 %2"_s.arg(done->usedBefore).arg(done->usedAfter)));
        QVERIFY(std::ranges::is_sorted(steps) && steps.constLast() == 100);
        QVERIFY(contentOf(folder) == content);
        QCOMPARE(VmStore::load(folder)->toJson(), settings);
        QVERIFY(!(QFile::permissions(image) & (QFile::ReadGroup | QFile::ReadOther)));
        QCOMPARE(QDir(folder + u"/disks"_s).entryList(QDir::Files | QDir::Hidden), QStringList{u"disk0.qcow2"_s});
        // Nothing to win the second time.
        const Result<DiskFiles::Outcome> again = DiskFiles::compact(known(folder), u"disk0"_s);
        QVERIFY(again.has_value() && again->usedAfter <= again->usedBefore);

        control.cancelled = [] {
            return true;
        };
        const Result<DiskFiles::Outcome> cancelled = DiskFiles::compact(known(folder), u"disk0"_s, control);
        QVERIFY(!cancelled && cancelled.error().code == ErrorCode::Cancelled);
        QCOMPARE(QDir(folder + u"/disks"_s).entryList(QDir::Files | QDir::Hidden), QStringList{u"disk0.qcow2"_s});
        QVERIFY(!DiskFiles::compact(known(folder), u"disk7"_s).has_value());

        // Not when a clone needs it. The clone itself becomes independent of the original.
        const Result<QString> clone = VmCopy::clone(known(folder), {u"wide-clone"_s, {}, true});
        QVERIFY(clone.has_value());
        QVERIFY(!DiskFiles::usage(known(folder), VmStore::load(folder)->disks.at(0))->compactObstacle.isEmpty());
        QVERIFY(!DiskFiles::compact(known(folder), u"disk0"_s).has_value());
        const DiskFiles::Usage linked = *DiskFiles::usage(known(*clone), VmStore::load(*clone)->disks.at(0));
        QVERIFY(linked.isLinked && linked.compactObstacle.isEmpty());
        QVERIFY(DiskFiles::compact(known(*clone), u"disk0"_s).has_value());
        QVERIFY(contentOf(*clone) == content);
        QVERIFY(!DiskFiles::usage(known(*clone), VmStore::load(*clone)->disks.at(0))->isLinked);
        QVERIFY(DiskFiles::compact(known(folder), u"disk0"_s).has_value());
        QVERIFY(contentOf(folder) == content);
        QCOMPARE(QDir(folder + u"/disks"_s).entryList(QDir::Files | QDir::Hidden).size(), 1);
        QVERIFY(VmManager::remove(known(folder), false).has_value());
        QVERIFY(contentOf(*clone) == content);

        QVERIFY(Snapshots::take(known(*clone), {u"one"_s, {}, false}).has_value());
        QVERIFY(!DiskFiles::compact(known(*clone), u"disk0"_s).has_value());
        QVERIFY(!DiskFiles::move(known(*clone), u"disk0"_s, m_home.path()).has_value());
        QVERIFY(VmManager::remove(known(*clone), false).has_value());
    }

    // USE-3.
    void movedImage()
    {
        const QString folder = originalWithData(u"mover"_s);
        const QByteArray content = contentOf(folder);
        // On the same drive, and on another one when this computer has two for temporary files.
        const QTemporaryDir other(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + u"/pvm-move-XXXXXX"_s);
        for (const QString &place : {m_home.filePath(u"elsewhere"_s), other.path()}) {
            QVERIFY(QDir().mkpath(place));
            const Result<DiskFiles::Outcome> done = DiskFiles::move(known(folder), u"disk0"_s, place);
            QVERIFY2(done.has_value(), qPrintable(done ? QString() : done.error().fullText()));
            QCOMPARE(QFileInfo(done->file).path(), QFileInfo(place).canonicalFilePath());
            QCOMPARE(VmStore::load(folder)->disks.at(0).file, done->file);
            QVERIFY(contentOf(folder) == content);
            QCOMPARE(QDir(place).entryList(QDir::Files | QDir::Hidden), QStringList{u"mover-disk0.qcow2"_s});
            QVERIFY(QDir(folder + u"/disks"_s).isEmpty());
            // The user chose this place, so nothing is asked at the next start.
            QVERIFY(LocalAccess::open(folder, *VmStore::load(folder)).isEmpty());
            QVERIFY(!DiskFiles::move(known(folder), u"disk0"_s, place).has_value());

            QVERIFY(DiskFiles::move(known(folder), u"disk0"_s, folder).has_value());
            QCOMPARE(VmStore::load(folder)->disks.at(0).file, u"disks/disk0.qcow2"_s);
            QVERIFY(contentOf(folder) == content);
            QVERIFY(QDir(place).isEmpty());
        }
        QVERIFY(!DiskFiles::move(known(folder), u"disk0"_s, m_home.filePath(u"no-such-folder"_s)).has_value());

        // Two VMs with the same image.
        const QString place = m_home.filePath(u"elsewhere"_s);
        QVERIFY(DiskFiles::move(known(folder), u"disk0"_s, place).has_value());
        VmManager::CreateRequest wanted = request(u"sharer"_s);
        wanted.disk = VmManager::DiskSource{VmManager::DiskSource::Kind::UseInPlace, 0, VmStore::load(folder)->disks.at(0).file, {}};
        const Result<QString> sharer = VmManager::create(wanted);
        if (sharer) {
            QVERIFY(!DiskFiles::move(known(folder), u"disk0"_s, folder).has_value());
            QVERIFY(VmManager::remove(known(*sharer), false).has_value());
        }
        QVERIFY(contentOf(folder) == content);
    }

    void tarArchive()
    {
        QBuffer buffer;
        QVERIFY(buffer.open(QIODevice::ReadWrite));
        const QList<std::pair<QString, QByteArray>> files{{u"empty"_s, {}},
                                                          {u"a/one"_s, "1"},
                                                          {u"block"_s, QByteArray(512, 'x')},
                                                          {u"more"_s, QByteArray(513, 'y')}};
        TarWriter writer(buffer);
        for (const auto &[name, content] : files) {
            QVERIFY(writer.begin({name, content.size()}).has_value() && writer.write(content).has_value() && writer.end().has_value());
        }
        QVERIFY(writer.finish().has_value());
        QVERIFY(!writer.begin({QString(100, u'n'), 0}).has_value());
        QVERIFY(writer.begin({u"short"_s, 5}).has_value() && !writer.end().has_value());
        const QByteArray archive = buffer.data();
        for (const bool readAll : {true, false}) {
            QVERIFY(buffer.seek(0));
            TarReader reader(buffer);
            for (const auto &[name, content] : files) {
                const auto entry = reader.next();
                QVERIFY(entry && entry->has_value());
                QCOMPARE((**entry), (TarEntry{name, content.size()}));
                if (readAll) {
                    QByteArray read;
                    for (QByteArray part = *reader.read(100); !part.isEmpty(); part = *reader.read(100)) {
                        read += part;
                    }
                    QCOMPARE(read, content);
                }
            }
            QVERIFY(reader.next() && !reader.next().value_or(TarEntry{}).has_value());
        }

        // Another program reads it, and a size above 8 GiB keeps its value.
        const QString file = m_home.filePath(u"one.tar"_s);
        QVERIFY(writeFileAtomic(file, archive).has_value());
        const Result<ProcessOutput> listed = runProcess(u"tar"_s, {u"-tf"_s, file});
        QVERIFY(listed.has_value());
        QCOMPARE(listed->standardOutput, "empty\na/one\nblock\nmore\n");
        QBuffer large;
        QVERIFY(large.open(QIODevice::ReadWrite));
        const TarEntry huge{u"huge"_s, 40LL * 1024 * 1024 * 1024 + 7};
        TarWriter largeWriter(large);
        QVERIFY(largeWriter.begin(huge).has_value() && large.seek(0));
        QCOMPARE(**TarReader(large).next(), huge);

        // Cut off, changed, and a link instead of a file.
        for (qsizetype length = 0; length < 2048; length += 200) {
            QByteArray part = archive.first(length);
            QBuffer cut(&part);
            QVERIFY(cut.open(QIODevice::ReadOnly));
            TarReader reader(cut);
            bool failed = false;
            for (int i = 0; i < 6 && !failed; ++i) {
                const auto entry = reader.next();
                failed = !entry;
                QVERIFY(failed || entry->has_value());
            }
            QVERIFY(failed);
        }
        QByteArray link = archive;
        link[156] = '2';
        link.replace(148, 8, QByteArray::number(link.at(150), 8));
        QBuffer changed(&link);
        QVERIFY(changed.open(QIODevice::ReadOnly) && !TarReader(changed).next().has_value());
    }

    // COPY-8: a VM comes back from its file as it was, also with snapshots and a TPM.
    void exportAndImport()
    {
        const QString folder = originalWithData(u"exported"_s);
        VmConfig config = *VmStore::load(folder);
        config.tpm.enabled = true;
        config.lifecycle.autostart = true;
        QVERIFY(QDir(folder).mkpath(u"tpm"_s) && writeFileAtomic(folder + u"/tpm/tpm2-00.permall"_s, "secret").has_value());
        QVERIFY(writeFileAtomic(folder + u"/my disc.iso"_s, "iso").has_value());
        for (const QString &file : {u"my disc.iso"_s, u"/nonexistent/other.iso"_s}) {
            CdromConfig cdrom = *Allocator::newCdrom(config);
            cdrom.file = file;
            config.cdroms.append(cdrom);
        }
        QVERIFY(VmStore::save(folder, config).has_value());
        QVERIFY(LocalAccess::agree(folder, config).has_value());
        const QString file = m_home.filePath(u"one.pvm"_s);
        QList<int> steps;
        TaskControl control;
        control.progress = [&steps](int percent) {
            steps.append(percent);
        };
        for (const bool withSnapshot : {false, true}) {
            if (withSnapshot) {
                QVERIFY(Snapshots::take(known(folder), {u"one"_s, {}, false}).has_value());
            }
            QCOMPARE(VmExport::leftOut(known(folder)).size(), withSnapshot ? 2 : 1);
            steps.clear();
            const Status exported = VmExport::exportTo(known(folder), file, control);
            QVERIFY2(exported.has_value(), qPrintable(exported ? QString() : exported.error().fullText()));
            QVERIFY(std::ranges::is_sorted(steps) && steps.constLast() == 100);
            QVERIFY(!(QFile::permissions(file) & (QFile::ReadGroup | QFile::ReadOther)));
            QCOMPARE(QDir(m_home.path()).entryList({u".exported*"_s}, QDir::AllEntries | QDir::Hidden), QStringList());
            const Result<VmExport::Contents> contents = VmExport::inspect(file);
            QVERIFY2(contents.has_value(), qPrintable(contents ? QString() : contents.error().fullText()));
            QCOMPARE(contents->config.name, u"exported"_s);
            QCOMPARE(contents->files.size(), 4);

            // This computer has the VM already.
            QVERIFY(!VmExport::importFrom({file, {}, {}}).has_value());
            const QString name = withSnapshot ? u"back2"_s : u"back1"_s;
            steps.clear();
            const Result<QString> back = VmExport::importFrom({file, name, m_home.filePath(u"VM"_s)}, control);
            QVERIFY2(back.has_value(), qPrintable(back ? QString() : back.error().fullText()));
            QVERIFY(std::ranges::is_sorted(steps) && steps.constLast() == 100);
            const VmConfig imported = *VmStore::load(*back);
            QVERIFY(!imported.lifecycle.autostart);
            QVERIFY(imported.uuid != config.uuid && imported.nics.at(0).mac != config.nics.at(0).mac);
            QCOMPARE(contentOf(*back), contentOf(folder));
            QCOMPARE(*readFileLimited(*back + u"/tpm/tpm2-00.permall"_s, 100), "secret");
            QCOMPARE(*readFileLimited(*back + u"/media/cd0.iso"_s, 100), "iso");
            QVERIFY(imported.cdroms.at(1).file.isEmpty());
        }

        // Without the original it is the same VM again.
        const QByteArray before = contentOf(folder);
        QVERIFY(VmManager::remove(known(folder), false).has_value());
        QDir(folder).removeRecursively();
        const Result<QString> same = VmExport::importFrom({file, {}, m_home.filePath(u"VM"_s)});
        QVERIFY(same.has_value());
        QCOMPARE(VmStore::load(*same)->uuid, config.uuid);
        QCOMPARE(VmStore::load(*same)->nics, config.nics);
        QCOMPARE(contentOf(*same), before);

        control.cancelled = [] {
            return true;
        };
        const Result<QString> cancelled = VmExport::importFrom({file, u"never"_s, m_home.filePath(u"VM"_s)}, control);
        QVERIFY(!cancelled && cancelled.error().code == ErrorCode::Cancelled);
        QVERIFY(!VmExport::exportTo(known(*same), m_home.filePath(u"never.pvm"_s), control).has_value());
        QVERIFY(!QFileInfo::exists(m_home.filePath(u"never.pvm"_s)));
        QCOMPARE(QDir(m_home.filePath(u"VM"_s)).entryList({u"*never*"_s}, QDir::AllEntries | QDir::Hidden), QStringList());
    }

    // GRP-1 to GRP-3: a group in one file and back, next to the original and without it.
    void exportsAGroup()
    {
        const auto addCard = [](VmConfig &config, const QString &network, const QString &hostInterface, const NetworkPort &port) {
            const VmManager::NicLink link{.backend = NicBackend::Internal, .bridge = {}, .network = network, .hostInterface = hostInterface, .port = port};
            return VmManager::addNic(config, link, NicModel::VirtioNet, Inventory::load()->macs()).has_value();
        };
        QStringList folders;
        QList<QUuid> uuids;
        for (const QString &name : {u"grouprouter"_s, u"groupclient"_s}) {
            folders.append(originalWithData(name));
            uuids.append(VmStore::load(folders.constLast())->uuid);
        }
        VmConfig router = *VmStore::load(folders.at(0));
        router.nics.clear();
        QVERIFY(addCard(router, u"grouplab"_s, u"tapgroup"_s, {}));
        // Copies of what the card of the other one gets.
        QVERIFY(addCard(router, u"groupother"_s, {}, {.use = PortUse::Mirror, .mirror = {.vm = uuids.at(1), .nic = u"net0"_s}}));
        VmConfig client = *VmStore::load(folders.at(1));
        client.nics.clear();
        QVERIFY(addCard(client, u"groupother"_s, {}, {}));
        for (const auto &[folder, config] : {std::pair(folders.at(0), &router), std::pair(folders.at(1), &client)}) {
            const Status saved = VmStore::save(folder, *config);
            QVERIFY2(saved.has_value(), qPrintable(saved ? QString() : saved.error().fullText()));
            QVERIFY(LocalAccess::agree(folder, *config).has_value());
        }
        QVERIFY(Groups::change([&uuids](Groups &groups) -> Status {
                    for (const QUuid &uuid : uuids) {
                        if (const Status assigned = groups.assign(uuid, u"Net/lab"_s); !assigned) {
                            return assigned;
                        }
                    }
                    return groups.setStep(uuids.at(0), {.position = 1, .waitSec = 25, .waitForAgent = false});
                }).has_value());
        const QString file = m_home.filePath(u"group.pvm"_s);
        const Groups groups = *Groups::load();
        const Status exported = GroupExport::exportTo(u"Net/lab"_s, {known(folders.at(0)), known(folders.at(1))}, groups, file);
        QVERIFY2(exported.has_value(), qPrintable(exported ? QString() : exported.error().fullText()));
        QVERIFY(!(QFile::permissions(file) & (QFile::ReadGroup | QFile::ReadOther)));
        QCOMPARE(QDir(m_home.path()).entryList({u".plasma-vm-group*"_s}, QDir::AllEntries | QDir::Hidden), QStringList());

        // Next to the original: nothing is the same, and nothing is connected to it.
        const Result<VmImport::Preview> preview = VmImport::inspect(file);
        QVERIFY2(preview.has_value(), qPrintable(preview ? QString() : preview.error().fullText()));
        QVERIFY(preview->isGroup);
        QCOMPARE(preview->name, u"Net/lab-2"_s);
        QCOMPARE(preview->taken.size(), 2);
        QCOMPARE(preview->changed.size(), 4);
        const Result<QString> first = VmImport::run({.file = file, .name = {}, .location = m_home.filePath(u"VM"_s)});
        QVERIFY2(first.has_value(), qPrintable(first ? QString() : first.error().fullText()));
        const VmConfig routerCopy = *VmStore::load(m_home.filePath(u"VM/grouprouter-2"_s));
        const VmConfig clientCopy = *VmStore::load(m_home.filePath(u"VM/groupclient-2"_s));
        QVERIFY(routerCopy.uuid != router.uuid && clientCopy.uuid != client.uuid);
        QCOMPARE(routerCopy.nics.at(0).network, u"grouplab-2"_s);
        QVERIFY(routerCopy.nics.at(0).hostInterface.isEmpty());
        QCOMPARE(routerCopy.nics.at(1).network, clientCopy.nics.at(0).network);
        QCOMPARE(routerCopy.nics.at(1).port.mirror.vm, clientCopy.uuid);
        QVERIFY(routerCopy.nics.at(0).mac != router.nics.at(0).mac);
        QCOMPARE(contentOf(m_home.filePath(u"VM/groupclient-2"_s)), contentOf(folders.at(1)));
        const Groups after = *Groups::load();
        QCOMPARE(after.groupOf(clientCopy.uuid), u"Net/lab-2"_s);
        QCOMPARE(after.stepOf(routerCopy.uuid), (GroupStep{.position = 1, .waitSec = 25, .waitForAgent = false}));
        QCOMPARE(after.groupOf(router.uuid), u"Net/lab"_s);

        // Its addresses stay when the user says so, and without the originals everything else does too.
        for (const QString &folder : {folders.at(0), folders.at(1), m_home.filePath(u"VM/grouprouter-2"_s), m_home.filePath(u"VM/groupclient-2"_s)}) {
            QVERIFY(VmManager::remove(known(folder), false).has_value());
            QDir(folder).removeRecursively();
        }
        const Result<QStringList> same =
            GroupExport::importFrom({.file = file, .name = u"again"_s, .location = m_home.filePath(u"VM"_s), .keepAddresses = true});
        QVERIFY2(same.has_value(), qPrintable(same ? QString() : same.error().fullText()));
        QCOMPARE(same->size(), 2);
        QCOMPARE(VmStore::load(same->at(0))->nics, router.nics);
        QCOMPARE(VmStore::load(same->at(1))->uuid, client.uuid);
        QVERIFY(!GroupExport::importFrom({.file = file, .name = u"again"_s, .location = {}}).has_value());
        for (const QString &folder : *same) {
            QVERIFY(VmManager::remove(known(folder), false).has_value());
            QDir(folder).removeRecursively();
        }

        // Damage in the second one leaves nothing of the first.
        QFile damaged(file);
        QVERIFY(damaged.open(QIODevice::ReadWrite));
        QVERIFY(damaged.seek(damaged.size() - 4096));
        damaged.write(QByteArray(1500, 'x'));
        damaged.close();
        QVERIFY(!GroupExport::importFrom({.file = file, .name = u"broken"_s, .location = m_home.filePath(u"VM"_s)}).has_value());
        QCOMPARE(QDir(m_home.filePath(u"VM"_s)).entryList({u"*group*"_s}, QDir::AllEntries | QDir::Hidden), QStringList());
        QVERIFY(Groups::load()->find(u"broken"_s).isEmpty());
        TaskControl control;
        control.cancelled = [] {
            return true;
        };
        QVERIFY(!GroupExport::importFrom({.file = file, .name = u"never"_s, .location = m_home.filePath(u"VM"_s)}, control).has_value());
    }

    // COPY-9: an archive that somebody made to do harm.
    void hostileArchives()
    {
        const QString folder = originalWithData(u"honest"_s);
        const VmConfig config = *VmStore::load(folder);
        VmConfig packed = config;
        const QByteArray disk = *readFileLimited(folder + u"/disks/disk0.qcow2"_s, 64LL * 1024 * 1024);
        const QString diskName = u"disks/disk0.qcow2"_s;
        packed.disks[0].file = diskName;
        using Entries = QList<std::pair<QString, QByteArray>>;
        const QString file = m_home.filePath(u"hostile.pvm"_s);
        // Makes an archive with right checksums, except when they are given.
        const auto write = [&file](const Entries &entries, const QList<VmExport::Contents::File> &list, const QByteArray &sums = {}) {
            QFile target(file);
            QVERIFY(target.open(QIODevice::WriteOnly | QIODevice::Truncate));
            KCompressionDevice device(&target, false, KCompressionDevice::Zstd);
            QVERIFY(device.open(QIODevice::WriteOnly));
            TarWriter tar(device);
            QJsonObject checksums;
            for (const auto &[name, content] : entries) {
                checksums.insert(name, QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex()));
            }
            Entries all{{u"files.json"_s, VmExport::listToJson(list)}};
            all += entries;
            all.append({u"checksums.json"_s, sums.isEmpty() ? QJsonDocument(checksums).toJson() : sums});
            for (const auto &[name, content] : std::as_const(all)) {
                QVERIFY(tar.begin({name, content.size()}).has_value() && tar.write(content).has_value() && tar.end().has_value());
            }
            QVERIFY(tar.finish().has_value());
            device.close();
        };
        const auto listOf = [](const Entries &entries) {
            QList<VmExport::Contents::File> list;
            for (const auto &[name, content] : entries) {
                list.append({name, content.size()});
            }
            return list;
        };
        const auto import = [&file, this] {
            return VmExport::importFrom({file, u"victim"_s, m_home.filePath(u"VM"_s)});
        };
        const Entries good{{u"vm.json"_s, packed.toJson()}, {diskName, disk}};
        write(good, listOf(good));
        const Result<QString> fine = import();
        QVERIFY2(fine.has_value(), qPrintable(fine ? QString() : fine.error().fullText()));
        QVERIFY(VmManager::remove(known(*fine), false).has_value());

        const auto refused = [&](const char *what) {
            const Result<QString> made = import();
            QVERIFY2(!made.has_value(), what);
            QCOMPARE(QDir(m_home.filePath(u"VM"_s)).entryList({u"*victim*"_s}, QDir::AllEntries | QDir::Hidden), QStringList());
        };
        for (const QString &name :
             {u"../outside"_s, u"/tmp/outside"_s, u"disks/../../outside"_s, u"disks/.qcow2"_s, u"tpm/.."_s, u".bashrc"_s, u"disks/a.qcow2\n"_s, u"logs/x"_s}) {
            Entries entries = good;
            entries.append({name, "x"});
            write(entries, listOf(entries));
            refused(qPrintable(name));
            // The same without a word about it in the list.
            write(entries, listOf(good));
            refused(qPrintable(name));
        }
        // Twice the same name, a wrong size, and a wrong checksum.
        Entries twice = good;
        twice.append(good.at(1));
        write(twice, listOf(twice));
        refused("twice");
        QList<VmExport::Contents::File> wrong = listOf(good);
        wrong[1].size += 1;
        write(good, wrong);
        refused("size");
        wrong[1].size = VmManager::MaxDiskBytes;
        write(good, wrong);
        refused("larger than the disk");
        write(good, listOf(good), "{}");
        refused("checksum");
        write({good.at(0)}, listOf({good.at(0)}));
        refused("without its disk");
        // Settings that name a file of this computer as the disk.
        VmConfig named = packed;
        named.disks[0].file = u"/etc/hostname"_s;
        const Entries outside{{u"vm.json"_s, named.toJson()}, {diskName, disk}};
        write(outside, listOf(outside));
        refused("a file of this computer");
        // An image that takes its content from one.
        const QString overlay = m_home.filePath(u"overlay.qcow2"_s);
        QVERIFY(QemuImg::createOverlay(Paths::qemuImgBinary(), overlay, folder + u"/disks/disk0.qcow2"_s, u"qcow2"_s, 4LL * 1024 * 1024).has_value());
        const Entries referring{{u"vm.json"_s, packed.toJson()}, {diskName, *readFileLimited(overlay, 1024LL * 1024)}};
        write(referring, listOf(referring));
        refused("an image that refers to a file");
        QVERIFY(writeFileAtomic(file, "no archive at all").has_value());
        refused("no archive");
        QVERIFY(writeFileAtomic(file, {}).has_value());
        refused("empty");
    }
};

QTEST_GUILESS_MAIN(ManageTest)

#include "managetest.moc"
