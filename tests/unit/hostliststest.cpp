// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/hostuse.h"
#include "host/physicaldisks.h"
#include "host/usbdevices.h"
#include "host/diskaccess.h"
#include "inventedhost.h"
#include "inventedudisks.h"
#include "lifecycle/usbcontrol.h"
#include "testsupport.h"

#include <QTemporaryDir>
#include <QTest>

#include <unistd.h>

using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;
using namespace Qt::StringLiterals;

/// The lists of this computer, with an invented one (TST-31).
class HostListsTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;

    HostUse::Source source()
    {
        qputenv("PLASMA_VM_HOST_ROOT", m_dir.path().toUtf8());
        return HostUse::thisComputer();
    }

    const PhysicalDisks::Disk disk(const QString &name)
    {
        const QList<PhysicalDisks::Disk> disks = PhysicalDisks::read(source());
        const auto found = std::ranges::find(disks, name, &PhysicalDisks::Disk::name);
        return found == disks.end() ? PhysicalDisks::Disk{} : *found;
    }

private Q_SLOTS:
    void init()
    {
        m_dir = QTemporaryDir();
        QVERIFY(m_dir.isValid());
    }

    void cleanupTestCase()
    {
        qunsetenv("PLASMA_VM_HOST_ROOT");
    }

    void mountsAndSwaps()
    {
        const QByteArray text = "22 1 259:3 / / rw,noatime shared:1 - ext4 /dev/root rw\n"
                                "30 22 8:1 / /run/media/My\\040disk\\134x rw - vfat /dev/sda1 rw\n"
                                "31 22 0:40 /@ /home rw shared:3 master:4 - btrfs /dev/sdb2 rw\n"
                                "nonsense\n\n1 2 3 4 5 6 -\n1 2 34 4 5 6 - a b c\n";
        const QList<HostUse::Mount> mounts = HostUse::parseMounts(text);
        QCOMPARE(mounts.size(), 3);
        QCOMPARE(mounts.at(1), (HostUse::Mount{u"8:1"_s, u"/dev/sda1"_s, u"/run/media/My disk\\x"_s, u"vfat"_s}));
        QCOMPARE(mounts.at(2).source, u"/dev/sdb2"_s);
        QCOMPARE(HostUse::parseSwaps("Filename\tType\n/dev/sda2 partition 1 2 3\n/swap\\040file file 1 2 3\n/\n"), (QStringList{u"/dev/sda2"_s, u"/swap file"_s}));
    }

    // USB-1, USB-6: hubs and interfaces are left out, and what a device is comes from its interfaces.
    void usbList()
    {
        const InventedHost host(m_dir.path());
        host.addUsb(u"1-1"_s, {{u"bDeviceClass"_s, "09"}});
        host.addUsb(u"1-1.4"_s, {{u"manufacturer"_s, "Example  Corp\x1b[31m"}, {u"product"_s, "Keyboard"}, {u"serial"_s, "A1"}, {u"speed"_s, "1.5"}, {u"devnum"_s, "7"}, {u"1.0/bInterfaceClass"_s, "03"}, {u"1.0/bInterfaceSubClass"_s, "01"}, {u"1.0/bInterfaceProtocol"_s, "01"}});
        host.addUsb(u"2-3"_s, {{u"idVendor"_s, "zz"}});
        host.addUsb(u"2-4"_s, {{u"product"_s, "Net"}, {u"1.0/bInterfaceClass"_s, "ff"}, {u"1.0/net/eth0/address"_s, "x"}});
        QDir(m_dir.path()).mkpath(u"sys/bus/usb/devices/usb1"_s);
        const QList<UsbDevices::Device> devices = UsbDevices::read(source());
        QCOMPARE(devices.size(), 2);
        const UsbDevices::Device &keyboard = devices.at(0);
        QCOMPARE(keyboard.port, u"1-1.4"_s);
        QCOMPARE(keyboard.bus, 1);
        QCOMPARE(keyboard.address, 7);
        QCOMPARE(UsbDevices::title(keyboard), u"Example Corp [31m Keyboard"_s);
        QCOMPARE(keyboard.node, m_dir.filePath(u"dev/bus/usb/001/007"_s));
        QCOMPARE(UsbDevices::find(devices, u"1-1.4"_s)->address, 7);
        QCOMPARE(UsbDevices::find(devices, u"1234:0001"_s).error().code, ErrorCode::Usage);
        QCOMPARE(UsbDevices::find(devices, u"9-9"_s).error().code, ErrorCode::NotFound);
        QCOMPARE(keyboard.roles, QList{UsbDevices::Role::Keyboard});
        QVERIFY(!UsbDevices::consequence(keyboard).isEmpty());
        QCOMPARE(devices.at(1).roles, QList{UsbDevices::Role::Network});
        // USB-9.
        QVERIFY(!UsbDevices::speedProblem(keyboard, UsbController::Ehci).isEmpty());
        QVERIFY(UsbDevices::speedProblem(keyboard, UsbController::Uhci).isEmpty());
        QVERIFY(!UsbDevices::speedProblem(devices.at(1), UsbController::Uhci).isEmpty());
        QVERIFY(UsbDevices::speedProblem(devices.at(1), UsbController::Xhci).isEmpty());
    }

    // USB-11: what a driver of the kernel has is left to QEMU, and what a program has is taken from it.
    void usbHeldByPrograms()
    {
        const InventedHost host(m_dir.path());
        host.addUsb(u"1-2"_s,
                    {{u"product"_s, "Key"}, {u"1.0/bInterfaceNumber"_s, "00"}, {u"1.1/bInterfaceNumber"_s, "01"}, {u"1.2/bInterfaceNumber"_s, "0a"}, {u"1.3/other"_s, "x"}});
        const UsbDevices::Device key = *UsbDevices::find(UsbDevices::read(source()), u"1-2"_s);
        const auto drive = [this, &key](const QString &interface, const QString &driver) {
            QVERIFY(QFile::link(u"/nonexistent/drivers/"_s + driver, m_dir.path() + key.path + u"/1-2:1."_s + interface + u"/driver"_s));
        };
        drive(u"0"_s, u"usbhid"_s);
        drive(u"2"_s, u"usbfs"_s);
        QCOMPARE(UsbDevices::interfacesOfPrograms(key, source()), (QList<int>{1, 10}));
        QVERIFY(!UsbDevices::openForGuest(key, source()).has_value());
        // An ordinary file knows nothing of USB, which is no reason to give up.
        host.write(u"dev/bus/usb/001/005"_s, {});
        const Result<int> file = UsbDevices::openForGuest(key, source());
        QVERIFY(file.has_value());
        ::close(*file);
    }

    // USB-2.
    void usbChoice()
    {
        const InventedHost host(m_dir.path());
        host.addUsb(u"1-1"_s, {{u"product"_s, "Stick"}, {u"serial"_s, "A1"}});
        host.addUsb(u"1-2"_s, {{u"product"_s, "Stick"}, {u"serial"_s, "A2"}});
        const QList<UsbDevices::Device> devices = UsbDevices::read(source());
        QCOMPARE(devices.size(), 2);
        const UsbDeviceConfig itself = UsbDevices::choice(devices.at(0), UsbMatch::Device);
        QVERIFY(UsbDevices::matches(itself, devices.at(0)) && !UsbDevices::matches(itself, devices.at(1)));
        UsbDeviceConfig anySerial = itself;
        anySerial.serial.clear();
        QVERIFY(UsbDevices::matches(anySerial, devices.at(1)));
        const UsbDeviceConfig port = UsbDevices::choice(devices.at(1), UsbMatch::Port);
        QCOMPARE(port.port, u"1-2"_s);
        QVERIFY(port.vendorId.isEmpty() && UsbDevices::matches(port, devices.at(1)) && !UsbDevices::matches(port, devices.at(0)));
    }

    // USB-3, USB-4: what the watcher does when something is plugged in or out.
    void usbChanges()
    {
        using UsbControl::changes;
        const auto device = [](const QString &port, int address, const QString &serial) {
            UsbDevices::Device made;
            made.port = port;
            made.node = u"/dev/bus/usb/001/%1"_s.arg(address);
            made.vendorId = u"1234"_s;
            made.productId = u"0001"_s;
            made.serial = serial;
            return made;
        };
        const UsbDeviceConfig any{u"usbdev0"_s, UsbMatch::Device, u"1234"_s, u"0001"_s, {}, {}, {}};
        const UsbDeviceConfig port{u"usbdev1"_s, UsbMatch::Port, {}, {}, {}, u"1-2"_s, {}};
        const UsbDevices::Device first = device(u"1-1"_s, 5, u"A"_s);
        const UsbDevices::Device second = device(u"1-2"_s, 6, u"B"_s);
        UsbControl::State state;

        QVERIFY(changes({any, port}, {}, state).add.isEmpty());
        UsbControl::Changes now = changes({any, port}, {first, second}, state);
        QCOMPARE(now.add.size(), 2);
        QCOMPARE(now.add.at(0).first.port, u"1-1"_s);
        QCOMPARE(now.add.at(1).second, u"usbdev1"_s);
        // One device is never given twice.
        QCOMPARE(changes({any, port}, {second}, state).add.size(), 1);

        state.devices = {{u"usbhost0"_s, u"1-1"_s, first.node, u"x"_s, 4, u"usbdev0"_s}, {u"usbhost1"_s, u"1-3"_s, u"/dev/bus/usb/001/9"_s, u"y"_s, 3, {}}};
        now = changes({any}, {first, device(u"1-3"_s, 9, {})}, state);
        QVERIFY(now.add.isEmpty() && now.remove.isEmpty());
        // Unplugged and plugged in again: the same port, but another file.
        now = changes({any}, {device(u"1-1"_s, 7, u"A"_s)}, state);
        QCOMPARE(now.remove, (QStringList{u"usbhost0"_s, u"usbhost1"_s}));
        QCOMPARE(now.add.size(), 1);
        // Connected by hand, and then it came into the settings.
        now = changes({any, port}, {first, device(u"1-3"_s, 9, {})}, state);
        QVERIFY(now.link.isEmpty());
        const UsbDeviceConfig later{u"usbdev2"_s, UsbMatch::Port, {}, {}, {}, u"1-3"_s, {}};
        now = changes({any, later}, {first, device(u"1-3"_s, 9, {})}, state);
        QVERIFY(now.add.isEmpty() && now.remove.isEmpty());
        QCOMPARE(now.link, (QList<std::pair<QString, QString>>{{u"usbhost1"_s, u"usbdev2"_s}}));
        // Out of the settings: that one goes, and the one for now stays.
        now = changes({}, {first, device(u"1-3"_s, 9, {})}, state);
        QCOMPARE(now.remove, QStringList{u"usbhost0"_s});
        // Taken back by the user: not again until it was unplugged.
        state.devices.clear();
        state.released = {u"usbdev0"_s};
        now = changes({any}, {first}, state);
        QVERIFY(now.add.isEmpty() && now.released == state.released);
        QVERIFY(changes({any}, {}, state).released.isEmpty());

        state.vmName = u"a \"b\""_s;
        state.devices = {{u"usbhost0"_s, u"1-1"_s, first.node, u"x"_s, 4, u"usbdev0"_s}};
        state.problems = {{u"usbdev1"_s, u"no"_s}};
        QCOMPARE(*UsbControl::State::fromJson(state.toJson()), state);
        QVERIFY(!UsbControl::State::fromJson("{}").has_value());

        // USB-9: sticks have the low ports, devices the high ones.
        VmConfig config = sampleConfig();
        config.input.tablet = true;
        state.devices.clear();
        QCOMPARE(UsbControl::freePort(config, state), 4);
        state.devices = {{u"usbhost0"_s, {}, {}, {}, 4, {}}, {u"usbhost1"_s, {}, {}, {}, 3, {}}};
        QCOMPARE(UsbControl::freePort(config, state), 2);
        DiskConfig stick;
        stick.bus = DiskBus::Usb;
        stick.unit = 2;
        config.disks.append(stick);
        QCOMPARE(UsbControl::freePort(config, state), 0);
    }

    // PHY-2, PHY-5: what is opened is the disk that was chosen, and only that.
    void openPhysicalDisk()
    {
        const TestSupport::InventedHost host(m_dir.path());
        const QByteArray names = "ID_SERIAL_SHORT=77\nDEVLINKS=/dev/disk/by-id/ata-Example_77\n";
        host.addDisk(u"sdb"_s, "8:16", u"pci/ata1"_s, 1 << 20, names);
        TestSupport::InventedUdisks udisks;
        QVERIFY(udisks.works);
        qputenv("PLASMA_VM_HOST_ROOT", m_dir.path().toUtf8());
        qputenv("PLASMA_VM_UDISKS_BUS", udisks.address.toUtf8());
        const auto forget = qScopeGuard([] {
            qunsetenv("PLASMA_VM_HOST_ROOT");
            qunsetenv("PLASMA_VM_UDISKS_BUS");
            QDBusConnection::disconnectFromBus(u"plasma-vm-udisks"_s);
        });
        QVERIFY(HostUse::unitEnvironment().contains(u"PLASMA_VM_UDISKS_BUS="_s + udisks.address));
        const QString file = m_dir.filePath(u"disk"_s);
        QFile image(file);
        QVERIFY(image.open(QIODevice::WriteOnly) && image.resize(1 << 20));
        image.close();

        PhysicalDiskFile disk{u"disk1"_s, u"/dev/disk/by-id/ata-Example_77"_s, false, {1 << 20, u"77"_s}, 120};
        udisks.answer(file);
        Result<int> opened = DiskAccess::open(disk);
        QVERIFY2(opened.has_value(), qPrintable(opened ? QString() : opened.error().fullText()));
        QCOMPARE(::fcntl(*opened, F_GETFL) & O_ACCMODE, O_RDWR);
        ::close(*opened);
        QCOMPARE(udisks.calls(), (QStringList{u"/dev/disk/by-id/ata-Example_77"_s, u"rw "_s + QString::number(O_EXCL)}));

        udisks.answer(file);
        disk.readOnly = true;
        opened = DiskAccess::open(disk);
        QVERIFY(opened.has_value());
        QCOMPARE(::fcntl(*opened, F_GETFL) & O_ACCMODE, O_RDONLY);
        ::close(*opened);

        // The cache modes without the memory of this computer need a file that was opened that way.
        udisks.answer(file);
        disk.direct = true;
        opened = DiskAccess::open(disk);
        QCOMPARE(udisks.calls().last(), u"r "_s + QString::number(O_EXCL | O_DIRECT));
        if (opened) {
            ::close(*opened);
        }
        disk.direct = false;

        // No password.
        udisks.answer(file, u"org.freedesktop.UDisks2.Error.NotAuthorizedDismissed"_s);
        opened = DiskAccess::open(disk);
        QVERIFY(!opened && opened.error().message.contains(u"password"_s));
        udisks.answer(file, u"org.freedesktop.UDisks2.Error.Failed"_s);
        opened = DiskAccess::open(disk);
        QVERIFY(!opened && opened.error().message.contains(u"in use"_s));

        // Another size, or another disk under the same name.
        QVERIFY(QFile::resize(file, 1 << 19));
        udisks.answer(file);
        QVERIFY(!DiskAccess::open(disk));
        QVERIFY(QFile::resize(file, 1 << 20));
        disk.identity.serial = u"78"_s;
        QVERIFY(!DiskAccess::open(disk));
        // What is open must be a disk when the computer is not an invented one.
        disk.identity.serial = u"77"_s;
        qunsetenv("PLASMA_VM_HOST_ROOT");
        QVERIFY(!DiskAccess::open(disk));
    }

    // USB-5: a mounted stick, also one behind a hub, is refused with the place.
    void usbInUse()
    {
        const InventedHost host(m_dir.path());
        host.addUsb(u"1-1"_s, {{u"product"_s, "Stick"}});
        host.addUsb(u"1-10"_s, {{u"product"_s, "Other stick"}});
        const QString below = InventedHost::usbFolder(u"1-1"_s).section(u'/', 2) + u"/1-1:1.0/host0/target0:0:0/0:0:0:0"_s;
        host.addDisk(u"sda"_s, "8:0", below, 1 << 30, {});
        host.addPartition(u"sda"_s, u"sda1"_s, "8:1", 1 << 29, {});
        const QList<UsbDevices::Device> devices = UsbDevices::read(source());
        QCOMPARE(devices.size(), 2);
        QVERIFY(UsbDevices::inUse(devices.at(0), HostUse::read(source())).isEmpty());
        host.mount("8:1", "/dev/sda1", "/run/media/user/STICK");
        const QString reason = UsbDevices::inUse(devices.at(0), HostUse::read(source()));
        QVERIFY2(reason.contains(u"/run/media/user/STICK"_s), qPrintable(reason));
        QVERIFY(UsbDevices::inUse(devices.at(1), HostUse::read(source())).isEmpty());
    }

    // PHY-3: every way in which this computer can use a disk.
    void disksInUse()
    {
        const InventedHost host(m_dir.path());
        const auto add = [&host](const QString &name, int minor) {
            host.addDisk(name, "8:" + QByteArray::number(minor), u"pci/ata1/"_s + name, 1LL << 40, "DEVLINKS=/dev/disk/by-id/ata-" + name.toUtf8() + "\n");
            host.addPartition(name, name + u'1', "8:" + QByteArray::number(minor + 1), 1LL << 39, "ID_FS_TYPE=ext4\nID_FS_LABEL=Data\n");
        };
        add(u"sda"_s, 0);
        add(u"sdb"_s, 16);
        add(u"sdc"_s, 32);
        add(u"sdd"_s, 48);
        add(u"sde"_s, 64);
        add(u"sdf"_s, 80);
        add(u"sdg"_s, 96);
        host.mount("8:1", "/dev/root", "/");
        host.write(u"proc/swaps"_s, "Filename Type\n/dev/sdb1 partition 1 2 3\n");
        host.addMapper(u"dm-0"_s, "253:0", u"sdc1"_s, "secret");
        host.mount("253:0", "/dev/mapper/secret", "/home");
        host.addMapper(u"dm-1"_s, "253:1", u"sdd1"_s, "open");
        host.mount("0:44", "/dev/sde1", "/data");
        QDir(m_dir.path()).mkpath(u"sys/fs/btrfs/1234/devices/sdf1"_s);
        QCOMPARE(disk(u"sda"_s).uses, QStringList{u"mounted at /"_s});
        QCOMPARE(disk(u"sdb"_s).uses, QStringList{u"swap space of this computer"_s});
        QCOMPARE(disk(u"sdc"_s).uses, QStringList{u"mounted at /home"_s});
        QVERIFY(disk(u"sdd"_s).uses.value(0).contains(u"open"_s));
        QCOMPARE(disk(u"sde"_s).uses, QStringList{u"mounted at /data"_s});
        QCOMPARE(disk(u"sdf"_s).uses.size(), 1);
        QVERIFY(disk(u"sdg"_s).uses.isEmpty());
        QVERIFY(PhysicalDisks::problem(disk(u"sdg"_s)).isEmpty());
        QVERIFY(PhysicalDisks::problem(disk(u"sda"_s)).contains(u"mounted at /"_s));
        // A loop device on a partition, and file systems that do not name their disks.
        host.addDisk(u"loop5"_s, "7:5", u"virtual/block"_s, 1 << 20, {});
        host.write(u"sys/class/block/loop5/loop/backing_file"_s, "/dev/sdg1\n");
        QCOMPARE(disk(u"sdg"_s).uses, QStringList{u"in use by a loop device"_s});
        host.write(u"sys/class/block/loop5/loop/backing_file"_s, "/srv/image\n");
        QVERIFY(disk(u"sdg"_s).uses.isEmpty());
        host.write(u"udev/sdg1"_s, "ID_FS_TYPE=zfs_member\n");
        QVERIFY(disk(u"sdg"_s).uses.isEmpty());
        QDir(m_dir.path()).mkpath(u"proc/spl/kstat/zfs/tank"_s);
        QCOMPARE(disk(u"sdg"_s).uses, QStringList{u"part of a ZFS pool"_s});
        host.write(u"udev/sdg1"_s, "ID_FS_TYPE=bcachefs\n");
        QVERIFY(disk(u"sdg"_s).uses.isEmpty());
        host.write(u"proc/self/mountinfo"_s, "30 22 0:50 / /pool rw - bcachefs /dev/sdx1:/dev/sdg1 rw\n");
        QCOMPARE(disk(u"sdg"_s).uses.size(), 1);
        host.write(u"udev/sdg1"_s, "ID_FS_TYPE=ext4\nID_FS_LABEL=Data\n");
        QCOMPARE(disk(u"sdg"_s).contents, QStringList{u"ext4 \"Data\" (512.0 GiB)"_s});
    }

    // PHY-1, PHY-2: only real disks, with the name that says most.
    void diskList()
    {
        const InventedHost host(m_dir.path());
        host.addDisk(u"nvme0n1"_s, "259:0", u"pci/nvme/nvme0"_s, 500107862016, "ID_MODEL=Example_SSD\nID_SERIAL=Example_SSD_123\nID_SERIAL_SHORT=123\nDEVLINKS=/dev/disk/by-path/pci-1 /dev/disk/by-id/nvme-eui.0011 /dev/disk/by-id/nvme-Example_SSD_123\n");
        host.addDisk(u"sr0"_s, "11:0", u"pci/ata2"_s, 1 << 20, {});
        host.addDisk(u"sdz"_s, "65:0", u"pci/usb1/1-1/1-1:1.0"_s, 1 << 30, "ID_BUS=ata\n");
        host.addDisk(u"sdy"_s, "65:16", u"pci/ata3"_s, 0, {});
        host.addMapper(u"dm-3"_s, "253:3", u"sdz"_s, "x");
        const QList<PhysicalDisks::Disk> disks = PhysicalDisks::read(source());
        QCOMPARE(disks.size(), 2);
        const PhysicalDisks::Disk &ssd = disks.at(0);
        QCOMPARE(ssd.lastingName, u"/dev/disk/by-id/nvme-Example_SSD_123"_s);
        QCOMPARE(ssd.identity, (PhysicalDiskIdentity{500107862016, u"123"_s}));
        QCOMPARE(ssd.connection, u"NVMe"_s);
        QCOMPARE(PhysicalDisks::title(ssd), u"Example SSD (465.8 GiB)"_s);
        QCOMPARE(disks.at(1).connection, u"USB"_s);
        QCOMPARE(disks.at(1).model, u"Example"_s);
        QVERIFY(!PhysicalDisks::problem(disks.at(1)).isEmpty());

        // The check at every start.
        DiskConfig wanted;
        wanted.file = u"/dev/disk/by-id/nvme-eui.0011"_s;
        wanted.format = DiskFormat::Raw;
        wanted.physical = ssd.identity;
        QCOMPARE(PhysicalDisks::check(wanted, disks)->name, u"nvme0n1"_s);
        wanted.physical->sizeBytes += 512;
        QVERIFY(!PhysicalDisks::check(wanted, disks).has_value());
        wanted.physical = PhysicalDiskIdentity{ssd.identity.sizeBytes, u"124"_s};
        QVERIFY(!PhysicalDisks::check(wanted, disks).has_value());
        wanted.physical = ssd.identity;
        host.mount("259:0", "/dev/nvme0n1", "/mnt/x");
        const Result<PhysicalDisks::Disk> used = PhysicalDisks::check(wanted, PhysicalDisks::read(source()));
        QVERIFY(!used.has_value() && used.error().message.contains(u"/mnt/x"_s));
        wanted.file = u"/dev/disk/by-id/ata-gone"_s;
        QVERIFY(!PhysicalDisks::check(wanted, disks).has_value());
    }

    // PHY-2: two cheap adapters with the same serial number. Their common name can be either of them.
    void twoDisksWithOneName()
    {
        const InventedHost host(m_dir.path());
        const QByteArray common = "DEVLINKS=/dev/disk/by-id/usb-Cheap_123";
        host.addDisk(u"sdb"_s, "8:16", u"pci/usb1/1-1/1-1:1.0"_s, 1 << 30, common + "\n");
        const DiskConfig wanted = [this] {
            DiskConfig config;
            config.file = u"/dev/disk/by-id/usb-Cheap_123"_s;
            config.physical = disk(u"sdb"_s).identity;
            return config;
        }();
        QVERIFY(PhysicalDisks::check(wanted, PhysicalDisks::read(source())).has_value());
        host.addDisk(u"sdc"_s, "8:32", u"pci/usb1/1-2/1-2:1.0"_s, 1 << 30, common + " /dev/disk/by-id/wwn-0x5\n");
        QVERIFY(disk(u"sdb"_s).lastingName.isEmpty());
        QVERIFY(!PhysicalDisks::problem(disk(u"sdb"_s)).isEmpty());
        QCOMPARE(disk(u"sdc"_s).lastingName, u"/dev/disk/by-id/wwn-0x5"_s);
        QVERIFY(!PhysicalDisks::check(wanted, PhysicalDisks::read(source())).has_value());
        QVERIFY(!PhysicalDisks::find(PhysicalDisks::read(source()), wanted.file).has_value());
    }

    // Holders that name each other must not go round for ever.
    void holdersInACircle()
    {
        HostUse::State state;
        state.devices = {{u"a"_s, u"1:1"_s, u"/a"_s, {}, {u"b"_s}, {}, {}}, {u"b"_s, u"1:2"_s, u"/b"_s, {}, {u"a"_s}, {}, {}}};
        QVERIFY(!HostUse::usesOf(state, u"a"_s).isEmpty());
        QVERIFY(HostUse::usesOf(state, u"none"_s).isEmpty());
    }
};

QTEST_GUILESS_MAIN(HostListsTest)
#include "hostliststest.moc"
