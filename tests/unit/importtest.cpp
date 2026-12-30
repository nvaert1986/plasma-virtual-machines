// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "inventedhyperv.h"
#include "manage/hypervtree.h"
#include "testsupport.h"

#include "config/vmstore.h"
#include "manage/foreignvm.h"
#include "manage/vmimport.h"
#include "manage/vmmanager.h"
#include "osinfo/oslist.h"
#include "qemu/qemuimg.h"
#include "storage/tararchive.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"

#include <QDir>
#include <QFile>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

/// Virtual machines of other programs (COPY-6, COPY-7, COPY-9).
class ImportTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_home;
    /// What is on the invented disks.
    QByteArray m_content;

    QString path(const QString &name) const
    {
        return m_home.filePath(u"source/"_s + name);
    }

    static QByteArray example(const QString &name)
    {
        return *readFileLimited(QStringLiteral(PVM_TEST_DATA_DIR) + u"/import/"_s + name, ForeignVm::MaxBytes);
    }

    static bool convert(const QStringList &arguments)
    {
        const Result<ProcessOutput> done = runProcess(Paths::qemuImgBinary(), arguments);
        return done && done->exitCode == 0;
    }

    QByteArray contentOf(const QString &image) const
    {
        const QString raw = m_home.filePath(u"content.raw"_s);
        return convert({u"convert"_s, u"-O"_s, u"raw"_s, image, raw}) ? *readFileLimited(raw, 64LL * 1024 * 1024) : QByteArray();
    }

    static void writeTar(const QString &file, const QList<std::pair<QString, QByteArray>> &entries)
    {
        QFile target(file);
        QVERIFY(target.open(QIODevice::WriteOnly | QIODevice::Truncate));
        TarWriter tar(target);
        for (const auto &[name, content] : entries) {
            QVERIFY(tar.begin({name, content.size()}).has_value() && tar.write(content).has_value() && tar.end().has_value());
        }
        QVERIFY(tar.finish().has_value());
    }

    QStringList inLocation() const
    {
        return QDir(m_home.filePath(u"VM"_s)).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    }

    VmImport::Request request(const QString &file, const QString &name = {}) const
    {
        return {file, name, m_home.filePath(u"VM"_s), Accel::Tcg};
    }

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(m_home.isValid());
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_home.filePath(u"config"_s)));
        qputenv("XDG_DATA_HOME", QFile::encodeName(m_home.filePath(u"data"_s)));
        QVERIFY(QDir().mkpath(path({})) && QDir().mkpath(m_home.filePath(u"VM"_s)));
        m_content.resize(4LL * 1024 * 1024);
        QRandomGenerator(7).fillRange(reinterpret_cast<quint32 *>(m_content.data()), m_content.size() / 8);
        const QString raw = path(u"raw"_s);
        QVERIFY(writeFileAtomic(raw, m_content).has_value());
        QVERIFY(convert({u"convert"_s, u"-f"_s, u"raw"_s, u"-O"_s, u"vdi"_s, raw, path(u"first.vdi"_s)}));
        QVERIFY(convert({u"convert"_s, u"-f"_s, u"raw"_s, u"-O"_s, u"vmdk"_s, raw, path(u"second.vmdk"_s)}));
        QVERIFY(convert({u"convert"_s, u"-f"_s, u"raw"_s, u"-O"_s, u"vmdk"_s, u"-o"_s, u"subformat=streamOptimized"_s, raw, path(u"first.vmdk"_s)}));
        QVERIFY(writeFileAtomic(path(u"example.vbox"_s), example(u"example.vbox"_s)).has_value());
        QVERIFY(writeFileAtomic(path(u"example.ovf"_s), example(u"example.ovf"_s)).has_value());
    }

    void virtualBox()
    {
        const Result<ForeignVm> read = ForeignVm::fromVirtualBox(example(u"example.vbox"_s));
        QVERIFY2(read.has_value(), qPrintable(read ? QString() : read.error().fullText()));
        QCOMPARE(read->name, u"My Debian (test)"_s);
        QCOMPARE(read->disks.size(), 2);
        QCOMPARE(read->disks.at(0).file, u"first.vdi"_s);
        QCOMPARE(read->nics.size(), 3);
        QCOMPARE(read->nics.at(0).link, ForeignVm::Link::Nat);
        QCOMPARE(read->cdDrives, 1);

        const Result<VmImport::Preview> preview = VmImport::inspect(path(u"example.vbox"_s));
        QVERIFY2(preview.has_value(), qPrintable(preview ? QString() : preview.error().fullText()));
        QCOMPARE(preview->name, u"My-Debian-test"_s);
        // The bridge, the card of an unknown kind, the SCSI card, UEFI, the CD drive.
        QCOMPARE(preview->changed.size(), 5);
        QVERIFY(preview->leftOut.join(u' ').contains("/home/user/things"_L1));

        QHash<QString, QByteArray> before;
        for (const QString &file : {u"example.vbox"_s, u"first.vdi"_s, u"second.vmdk"_s}) {
            before.insert(file, *readFileLimited(path(file), 64LL * 1024 * 1024));
        }
        const Result<QString> folder = VmImport::run(request(path(u"example.vbox"_s)));
        QVERIFY2(folder.has_value(), qPrintable(folder ? QString() : folder.error().fullText()));
        const VmConfig config = *VmStore::load(*folder);
        QCOMPARE(config.name, u"My-Debian-test"_s);
        QCOMPARE(config.description, u"An invented machine"_s);
        QVERIFY(config.machine.chipset == Chipset::Q35);
        QVERIFY(config.machine.firmware == Firmware::Uefi);
        QCOMPARE(config.memory.sizeMiB, 1536);
        QCOMPARE(config.disks.size(), 2);
        QVERIFY(config.disks.at(0).bus == DiskBus::Sata);
        QVERIFY(config.disks.at(1).bus == DiskBus::LsiSas);
        for (const DiskConfig &disk : config.disks) {
            QCOMPARE(contentOf(QDir(*folder).filePath(disk.file)), m_content);
        }
        QCOMPARE(config.nics.size(), 3);
        QCOMPARE(config.nics.at(0).mac, u"08:00:27:a1:b2:c3"_s);
        QCOMPARE(config.nics.at(0).forwards.size(), 2);
        QCOMPARE(config.nics.at(0).forwards.at(0).hostAddress, u"127.0.0.1"_s);
        QVERIFY(config.nics.at(0).forwards.at(1).protocol == ForwardProtocol::Udp);
        QVERIFY(config.nics.at(1).model == NicModel::VirtioNet);
        QVERIFY(config.nics.at(1).backend == NicBackend::Internal);
        QCOMPARE(config.nics.at(1).network, u"lab-net"_s);
        QVERIFY(!config.nics.at(1).cable);
        QCOMPARE(config.cdroms.size(), 1);
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            QCOMPARE(*readFileLimited(path(it.key()), 64LL * 1024 * 1024), it.value());
        }

        // Once more: another name and other addresses, because both could run at the same time.
        QVERIFY(!VmImport::run(request(path(u"example.vbox"_s), u"My-Debian-test"_s)).has_value());
        QCOMPARE(VmImport::inspect(path(u"example.vbox"_s))->name, u"My-Debian-test-2"_s);
        const Result<QString> second = VmImport::run(request(path(u"example.vbox"_s), u"second"_s));
        QVERIFY(second.has_value());
        QVERIFY(VmStore::load(*second)->nics.at(0).mac != config.nics.at(0).mac);
    }

    void ovfAndOva()
    {
        const QByteArray disk = *readFileLimited(path(u"first.vmdk"_s), 64LL * 1024 * 1024);
        writeTar(path(u"example.ova"_s), {{u"example.ovf"_s, example(u"example.ovf"_s)}, {u"example.mf"_s, "SHA1"}, {u"first.vmdk"_s, disk}});
        for (const QString &file : {u"example.ovf"_s, u"example.ova"_s}) {
            const QString name = file.last(3);
            QList<int> steps;
            TaskControl control;
            control.progress = [&steps](int percent) {
                steps.append(percent);
            };
            const Result<QString> folder = VmImport::run(request(path(file), name), control);
            QVERIFY2(folder.has_value(), qPrintable(folder ? QString() : folder.error().fullText()));
            QVERIFY(std::ranges::is_sorted(steps) && steps.constLast() == 100);
            const VmConfig config = *VmStore::load(*folder);
            QVERIFY(config.machine.chipset == Chipset::I440fx);
            QVERIFY(config.machine.firmware == Firmware::Bios);
            QCOMPARE(config.memory.sizeMiB, 512);
            QCOMPARE(config.os, u"linux"_s);
            QVERIFY(config.disks.at(0).bus == DiskBus::Ide);
            QVERIFY(config.nics.at(0).model == NicModel::E1000);
            QCOMPARE(contentOf(QDir(*folder).filePath(config.disks.at(0).file)), m_content);
        }
        const QStringList before = inLocation();
        TaskControl control;
        control.cancelled = [] {
            return true;
        };
        QVERIFY(!VmImport::run(request(path(u"example.ova"_s), u"never"_s), control).has_value());
        QCOMPARE(inLocation(), before);
    }

    // COPY-11, COPY-14, COPY-16.
    void vmware()
    {
        const QByteArray text =
            "#!/usr/bin/vmware\r\n.encoding = \"UTF-8\"\r\nconfig.version = \"8\"\r\nvirtualHW.version = \"19\"\r\n"
            "displayName = \"Büro PC (test)\"\r\nannotation = \"One|0ATwo |22x|22\"\r\nguestOS = \"windows9-64\"\r\n"
            "memsize = \"4096\"\r\nnumvcpus = \"4\"\r\nfirmware = \"efi\"\r\nuefi.secureBoot.enabled = \"TRUE\"\r\n"
            "scsi0.present = \"TRUE\"\r\nscsi0.virtualDev = \"lsilogic\"\r\nscsi0:0.present = \"TRUE\"\r\n"
            "scsi0:0.fileName = \"C:\\Machines\\split.vmdk\"\r\nscsi0:1.present = \"FALSE\"\r\nscsi0:1.fileName = \"old.vmdk\"\r\n"
            "sata0:1.present = \"TRUE\"\r\nsata0:1.deviceType = \"cdrom-image\"\r\nsata0:1.fileName = \"/iso/x.iso\"\r\n"
            "nvme0:0.present = \"TRUE\"\r\nnvme0:0.fileName = \"second.vmdk\"\r\n"
            "ethernet0.present = \"TRUE\"\r\nethernet0.virtualDev = \"vmxnet3\"\r\nethernet0.connectionType = \"nat\"\r\n"
            "ethernet0.generatedAddress = \"00:0C:29:a1:b2:c3\"\r\n"
            "ethernet1.present = \"TRUE\"\r\nethernet1.virtualDev = \"e1000e\"\r\nethernet1.startConnected = \"FALSE\"\r\n"
            "ethernet2.present = \"TRUE\"\r\nethernet2.connectionType = \"custom\"\r\nethernet2.vnet = \"VMnet5\"\r\n"
            "sound.present = \"TRUE\"\r\nsound.virtualDev = \"hdaudio\"\r\nserial0.present = \"TRUE\"\r\nserial0.fileType = \"thinprint\"\r\n";
        const QString file = path(u"pc.vmx"_s);
        QVERIFY(convert(
            {u"convert"_s, u"-f"_s, u"raw"_s, u"-O"_s, u"vmdk"_s, u"-o"_s, u"subformat=twoGbMaxExtentSparse"_s, path(u"raw"_s), path(u"split.vmdk"_s)}));
        QVERIFY(QFileInfo::exists(path(u"split-s001.vmdk"_s)));
        QVERIFY(writeFileAtomic(file, text).has_value());

        const Result<ForeignVm> read = ForeignVm::fromVmx(text);
        QVERIFY2(read.has_value(), qPrintable(read ? QString() : read.error().fullText()));
        QCOMPARE(read->name, u"Büro PC (test)"_s);
        QCOMPARE(read->description, u"One\nTwo \"x\""_s);
        QVERIFY(read->secureBoot && read->localTime);
        QCOMPARE(read->serialPorts, 0);
        QCOMPARE(read->disks, (QList<ForeignVm::Disk>{{u"LsiLogic"_s, 0, 0, u"split.vmdk"_s}, {u"NVMe"_s, 0, 0, u"second.vmdk"_s}}));

        const Result<VmImport::Preview> preview = VmImport::inspect(file);
        QVERIFY2(preview.has_value(), qPrintable(preview ? QString() : preview.error().fullText()));
        const QString changed = preview->changed.join(u'\n');
        QVERIFY2(changed.contains(u"VirtIO"_s) && changed.contains(u"VMnet5 of VMware"_s), qPrintable(changed));

        const Result<QString> folder = VmImport::run(request(file));
        QVERIFY2(folder.has_value(), qPrintable(folder ? QString() : folder.error().fullText()));
        const VmConfig config = *VmStore::load(*folder);
        QCOMPARE(config.os, u"win10"_s);
        QVERIFY(config.machine.chipset == Chipset::Q35 && config.machine.firmware == Firmware::Uefi);
        QVERIFY(config.uefi->secureBoot);
        QCOMPARE(config.cpu.cores, 4);
        QCOMPARE(config.memory.sizeMiB, 4096);
        // It has a driver for SATA, and none for the card of VMware that does not exist here.
        QVERIFY(config.disks.at(0).bus == DiskBus::Sata);
        QVERIFY(config.disks.at(1).bus == DiskBus::Nvme);
        for (const DiskConfig &disk : config.disks) {
            QCOMPARE(contentOf(QDir(*folder).filePath(disk.file)), m_content);
        }
        QCOMPARE(config.nics.size(), 3);
        QCOMPARE(config.nics.at(0).mac, u"00:0c:29:a1:b2:c3"_s);
        QVERIFY(config.nics.at(0).model == NicModel::Vmxnet3);
        QVERIFY(config.nics.at(1).model == NicModel::E1000e && !config.nics.at(1).cable);
        QCOMPARE(config.cdroms.size(), 1);

        // An image that was not closed is said, and is still taken over.
        QFile part(path(u"split-s001.vmdk"_s));
        QVERIFY(part.open(QIODevice::ReadWrite) && part.seek(72) && part.putChar('\x01'));
        part.close();
        QVERIFY(VmImport::inspect(file)->changed.join(u' ').contains(u"split.vmdk was not closed properly"_s));

        // COPY-15, each time before anything is copied.
        const QStringList before = inLocation();
        const auto refuses = [this, &file](const QByteArray &with, const QString &reason) {
            const bool written = writeFileAtomic(file, with).has_value();
            const Result<VmImport::Preview> shown = VmImport::inspect(file);
            const Result<QString> made = VmImport::run(request(file, u"bad"_s));
            return written && !shown && !made && shown.error().fullText().contains(reason) && made.error().fullText().contains(reason);
        };
        QVERIFY(refuses(text + "checkpoint.vmState = \"pc.vmss\"\n", u"suspended"_s));
        QVERIFY(refuses(text + "encryption.data = \"abc\"\n", u"encrypted"_s));
        QVERIFY(refuses(QByteArray(text).replace("second.vmdk", "absent.vmdk"), u"absent.vmdk"_s));
        QVERIFY(refuses(QByteArray(text).replace("second.vmdk", "..\\\\.."), u"does not exist"_s));
        QVERIFY(refuses("displayName = \"x\"\n", u"does not describe"_s));
        QVERIFY(QDir().mkpath(path(u"second.vmdk.lck"_s)) && writeFileAtomic(path(u"second.vmdk.lck/M1.lck"_s), "x").has_value());
        QVERIFY(refuses(text, u"still uses"_s));
        QVERIFY(QDir(path(u"second.vmdk.lck"_s)).removeRecursively());
        // A snapshot: the disk has only what changed.
        QVERIFY(convert({u"create"_s, u"-f"_s, u"vmdk"_s, u"-F"_s, u"vmdk"_s, u"-b"_s, path(u"second.vmdk"_s), path(u"second-000001.vmdk"_s)}));
        QVERIFY(refuses(QByteArray(text).replace("second.vmdk", "second-000001.vmdk"), u"only the differences"_s));
        QCOMPARE(inLocation(), before);
    }

    // COPY-17.
    void ovfOfVmware()
    {
        const QByteArray text = example(u"vmware.ovf"_s);
        writeTar(path(u"vmware.ova"_s), {{u"vmware.ovf"_s, text}, {u"first.vmdk"_s, *readFileLimited(path(u"first.vmdk"_s), 64LL * 1024 * 1024)}});
        const Result<QString> folder = VmImport::run(request(path(u"vmware.ova"_s)));
        QVERIFY2(folder.has_value(), qPrintable(folder ? QString() : folder.error().fullText()));
        const VmConfig config = *VmStore::load(*folder);
        QCOMPARE(config.name, u"File-server"_s);
        QCOMPARE(config.os, u"win2k16"_s);
        QCOMPARE(config.cpu.cores, 2);
        QCOMPARE(config.memory.sizeMiB, 2048);
        QVERIFY(config.machine.chipset == Chipset::Q35 && config.uefi && config.uefi->secureBoot);
        QVERIFY(config.disks.at(0).bus == DiskBus::LsiSas);
        QVERIFY(config.nics.at(0).model == NicModel::Vmxnet3);
        QCOMPARE(config.cdroms.size(), 1);
        QCOMPARE(contentOf(QDir(*folder).filePath(config.disks.at(0).file)), m_content);
    }

    // The names that VMware has for systems.
    void manyDisks()
    {
        // Notes with line breaks of Microsoft Windows, a unit that only newer versions have, and more disks than ports.
        QByteArray text =
            "config.version = \"8\"\nvirtualHW.version = \"19\"\ndisplayName = \"many\"\nguestOS = \"windows9-64\"\n"
            "annotation = \"One|0D|0ATwo|07\"\nmemsize = \"1024\"\nscsi0.virtualDev = \"lsilogic\"\n"
            "sata0:0.present = \"TRUE\"\nsata0:0.deviceType = \"cdrom-raw\"\n";
        for (const int unit : {0, 1, 2, 3, 4, 5, 20}) {
            text += "scsi0:" + QByteArray::number(unit) + ".present = \"TRUE\"\nscsi0:" + QByteArray::number(unit) + ".fileName = \"first.vmdk\"\n";
        }
        const Result<ForeignVm> read = ForeignVm::fromVmx(text);
        QVERIFY(read && read->disks.size() == 7);
        QCOMPARE(read->disks.constLast().device, 20);
        QVERIFY(writeFileAtomic(path(u"many.vmx"_s), text).has_value());
        const Result<VmImport::Preview> preview = VmImport::inspect(path(u"many.vmx"_s));
        QVERIFY2(preview.has_value(), qPrintable(preview ? QString() : preview.error().fullText()));
        QCOMPARE(preview->changed.filter(u"no free port"_s).size(), 2);
        const Result<QString> folder = VmImport::run(request(path(u"many.vmx"_s)));
        QVERIFY2(folder.has_value(), qPrintable(folder ? QString() : folder.error().fullText()));
        const VmConfig config = *VmStore::load(*folder);
        QCOMPARE(config.description, u"One\nTwo"_s);
        QCOMPARE(config.cdroms.size(), 1);
        QCOMPARE(std::ranges::count(config.disks, DiskBus::Sata, &DiskConfig::bus), 5);
        QCOMPARE(std::ranges::count(config.disks, DiskBus::LsiSas, &DiskConfig::bus), 2);

        // More than fit anywhere are refused before the first is copied.
        for (int unit = 21; unit < 64; ++unit) {
            text += "scsi0:" + QByteArray::number(unit) + ".present = \"TRUE\"\nscsi0:" + QByteArray::number(unit) + ".fileName = \"first.vmdk\"\n";
        }
        QVERIFY(writeFileAtomic(path(u"many.vmx"_s), text).has_value());
        const Result<VmImport::Preview> refused = VmImport::inspect(path(u"many.vmx"_s));
        QVERIFY(!refused && refused.error().fullText().contains(u"more disks than fit"_s));
        QVERIFY(!VmImport::run(request(path(u"many.vmx"_s), u"toomany"_s)).has_value());
    }

    // A link could bring in a file of the user that has nothing to do with the machine.
    void linksAreRefused()
    {
        const QString folder = path(u"linked"_s);
        QVERIFY(QDir().mkpath(folder) && QDir().mkpath(path(u"private"_s)));
        QVERIFY(QFile::copy(path(u"first.vmdk"_s), path(u"private/disk.vmdk"_s)));
        QVERIFY(QFile::link(path(u"private/disk.vmdk"_s), folder + u"/first.vmdk"_s));
        QVERIFY(QFile::link(path(u"private"_s), folder + u"/inside"_s));
        const QByteArray vmx =
            "virtualHW.version = \"19\"\ndisplayName = \"x\"\nguestOS = \"debian12-64\"\nmemsize = \"1024\"\n"
            "sata0:0.present = \"TRUE\"\nsata0:0.fileName = \"first.vmdk\"\n";
        QByteArray vbox = example(u"example.vbox"_s);
        vbox.replace("first.vdi", "inside/disk.vmdk").replace("second.vmdk", "inside/disk.vmdk");
        for (const auto &[name, text] : QList<std::pair<QString, QByteArray>>{{u"a.vmx"_s, vmx}, {u"a.ovf"_s, example(u"vmware.ovf"_s)}, {u"a.vbox"_s, vbox}}) {
            const QString file = folder + u'/' + name;
            QVERIFY(writeFileAtomic(file, text).has_value());
            const Result<VmImport::Preview> shown = VmImport::inspect(file);
            QVERIFY2(!shown && shown.error().fullText().contains(u"is a link"_s), qPrintable(name + (shown ? QString() : shown.error().fullText())));
            QVERIFY(!VmImport::run(request(file, u"linked-vm"_s)).has_value());
        }
        // The folder itself may be reached through a link.
        QVERIFY(QFile::remove(folder + u"/first.vmdk"_s) && QFile::copy(path(u"first.vmdk"_s), folder + u"/first.vmdk"_s));
        QVERIFY(QFile::link(folder, path(u"way"_s)));
        QVERIFY(VmImport::inspect(path(u"way/a.vmx"_s)).has_value());
    }

    void systemsOfVmware()
    {
        const QHash<QByteArray, QString> expected{
            {"windows11-64", u"win11"_s},
            {"windows2019srvNext-64", u"win2k22"_s},
            {"windows9srv-64", u"win2k16"_s},
            {"windows2019srvNext_64Guest", u"win2k22"_s},
            {"windows7Server64Guest", u"win2k8r2"_s},
            {"debian12_64Guest", u"debian12"_s},
            {"winXPPro", u"winxp"_s},
            {"winNetEnterprise-64", u"win2k3"_s},
            {"debian12-64", u"debian12"_s},
            {"other5xLinux-64", u"linux"_s},
            {"ubuntu-64", u"linux"_s},
            {"freebsd12-64", u"bsd"_s},
        };
        const QList<OsEntry> systems = OsList::all();
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            const Result<ForeignVm> vm = ForeignVm::fromVmx("config.version = \"8\"\nguestOS = \"" + it.key() + "\"\n");
            QVERIFY(vm.has_value());
            if (std::ranges::contains(systems, it.value(), &OsEntry::id)) {
                QCOMPARE(VmImport::systemFor(vm->osType, systems), it.value());
            }
        }
    }

    static InventedHyperV::Entries hyperVMachine(int generation)
    {
        const bool second = generation == 2;
        const QString controller = second ? u"_aaaaaaaa-0000-4000-8000-000000000001_"_s : u"_83f8638b-8dca-4152-9eda-2ca8b33039b4_"_s;
        InventedHyperV::Entries entries{
            {u"properties/name"_s, u"Print server"_s},
            {u"properties/notes"_s, QString(u"Long "_s).repeated(400)},
            {u"properties/subtype"_s, second ? 1 : 0},
            {u"settings/processors/count"_s, 2},
            {u"settings/memory/bank/size"_s, 2048},
            {u"manifest/size"_s, 3},
            {u"manifest/vdev001/device"_s, second ? u"d422512d-2bf2-4752-809d-7b82b5fcb1b4"_s : u"83f8638b-8dca-4152-9eda-2ca8b33039b4"_s},
            {u"manifest/vdev001/instance"_s, controller.sliced(1).chopped(1)},
            {u"manifest/vdev002/device"_s, u"2fc216b0-d2e2-4967-9b6d-b8a5c9ca2778"_s},
            {u"manifest/vdev002/instance"_s, u"BBBBBBBB-0000-4000-8000-000000000002"_s},
            {u"manifest/vdev003/device"_s, u"ac6b8dc1-3257-4a70-b1b2-a9c9215659ad"_s},
            {u"manifest/vdev003/instance"_s, u"ac6b8dc1-3257-4a70-b1b2-a9c9215659ad"_s},
            {controller + u"/controller0/drive0/pathname"_s, u"D:\\Hyper-V\\Print server\\Virtual Hard Disks\\print.vhdx"_s},
            {controller + u"/controller0/drive0/type"_s, u"VHD"_s},
            {controller + u"/controller0/drive1/pathname"_s, QString()},
            {controller + u"/controller0/drive1/type"_s, u"ISO"_s},
            {u"_bbbbbbbb-0000-4000-8000-000000000002_/MacAddress"_s, u"00-15-5D-01-02-03"_s},
            {u"_bbbbbbbb-0000-4000-8000-000000000002_/Connection/AltSwitchName"_s, u"Office"_s},
        };
        if (second) {
            entries.append({u"_ac6b8dc1-3257-4a70-b1b2-a9c9215659ad_/secure_boot_enabled"_s, true});
        }
        return entries;
    }

    // COPY-12, COPY-13.
    void hyperV()
    {
        const QString machines = path(u"export/Virtual Machines"_s);
        const QString disks = path(u"export/Virtual Hard Disks"_s);
        QVERIFY(QDir().mkpath(machines) && QDir().mkpath(disks));
        QVERIFY(convert({u"convert"_s, u"-f"_s, u"raw"_s, u"-O"_s, u"vhdx"_s, path(u"raw"_s), disks + u"/print.vhdx"_s}));
        const QString file = machines + u"/11111111-0000-4000-8000-000000000001"_s;
        int made = 0;
        for (const int generation : {1, 2}) {
            for (const QString &suffix : {u".vmcx"_s, u".xml"_s}) {
                const InventedHyperV::Entries entries = hyperVMachine(generation);
                const QByteArray data = suffix == ".xml"_L1 ? InventedHyperV::xml(entries) : InventedHyperV::binary(entries);
                QVERIFY(writeFileAtomic(file + suffix, data).has_value());
                const Result<VmImport::Preview> preview = VmImport::inspect(file + suffix);
                QVERIFY2(preview.has_value(), qPrintable(suffix + (preview ? QString() : preview.error().fullText())));
                QVERIFY(preview->changed.constFirst().contains(u"does not say what is installed"_s));
                QCOMPARE(preview->leftOut.join(u' ').contains(u"BitLocker"_s), generation == 2);

                // The folder of the export will do as well.
                const Result<QString> folder = VmImport::run(request(path(u"export"_s), u"hv%1"_s.arg(++made)));
                QVERIFY2(folder.has_value(), qPrintable(folder ? QString() : folder.error().fullText()));
                const VmConfig config = *VmStore::load(*folder);
                QVERIFY(config.description.startsWith("Long Long"_L1) && config.description.size() > 1500);
                QCOMPARE(config.cpu.cores, 2);
                QCOMPARE(config.memory.sizeMiB, 2048);
                QCOMPARE(config.cdroms.size(), 1);
                QVERIFY(config.machine.firmware == (generation == 2 ? Firmware::Uefi : Firmware::Bios));
                QVERIFY(config.disks.at(0).bus == (generation == 2 ? DiskBus::Sata : DiskBus::Ide));
                QCOMPARE(config.uefi && config.uefi->secureBoot, generation == 2);
                QCOMPARE(contentOf(QDir(*folder).filePath(config.disks.at(0).file)), m_content);
                QCOMPARE(config.nics.size(), 1);
                QCOMPARE(VmStore::load(*folder)->nics.at(0).mac.first(8), made == 1 ? u"00:15:5d"_s : config.nics.at(0).mac.first(8));
                QVERIFY(QFile::remove(file + suffix));
            }
        }

        // As in real files of Windows Server 2025: older network cards, a VLAN and a TPM have places of their own.
        const auto shown = [](const InventedHyperV::Entries &entries) {
            const Result<HyperVTree> tree = HyperVTree::fromVmcx(InventedHyperV::binary(entries));
            return tree ? ForeignVm::fromHyperV(*tree) : Result<ForeignVm>(fail(tree.error()));
        };
        const QString old = u"_cccccccc-0000-4000-8000-000000000003_/ethernet_card"_s;
        InventedHyperV::Entries first = hyperVMachine(1);
        first[5].second = 4;
        first.append({{u"manifest/vdev004/device"_s, u"cccccccc-0000-4000-8000-000000000003"_s},
                      {u"manifest/vdev004/instance"_s, u"cccccccc-0000-4000-8000-000000000003"_s},
                      {old + u"0/is_attached"_s, true},
                      {old + u"0/isconnected"_s, false},
                      {old + u"0/mac_address"_s, QString()},
                      {old + u"0/connection/altswitchname"_s, QString()},
                      {old + u"1/is_attached"_s, true},
                      {old + u"1/mac_address"_s, u"00-15-5D-01-02-04"_s},
                      {old + u"1/connection/altswitchname"_s, u"Workshop"_s},
                      {old + u"2/is_attached"_s, false},
                      {old + u"2/mac_address"_s, QString()}});
        const Result<ForeignVm> withOld = shown(first);
        QVERIFY2(withOld.has_value(), qPrintable(withOld ? QString() : withOld.error().fullText()));
        QCOMPARE(withOld->nics.size(), 3);
        QCOMPARE(withOld->nics.at(0).network, u"Office"_s);
        QVERIFY(withOld->nics.at(1).link == ForeignVm::Link::None && withOld->nics.at(1).mac.isEmpty());
        QVERIFY(withOld->nics.at(2).link == ForeignVm::Link::Bridged && withOld->nics.at(2).network == "Workshop"_L1);
        QCOMPARE(withOld->nics.at(2).mac, u"00155D010204"_s);
        QVERIFY(!withOld->tpm && !withOld->isTpmUnknown && !withOld->nics.at(0).hasVlan);

        InventedHyperV::Entries later = hyperVMachine(2);
        later.append({{u"properties/version"_s, 0x0c00},
                      {u"_bbbbbbbb-0000-4000-8000-000000000002_/Connection/Feature_952C5004-4465-451C-8CB8-FA9AB382B773/Flags"_s, 0}});
        QVERIFY(!shown(later)->tpm && !shown(later)->isTpmUnknown && shown(later)->nics.at(0).hasVlan);
        later.append({u"security/settings/tpm_enabled"_s, true});
        QVERIFY(shown(later)->tpm && !shown(later)->isTpmUnknown);
        QVERIFY(writeFileAtomic(file + u".vmcx"_s, InventedHyperV::binary(later)).has_value());
        const Result<VmImport::Preview> secured = VmImport::inspect(file + u".vmcx"_s);
        QVERIFY(secured && secured->leftOut.join(u' ').contains(u"VLAN"_s) && secured->changed.join(u' ').contains(u"empty TPM"_s));
        QVERIFY(!secured->leftOut.join(u' ').contains(u"BitLocker"_s));

        // COPY-15, and files that are damaged or not finished.
        const QStringList before = inLocation();
        const auto refuses = [this, &file](const QByteArray &data, const QString &reason) {
            const bool written = writeFileAtomic(file + u".vmcx"_s, data).has_value();
            const Result<VmImport::Preview> shown = VmImport::inspect(file + u".vmcx"_s);
            if (written && !shown && shown.error().fullText().contains(reason) && !VmImport::run(request(file + u".vmcx"_s, u"bad"_s))) {
                return true;
            }
            qWarning() << reason << (shown ? u"accepted"_s : shown.error().fullText());
            return false;
        };
        const auto with = [](qsizetype index, const QVariant &value) {
            InventedHyperV::Entries entries = hyperVMachine(1);
            entries[index].second = value;
            return InventedHyperV::binary(entries);
        };
        const QByteArray good = InventedHyperV::binary(hyperVMachine(1));
        QVERIFY(refuses(with(12, u"D:\\x\\print_1234.avhdx"_s), u"checkpoints"_s));
        QVERIFY(refuses(with(12, u"D:\\x\\absent.vhdx"_s), u"absent.vhdx"_s));
        QVERIFY(refuses(with(13, u"PhysicalDrive"_s), u"no file"_s));
        QVERIFY(refuses(with(0, QString()), u"does not describe"_s));
        QVERIFY(refuses(InventedHyperV::binary(hyperVMachine(1), 3), u"not finished writing"_s));
        QVERIFY(refuses(InventedHyperV::header(1, 0x500).repeated(2) + good.sliced(0x2000), u"unknown format"_s));
        QByteArray damaged = good;
        damaged[20] = 1;
        damaged[0x1000 + 20] = 1;
        QVERIFY(refuses(damaged, u"beginning of the file"_s));
        QVERIFY(refuses(good.first(0xc000), u"not where it should be"_s));
        // With one whole header it can still be read.
        damaged = good;
        damaged[20] = 1;
        QVERIFY(HyperVTree::fromVmcx(damaged).has_value());
        QVERIFY(!HyperVTree::fromXml("<!DOCTYPE configuration [<!ENTITY a \"b\">]><configuration/>").has_value());
        QVERIFY(!HyperVTree::fromXml("<configuration><a></configuration>").has_value());
        QVERIFY(!HyperVTree::fromXml(QByteArray("<configuration>") + QByteArray("<a>").repeated(100)).has_value());
        QCOMPARE(inLocation(), before);

        // Tables that lie over each other would cost gigabytes of memory.
        QByteArray heavy = good.first(0x2000) + QByteArray(4 * 1024 * 1024, '\0');
        // Every place in it is a table too, and names a thousand others.
        for (qsizetype entry = 0; 0x2008 + (entry + 1) * 18 <= heavy.size(); ++entry) {
            char *place = heavy.data() + 0x2008 + entry * 18;
            place[0] = 1;
            qToLittleEndian<quint64>(static_cast<quint64>(0x2000 + entry % 1000 * 18), place + 5);
            place[17] = 1;
        }
        // The highest byte of the number is also the mark that the entry under it is used.
        for (qsizetype table = 0; table < 1000; ++table) {
            qToLittleEndian<quint32>(0x01110001, heavy.data() + 0x2000 + table * 18);
            qToLittleEndian<quint32>(0x00ffffff, heavy.data() + 0x2004 + table * 18);
        }
        // The log stays where it is, behind the tables that count.
        const auto log = static_cast<qsizetype>(qFromLittleEndian<quint64>(good.constData() + 26));
        std::ranges::copy(good.sliced(log, 12), heavy.data() + log);
        const Result<HyperVTree> tooMuch = HyperVTree::fromVmcx(heavy);
        QVERIFY(!tooMuch && tooMuch.error().fullText().contains(u"too many entries"_s));

        // The disk next to the settings comes first, and one a folder higher is of another machine.
        const QString loose = path(u"loose/one"_s);
        QVERIFY(QDir().mkpath(loose));
        QVERIFY(QFile::copy(disks + u"/print.vhdx"_s, path(u"loose/print.vhdx"_s)));
        QVERIFY(writeFileAtomic(loose + u"/one.vmcx"_s, good).has_value());
        QVERIFY(!VmImport::inspect(loose + u"/one.vmcx"_s).has_value());
        QVERIFY(QFile::rename(path(u"loose/print.vhdx"_s), loose + u"/print.vhdx"_s));
        QVERIFY(VmImport::inspect(loose + u"/one.vmcx"_s).has_value());

        // Two machines in one folder: which one is up to the user.
        QVERIFY(writeFileAtomic(machines + u"/a.vmcx"_s, good).has_value());
        QVERIFY(!VmImport::inspect(path(u"export"_s)).has_value());
        QVERIFY(!VmImport::inspect(disks).has_value());
    }

    void systems()
    {
        const QList<OsEntry> systems = OsList::all();
        const auto isKnown = [&systems](const QString &id) {
            return std::ranges::contains(systems, id, &OsEntry::id);
        };
        const QHash<QString, QString> expected{
            {u"Windows11_64"_s, u"win11"_s},
            {u"Windows2022_64"_s, u"win2k22"_s},
            {u"Windows2003"_s, u"win2k3"_s},
            {u"WindowsXP_64"_s, u"winxp"_s},
            {u"Ubuntu24_LTS_64"_s, u"ubuntu24.04"_s},
            {u"Debian12_64"_s, u"debian12"_s},
            {u"Gentoo_64"_s, u"gentoo"_s},
            {u"ArchLinux_64"_s, u"archlinux"_s},
        };
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            if (isKnown(it.value())) {
                QCOMPARE(VmImport::systemFor(it.key(), systems), it.value());
            }
        }
        QCOMPARE(VmImport::systemFor(u"Linux26_64"_s, systems), u"linux"_s);
        QCOMPARE(VmImport::systemFor(u"WindowsNT_64"_s, systems), u"windows"_s);
        QCOMPARE(VmImport::systemFor(u"OS2Warp4"_s, systems), u"other"_s);
        QCOMPARE(VmImport::usableName(u"  ../ä b  "_s), u"b"_s);
        QCOMPARE(VmImport::usableName(u"///"_s), u"imported"_s);
    }

    // COPY-9: descriptions and archives that somebody made to do harm, and states that cannot be imported.
    void refused()
    {
        const QStringList before = inLocation();
        const QByteArray vbox = example(u"example.vbox"_s);
        const auto changed = [](QByteArray text, const char *from, const QByteArray &to) {
            const qsizetype size = text.size();
            text.replace(from, to);
            return size != text.size() ? text : QByteArray();
        };
        const auto fails = [this](const QString &name, const QByteArray &text) {
            return !text.isEmpty() && writeFileAtomic(path(name), text).has_value() && !VmImport::run(request(path(name), u"bad"_s)).has_value();
        };
        QVERIFY(fails(u"a.vbox"_s, changed(vbox, "<?xml version=\"1.0\"?>", "<?xml version=\"1.0\"?><!DOCTYPE x [<!ENTITY a \"b\">]>")));
        QVERIFY(fails(u"a.vbox"_s, changed(vbox, "OSType=", "stateFile=\"x.sav\" OSType=")));
        QVERIFY(
            fails(u"a.vbox"_s,
                  changed(vbox,
                          "type=\"Normal\"/>\n        <HardDisk uuid=\"{aaaaaaaa-0000-4000-8000-000000000002}\" location=\"second.vmdk\" format=\"VMDK\" "
                          "type=\"Normal\"/>",
                          "type=\"Normal\"><HardDisk uuid=\"{aaaaaaaa-0000-4000-8000-000000000002}\" location=\"second.vmdk\" format=\"VMDK\"/></HardDisk>")));
        QVERIFY(fails(u"a.vbox"_s, changed(vbox, "second.vmdk", "not-there.vmdk")));
        QVERIFY(fails(u"a.vbox"_s, vbox.first(vbox.size() / 2)));
        QVERIFY(fails(u"a.vbox"_s, "<VirtualBox/>"));
        QVERIFY(fails(u"a.vbox"_s, "nothing of the kind"));
        QVERIFY(!VmImport::run(request(path(u"absent.vbox"_s))).has_value());

        const QByteArray ovf = example(u"example.ovf"_s);
        for (const QByteArray name : {"../first.vmdk", "/etc/hostname", "http://example.com/first.vmdk", "..\\\\first.vmdk", ".first"}) {
            QVERIFY(fails(u"a.ovf"_s, changed(ovf, "first.vmdk", name)));
        }
        QVERIFY(fails(u"a.ovf"_s, changed(ovf, "ovf:href=", "ovf:compression=\"gzip\" ovf:href=")));
        QVERIFY(fails(u"a.ovf"_s, changed(ovf, "</Envelope>", "<VirtualSystem ovf:id=\"two\"/></Envelope>")));

        // An archive without its disk, one that does not begin with the description, and one in which the
        // disk takes its content from a file of this computer.
        writeTar(path(u"bad.ova"_s), {{u"a.ovf"_s, ovf}});
        QVERIFY(!VmImport::run(request(path(u"bad.ova"_s), u"bad"_s)).has_value());
        writeTar(path(u"bad.ova"_s), {{u"first.vmdk"_s, "x"}, {u"a.ovf"_s, ovf}});
        QVERIFY(!VmImport::run(request(path(u"bad.ova"_s), u"bad"_s)).has_value());
        const QString overlay = path(u"overlay"_s);
        QVERIFY(QemuImg::createOverlay(Paths::qemuImgBinary(), overlay, path(u"raw"_s), u"raw"_s, m_content.size()).has_value());
        writeTar(path(u"bad.ova"_s), {{u"a.ovf"_s, ovf}, {u"first.vmdk"_s, *readFileLimited(overlay, 1024LL * 1024)}});
        QVERIFY(!VmImport::run(request(path(u"bad.ova"_s), u"bad"_s)).has_value());
        writeTar(path(u"bad.ova"_s),
                 {{u"a.ovf"_s, ovf},
                  {u"first.vmdk"_s,
                   "# Disk DescriptorFile\nversion=1\nCID=fffffffe\nparentCID=ffffffff\ncreateType=\"monolithicFlat\"\nRW 8 FLAT \"/etc/hostname\" 0\n"}});
        QVERIFY(!VmImport::run(request(path(u"bad.ova"_s), u"bad"_s)).has_value());
        QCOMPARE(inLocation(), before);
    }
};

QTEST_GUILESS_MAIN(ImportTest)

#include "importtest.moc"
