// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests of the hardware a VM can have (TST-14): every disk connection, network
// card and chipset, looked at from inside the guest.

#include "config/vmstore.h"
#include "itestsupport.h"
#include "util/process.h"

#include <QFile>
#include <QTest>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

class HardwareITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

    /// Starts a VM and logs in.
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

    void combination_data()
    {
        QTest::addColumn<QStringList>("options");
        QTest::addColumn<QString>("diskPath");
        QTest::addColumn<QString>("nicDriver");
        QTest::addColumn<QStringList>("pciDevices");
        const auto row = [](const char *name, const QStringList &options, const QString &disk, const QString &nic, const QStringList &devices) {
            QTest::newRow(name) << options << disk << nic << devices;
        };
        // The PCI identifiers are those of the display, the sound card and the like.
        row("sata-e1000e-cirrus-es1370",
            {u"--machine"_s, u"q35"_s, u"--disk-bus"_s, u"sata"_s, u"--nic-model"_s, u"e1000e"_s, u"--video"_s, u"cirrus"_s, u"--sound"_s, u"es1370"_s},
            u"/ata[0-9]+/"_s,
            u"e1000e"_s,
            {u"1013:00b8"_s, u"1274:5000"_s});
        row("nvme-vmxnet3-hda",
            {u"--machine"_s, u"q35"_s, u"--disk-bus"_s, u"nvme"_s, u"--nic-model"_s, u"vmxnet3"_s, u"--sound"_s, u"hda"_s},
            u"/nvme0"_s,
            u"vmxnet3"_s,
            {u"1b36:0010"_s, u"8086:293e"_s});
        row("scsi-e1000-virtio-ac97",
            {u"--machine"_s, u"q35"_s, u"--disk-bus"_s, u"virtio-scsi"_s, u"--nic-model"_s, u"e1000"_s, u"--video"_s, u"virtio"_s, u"--sound"_s, u"ac97"_s},
            u"/virtio[0-9]+/host[0-9]+/target"_s,
            u"e1000"_s,
            {u"1af4:1050"_s, u"8086:2415"_s, u"1b36:000e"_s});
        row("i440fx-ide-rtl8139-sb16",
            {u"--machine"_s, u"i440fx"_s, u"--disk-bus"_s, u"ide"_s, u"--nic-model"_s, u"rtl8139"_s, u"--sound"_s, u"sb16"_s},
            u"/ata[0-9]+/"_s,
            u"8139cp"_s,
            {u"8086:1237"_s, u"10ec:8139"_s});
        row("i440fx-virtio-pcnet-hda",
            {u"--machine"_s, u"i440fx"_s, u"--disk-bus"_s, u"virtio-blk"_s, u"--nic-model"_s, u"pcnet"_s, u"--sound"_s, u"hda"_s},
            u"/virtio[0-9]+/block"_s,
            u"pcnet32"_s,
            {u"8086:1237"_s, u"8086:2668"_s});
        row("q35-megasas",
            {u"--machine"_s, u"q35"_s, u"--firmware"_s, u"bios"_s, u"--disk-bus"_s, u"megasas"_s},
            u"/host[0-9]+/target"_s,
            u"virtio_net"_s,
            {u"1000:0060"_s});
        row("i440fx-megasas", {u"--machine"_s, u"i440fx"_s, u"--disk-bus"_s, u"megasas"_s}, u"/host[0-9]+/target"_s, u"virtio_net"_s, {u"1000:0060"_s});
        row("q35-lsi53c895a",
            {u"--machine"_s, u"q35"_s, u"--firmware"_s, u"bios"_s, u"--disk-bus"_s, u"lsi53c895a"_s},
            u"/host[0-9]+/target"_s,
            u"virtio_net"_s,
            {u"1000:0012"_s});
        // HW-17, HW-18.
        row("q35-igb-qxl",
            {u"--machine"_s, u"q35"_s, u"--nic-model"_s, u"igb"_s, u"--video"_s, u"qxl"_s},
            u"/virtio[0-9]+/block"_s,
            u"igb"_s,
            {u"8086:10c9"_s, u"1b36:0100"_s});
        row("i440fx-i82559-qxl",
            {u"--machine"_s, u"i440fx"_s, u"--nic-model"_s, u"i82559"_s, u"--video"_s, u"qxl"_s},
            u"/virtio[0-9]+/block"_s,
            u"e100"_s,
            {u"1b36:0100"_s});
        row("i440fx-tulip", {u"--machine"_s, u"i440fx"_s, u"--nic-model"_s, u"tulip"_s}, u"/virtio[0-9]+/block"_s, u"tulip"_s, {u"1011:0019"_s});
        row("i440fx-ne2000-pci", {u"--machine"_s, u"i440fx"_s, u"--nic-model"_s, u"ne2000-pci"_s}, u"/virtio[0-9]+/block"_s, u"ne2k-pci"_s, {u"10ec:8029"_s});
        row("i440fx-pvscsi", {u"--machine"_s, u"i440fx"_s, u"--disk-bus"_s, u"pvscsi"_s}, u"/host[0-9]+/target"_s, u"virtio_net"_s, {u"15ad:07c0"_s});
    }

    // HW-1: a disk on each emulated SCSI card at once, next to the disk of the system. What the
    // guest writes comes back from the disk.
    void scsiCards()
    {
        const QString name = u"scsi-cards"_s;
        const Status created = env.createVm(name, {u"--machine"_s, u"q35"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const QStringList cards{u"lsi-sas"_s, u"lsi53c895a"_s, u"megasas"_s, u"pvscsi"_s};
        for (const QString &card : cards) {
            const Outcome added = env.tool({u"disk"_s, u"add"_s, name, u"--create"_s, u"64M"_s, u"--bus"_s, card});
            QVERIFY2(added.exitCode == 0, qPrintable(added.err));
        }
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(*shell->run(u"for i in $(seq 40); do [ $(ls -d /sys/block/sd? | wc -l) = 4 ] && break; sleep 0.5; done; ls -d /sys/block/sd?"_s, &output), 0);
        QCOMPARE(output.count(QRegularExpression(u"/sys/block/sd[a-z]"_s)), 4);
        QCOMPARE(
            *shell->run(
                u"(for d in a b c d; do mkfs.ext4 -q -F /dev/sd$d && mount /dev/sd$d /mnt && cp /usr/bin/a* /mnt/ && umount /mnt && e2fsck -fn /dev/sd$d || exit 1; done)"_s,
                &output),
            0);
        const QString write =
            u"head -c 32M /dev/urandom > /tmp/data; for d in a b c d; do dd if=/tmp/data of=/dev/sd$d bs=1M oflag=direct status=none || exit 1; done"_s;
        QCOMPARE(*shell->run(u"("_s + write + u")"_s, &output), 0);
        const QString compare = u"(for d in a b c d; do dd if=/dev/sd$d bs=1M count=32 iflag=direct status=none | cmp - /tmp/data || exit 1; done)"_s;
        QVERIFY2(*shell->run(compare, &output) == 0, qPrintable(output));
        shell->close();
    }

    // HW-1, HW-2, HW-3, SND-1.
    void combination()
    {
        QFETCH(QStringList, options);
        QFETCH(QString, diskPath);
        QFETCH(QString, nicDriver);
        QFETCH(QStringList, pciDevices);
        const QString name = QString::fromLatin1(QTest::currentDataTag());
        const Status created = env.createVm(name, options);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));

        QString output;
        QCOMPARE(*shell->run(u"readlink -f /sys/class/block/$(basename $(findmnt -no SOURCE /))"_s, &output), 0);
        QVERIFY2(QRegularExpression(diskPath).match(output).hasMatch(), qPrintable(output));

        QCOMPARE(*shell->run(u"for d in /sys/bus/pci/devices/*; do echo $(cut -c3- $d/vendor):$(cut -c3- $d/device); done"_s, &output), 0);
        for (const QString &device : std::as_const(pciDevices)) {
            QVERIFY2(output.contains(device), qPrintable(device + u" is missing in "_s + output));
        }

        // The card has its driver, and gets an address over it.
        const QString found = u"for n in /sys/class/net/*/device/driver; do basename $(readlink -f $n); done"_s;
        QCOMPARE(*shell->run(found, &output), 0);
        QVERIFY2(output.contains(nicDriver), qPrintable(output));
        const QString waitForAddress =
            u"for i in $(seq 40); do ip -4 -o addr show scope global | grep -q inet && break; sleep 0.5; done; ip -4 -o addr show scope global | grep inet"_s;
        QCOMPARE(*shell->run(waitForAddress, &output), 0);
        shell->close();
    }

    // HW-2: Debian has no driver for the NE2000, so look at its registers: the card must answer
    // where drivers of the time look for it. Its DMA channel then gives the hardware address.
    void ne2000()
    {
        const Status created = env.createVm(u"ne2000"_s, {u"--machine"_s, u"i440fx"_s, u"--nic-model"_s, u"ne2000"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const Result<VmConfig> config = VmStore::load(env.folderOf(u"ne2000"_s));
        QVERIFY(config.has_value());
        Result<SerialSession> shell = boot(u"ne2000"_s);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        const QString out = u"o() { printf \"\\\\x$2\" | dd of=/dev/port bs=1 seek=$(($1)) conv=notrunc 2>/dev/null; }; "_s;
        // Stop, length 32, address 0, read; then take the bytes.
        const QString registers = u"o 0x300 21; o 0x30e 49; o 0x30a 20; o 0x30b 00; o 0x308 00; o 0x309 00; o 0x300 0a; "_s;
        const QString take = u"for i in $(seq 6); do dd if=/dev/port bs=1 skip=$((0x310)) count=1 2>/dev/null; done | od -An -v -tx1"_s;
        QCOMPARE(*shell->run(out + registers + take, &output), 0);
        QString expected;
        for (const QString &byte : config->nics.at(0).mac.split(u':')) {
            expected += u' ' + byte;
        }
        QVERIFY2(output.contains(expected), qPrintable(expected + u" is not in "_s + output));
        shell->close();
    }

    // HW-4, HW-6 and the USB controller of old systems.
    // HW-4: a model this computer may lack functions of also has to start.
    void processorModels()
    {
        for (const auto &[model, name] : {std::pair{u"Skylake-Client-noTSX-IBRS"_s, u"Skylake"_s}, {u"EPYC-Rome"_s, u"EPYC"_s}}) {
            const Status created = env.createVm(name, {u"--cpu"_s, model});
            QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
            Result<SerialSession> shell = boot(name);
            QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
            QString output;
            QCOMPARE(*shell->run(u"grep -m1 'model name' /proc/cpuinfo"_s, &output), 0);
            QVERIFY2(output.contains(name), qPrintable(output));
            shell->close();
            env.stopAll();
        }
    }

    void processorClockAndUsb()
    {
        // Without a network: a guest that finds the time on the internet corrects its clock.
        const Status created =
            env.createVm(u"era"_s, {u"--machine"_s, u"i440fx"_s, u"--cpu"_s, u"core2duo"_s, u"--clock"_s, u"localtime"_s, u"--nic"_s, u"none"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QCOMPARE(env.tool({u"set"_s, u"era"_s, u"usb"_s, u"uhci"_s}).exitCode, 0);
        Result<SerialSession> shell = boot(u"era"_s);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(*shell->run(u"grep -m1 'model name' /proc/cpuinfo"_s, &output), 0);
        QVERIFY2(output.contains(u"Core(TM)2 Duo"_s), qPrintable(output));
        QCOMPARE(*shell->run(u"grep 'QEMU USB Tablet' /proc/bus/input/devices"_s, &output), 0);
        QCOMPARE(*shell->run(u"ls -d /sys/bus/pci/drivers/uhci_hcd/0*"_s, &output), 0);
        // The guest takes its clock for UTC, so it is off by the offset of this computer.
        QCOMPARE(*shell->run(u"echo RTC=$(cat /sys/class/rtc/rtc0/since_epoch)="_s, &output), 0);
        const QRegularExpressionMatch match = QRegularExpression(u"RTC=([0-9]+)="_s).match(output);
        QVERIFY2(match.hasMatch(), qPrintable(output));
        const QDateTime now = QDateTime::currentDateTime();
        const qint64 difference = match.captured(1).toLongLong() - now.toSecsSinceEpoch() - now.offsetFromUtc();
        QVERIFY2(qAbs(difference) <= 5, qPrintable(QString::number(difference)));
        shell->close();
    }

    // HW-12, HW-13, STO-6, STO-7: what Linux sees of it, and disks that grow under it.
    void socketsNumaAndGrowingDisks()
    {
        const Status created = env.createVm(u"big"_s);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        for (const auto &[key, value] : {std::pair{u"sockets"_s, u"2"_s}, {u"cores"_s, u"2"_s}, {u"threads"_s, u"2"_s}, {u"numa"_s, u"on"_s}}) {
            QCOMPARE(env.tool({u"set"_s, u"big"_s, key, value}).exitCode, 0);
        }
        const QStringList buses{u"virtio-blk"_s, u"virtio-scsi"_s, u"sata"_s};
        for (const QString &bus : buses) {
            QCOMPARE(env.tool({u"disk"_s, u"add"_s, u"big"_s, u"--create"_s, u"64M"_s, u"--bus"_s, bus}).exitCode, 0);
        }
        Result<SerialSession> shell = boot(u"big"_s);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(*shell->run(u"for f in socket core cpu node; do echo $f=$(lscpu -p=$f | grep -v '#' | sort -u | wc -l)=; done"_s, &output), 0);
        for (const QString &line : {u"socket=2="_s, u"core=4="_s, u"cpu=8="_s, u"node=2="_s}) {
            QVERIFY2(output.contains(line), qPrintable(output));
        }
        QCOMPARE(*shell->run(u"echo MB=$(awk '/MemTotal/ { printf \"%d,\", $4 / 1024 }' /sys/devices/system/node/node*/meminfo)="_s, &output), 0);
        const QRegularExpressionMatch nodes = QRegularExpression(u"MB=([0-9]+),([0-9]+),="_s).match(output);
        QVERIFY2(nodes.hasMatch(), qPrintable(output));
        QVERIFY2(nodes.captured(1).toInt() > 350 && nodes.captured(2).toInt() > 350, qPrintable(output));

        // The disks of the test have 64 MiB, and then those with VirtIO 96 MiB.
        const QString count = u"echo SIZES=$(lsblk -b -d -n -o SIZE | grep -c '^ *%1$')="_s;
        QCOMPARE(*shell->run(count.arg(64 * 1024 * 1024), &output), 0);
        QVERIFY2(output.contains(u"SIZES=3="_s), qPrintable(output));
        QCOMPARE(env.tool({u"disk"_s, u"grow"_s, u"big"_s, u"disk1"_s, u"96M"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"disk"_s, u"grow"_s, u"big"_s, u"disk2"_s, u"+32M"_s}).exitCode, 0);
        const Outcome refused = env.tool({u"disk"_s, u"grow"_s, u"big"_s, u"disk3"_s, u"96M"_s});
        QCOMPARE(refused.exitCode, 4);
        QVERIFY2(refused.err.contains(u"Shut the virtual machine down first"_s), qPrintable(refused.err));
        QTRY_VERIFY_WITH_TIMEOUT(shell->run(count.arg(96 * 1024 * 1024), &output).value_or(-1) == 0 && output.contains(u"SIZES=2="_s), 15000);
        // A disk that was added after the start is not in use, whatever its connection.
        QCOMPARE(env.tool({u"disk"_s, u"add"_s, u"big"_s, u"--create"_s, u"64M"_s, u"--bus"_s, u"sata"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"disk"_s, u"grow"_s, u"big"_s, u"disk4"_s, u"96M"_s}).exitCode, 0);
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, u"big"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"disk"_s, u"grow"_s, u"big"_s, u"disk3"_s, u"96M"_s}).exitCode, 0);
    }

    // HW-14, HW-15, SER-12, STO-8, STO-9, NET-27: what the guest sees of the options.
    void options_data()
    {
        QTest::addColumn<QStringList>("create");
        QTest::newRow("bios") << QStringList{};
        QTest::newRow("bios-i440fx") << QStringList{u"--machine"_s, u"i440fx"_s};
        QTest::newRow("uefi") << QStringList{u"--firmware"_s, u"uefi"_s};
    }

    void options()
    {
        QFETCH(QStringList, create);
        const QString name = u"options-"_s + QString::fromLatin1(QTest::currentDataTag());
        const Status created = env.createVm(name, create);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const bool q35 = !create.contains(u"i440fx"_s);
        const QString old = q35 ? u"sata"_s : u"lsi-sas"_s;
        const QList<QStringList> steps{
            {u"set"_s, name, u"video"_s, u"none"_s},
            {u"set"_s, name, u"balloon"_s, u"on"_s},
            {u"set"_s, name, u"memory"_s, u"1G"_s},
            {u"serial"_s, u"add"_s, name},
            {u"nic"_s, u"set"_s, name, u"net0"_s, u"mtu"_s, u"1400"_s},
            {u"disk"_s, u"add"_s, name, u"--create"_s, u"64M"_s, u"--bus"_s, u"virtio-blk"_s},
            {u"disk"_s, u"add"_s, name, u"--create"_s, u"64M"_s, u"--bus"_s, u"virtio-scsi"_s},
            {u"disk"_s, u"add"_s, name, u"--create"_s, u"64M"_s, u"--bus"_s, old},
            {u"disk"_s, u"set"_s, name, u"disk1"_s, u"iothread"_s, u"on"_s},
            {u"disk"_s, u"set"_s, name, u"disk1"_s, u"cache"_s, u"none"_s},
            {u"disk"_s, u"set"_s, name, u"disk2"_s, u"iothread"_s, u"on"_s},
            {u"disk"_s, u"set"_s, name, u"disk2"_s, u"cache"_s, u"writethrough"_s},
            {u"disk"_s, u"set"_s, name, u"disk3"_s, u"cache"_s, u"unsafe"_s},
            {u"disk"_s, u"set"_s, name, u"disk3"_s, u"ssd"_s, u"off"_s},
        };
        for (const QStringList &step : steps) {
            const Outcome done = env.tool(step);
            QVERIFY2(done.exitCode == 0, qPrintable(step.join(u' ') + u": "_s + done.err));
        }
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(*shell->run(u"echo VGA=$(cat /sys/bus/pci/devices/*/class | grep -c ^0x03)= PORTS=$(grep -c 16550A /proc/tty/driver/serial)="_s, &output), 0);
        QVERIFY2(output.contains(u"VGA=0= PORTS=2="_s), qPrintable(output));
        QCOMPARE(*shell->run(u"echo MTU=$(cat /sys/class/net/e*/mtu)="_s, &output), 0);
        QVERIFY2(output.contains(u"MTU=1400="_s), qPrintable(output));
        // By size and driver, because the names depend on the order in which the guest finds them.
        QCOMPARE(
            *shell->run(
                u"for d in /sys/block/[sv]d?; do [ $(cat $d/size) = 131072 ] && echo \"DISK $(basename $(readlink -f $d/device/driver)) $(cat $d/device/model 2>/dev/null) cache $(cat $d/queue/write_cache) rotational $(cat $d/queue/rotational);\"; done"_s,
                &output),
            0);
        QCOMPARE(output.count(u"cache write through"_s), 1);
        QCOMPARE(output.count(u"cache write back"_s), 2);
        QCOMPARE(output.count(QRegularExpression(u"sd .*rotational 1;"_s)), 1);
        const QString write =
            u"head -c 32M /dev/urandom > /tmp/data; for d in /sys/block/[sv]d?; do [ $(cat $d/size) = 131072 ] || continue; dd if=/tmp/data of=/dev/$(basename $d) bs=1M oflag=direct conv=fsync status=none && dd if=/dev/$(basename $d) bs=1M count=32 iflag=direct status=none | cmp - /tmp/data || exit 1; done; rm /tmp/data"_s;
        QCOMPARE(*shell->run(u"("_s + write + u")"_s, &output), 0);

        // Its total stays the same, because it may take the memory back when it is short of it.
        const auto guestMiB = [&]() -> int {
            QString text;
            if (shell->run(u"echo MB=$(awk '/MemFree/ { printf \"%d\", $2 / 1024 }' /proc/meminfo)="_s, &text).value_or(-1) != 0) {
                return -1;
            }
            return QRegularExpression(u"MB=([0-9]+)="_s).match(text).captured(1).toInt();
        };
        const int before = guestMiB();
        QVERIFY2(before > 500, qPrintable(QString::number(before)));
        QCOMPARE(env.tool({u"balloon"_s, name, u"64M"_s}).exitCode, 2);
        QCOMPARE(env.tool({u"balloon"_s, name, u"600M"_s}).exitCode, 0);
        QTRY_VERIFY_WITH_TIMEOUT(guestMiB() < before - 300, 20000);
        QCOMPARE(env.tool({u"balloon"_s, name, u"full"_s}).exitCode, 0);
        QTRY_VERIFY_WITH_TIMEOUT(guestMiB() > before - 60, 20000);

        // What the guest used and freed goes back without asking.
        const auto usedMiB = [&]() -> qint64 {
            const Result<ProcessOutput> pid = runProcess(u"systemctl"_s, {u"--user"_s, u"show"_s, u"--value"_s, u"-p"_s, u"MainPID"_s, env.unitName(name)});
            QFile status(u"/proc/%1/status"_s.arg(pid ? QString::fromLatin1(pid->standardOutput).trimmed() : QString()));
            if (!status.open(QIODevice::ReadOnly)) {
                return -1;
            }
            const QRegularExpressionMatch match = QRegularExpression(u"RssAnon:\\s+([0-9]+) kB"_s).match(QString::fromLatin1(status.readAll()));
            return match.hasMatch() ? match.captured(1).toLongLong() / 1024 : -1;
        };
        QCOMPARE(*shell->run(u"mount -t tmpfs none /mnt && head -c 400M /dev/urandom > /mnt/data"_s, &output), 0);
        const qint64 full = usedMiB();
        QVERIFY2(full > 450, qPrintable(QString::number(full)));
        QCOMPARE(*shell->run(u"umount /mnt"_s, &output), 0);
        QTRY_VERIFY2_WITH_TIMEOUT(usedMiB() < full - 300, qPrintable(u"%1 of %2"_s.arg(usedMiB()).arg(full)), 30000);
        shell->close();
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
    }

    // HW-6: the guest recognises the Hyper-V functions.
    void hyperv()
    {
        QVERIFY(env.createVm(u"hyperv"_s).has_value());
        const Outcome set = env.tool({u"set"_s, u"hyperv"_s, u"hyperv"_s, u"on"_s});
        if (env.accel() == u"tcg"_s) {
            QVERIFY(set.exitCode != 0);
            return;
        }
        QCOMPARE(set.exitCode, 0);
        Result<SerialSession> shell = boot(u"hyperv"_s);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        // Linux prefers the KVM signature when it sees both, so look at the processor itself.
        QCOMPARE(
            *shell->run(u"modprobe cpuid; dd if=/dev/cpu/0/cpuid bs=16 count=1 iflag=skip_bytes skip=$((0x40000000)) 2>/dev/null | grep -a 'Microsoft Hv'"_s,
                        &output),
            0);
        shell->close();
    }

    // ADV-12, HW-20: what the owner filled in is what the guest reads, and what it prints is in a file.
    void ownNamesAndPrinter_data()
    {
        QTest::addColumn<QStringList>("create");
        QTest::newRow("q35-uefi") << QStringList{u"--machine"_s, u"q35"_s, u"--firmware"_s, u"uefi"_s};
        QTest::newRow("i440fx-bios") << QStringList{u"--machine"_s, u"i440fx"_s, u"--firmware"_s, u"bios"_s};
    }

    void ownNamesAndPrinter()
    {
        QFETCH(QStringList, create);
        const QString name = u"names-"_s + QString::fromLatin1(QTest::currentDataTag());
        const Status created = env.createVm(name, create);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const QList<QStringList> values{
            {u"smbios-firmware-vendor"_s, u"Example Firmware, Inc."_s, u"bios_vendor"_s},
            {u"smbios-firmware-version"_s, u"F7"_s, u"bios_version"_s},
            {u"smbios-manufacturer"_s, u"Example, Ltd"_s, u"sys_vendor"_s},
            {u"smbios-serial"_s, u"S-1"_s, u"product_serial"_s},
            {u"smbios-board-product"_s, u"Board = 5"_s, u"board_name"_s},
            {u"smbios-board-serial"_s, u"B-2"_s, u"board_serial"_s},
            {u"smbios-chassis-serial"_s, u"C-3"_s, u"chassis_serial"_s},
            {u"smbios-chassis-asset"_s, u"Desk 12"_s, u"chassis_asset_tag"_s},
        };
        for (const QStringList &value : values) {
            const Outcome set = env.tool({u"set"_s, name, value.at(0), value.at(1), u"--yes"_s});
            QVERIFY2(set.exitCode == 0, qPrintable(value.at(0) + set.err));
        }
        QCOMPARE(env.tool({u"set"_s, name, u"smbios-texts"_s, u"First text\nSecond, text"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"set"_s, name, u"parallel-port"_s, u"on"_s}).exitCode, 0);
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        for (const QStringList &value : values) {
            QCOMPARE(*shell->run(u"cat /sys/class/dmi/id/"_s + value.at(2), &output), 0);
            QVERIFY2(output.contains(value.at(1)), qPrintable(value.at(2) + u": "_s + output));
        }
        QCOMPARE(*shell->run(u"cat /sys/firmware/dmi/entries/11-*/raw | tr '\\0' '\\n'"_s, &output), 0);
        QVERIFY2(output.contains(u"First text"_s) && output.contains(u"Second, text"_s), qPrintable(output));
        QCOMPARE(*shell->run(u"modprobe parport_pc; modprobe lp; udevadm settle; echo printed-line > /dev/lp0"_s, &output), 0);
        shell->close();
        QFile printed(env.folderOf(name) + u"/parallel.prn"_s);
        QTRY_VERIFY(printed.exists() && printed.size() > 0);
        QVERIFY(printed.open(QIODevice::ReadOnly));
        QTRY_VERIFY(printed.seek(0) && printed.readAll().contains("printed-line"));

        // QEMU follows links, and a folder from elsewhere can have one.
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        const QString elsewhere = env.workDir() + u"/elsewhere"_s;
        QVERIFY(printed.remove() && QFile::link(elsewhere, env.folderOf(name) + u"/parallel.prn"_s));
        const Outcome refused = env.tool({u"start"_s, name});
        QVERIFY2(refused.exitCode != 0 && refused.err.contains(u"parallel.prn"_s), qPrintable(refused.err));
        QVERIFY(!QFile::exists(elsewhere));
    }

    // HW-19: Debian has no drivers for these cards, so ask them as DOS programs do.
    void oldSoundCards_data()
    {
        QTest::addColumn<QString>("sound");
        QTest::addColumn<QString>("question");
        QTest::addColumn<QString>("answer");
        // Both timers of the OPL are started, and the status says that the first one ran out.
        QTest::newRow("adlib")
            << u"adlib"_s << u"o 0x388 04; o 0x389 60; o 0x388 04; o 0x389 80; i 0x388; o 0x388 02; o 0x389 ff; o 0x388 04; o 0x389 21; sleep 0.1; i 0x388"_s
            << u"00 c0"_s;
        // Reset, then a byte in the memory of the card.
        QTest::newRow("gus")
            << u"gus"_s
            << u"o 0x343 4c; o 0x345 00; o 0x343 4c; o 0x345 01; o 0x343 43; o 0x344 00; o 0x345 00; o 0x343 44; o 0x345 00; o 0x347 a5; i 0x347; "
               "o 0x347 5a; i 0x347"_s
            << u"a5 5a"_s;
    }

    void oldSoundCards()
    {
        QFETCH(QString, sound);
        QFETCH(QString, question);
        QFETCH(QString, answer);
        const Status created = env.createVm(sound, {u"--machine"_s, u"i440fx"_s, u"--sound"_s, sound});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        Result<SerialSession> shell = boot(sound);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        const QString functions =
            u"o() { printf \"\\x$2\" | dd of=/dev/port bs=1 seek=$(($1)) conv=notrunc 2>/dev/null; }; "
            "i() { dd if=/dev/port bs=1 skip=$(($1)) count=1 2>/dev/null | od -An -tx1; }; "_s;
        QString output;
        QCOMPARE(*shell->run(functions + u"answer=$("_s + question + u"); echo answer: $answer"_s, &output), 0);
        QVERIFY2(output.contains(u"answer: "_s + answer), qPrintable(output));
        shell->close();
    }

    // ADV-13: every function that this computer has, together. The guest sees them, and works.
    void hypervFunctions()
    {
        if (env.accel() == u"tcg"_s) {
            QSKIP("needs KVM");
        }
        QVERIFY(env.createVm(u"enlightened"_s).has_value());
        const Outcome help = env.tool({u"set"_s, u"enlightened"_s, u"hyperv-functions"_s, u"no-such-function"_s});
        QCOMPARE(help.exitCode, 2);
        QCOMPARE(env.tool({u"set"_s, u"enlightened"_s, u"hyperv"_s, u"on"_s}).exitCode, 0);
        QStringList works;
        for (const QString &function : {u"stimer-direct"_s,
                                        u"tlbflush-ext"_s,
                                        u"tlbflush-direct"_s,
                                        u"apicv"_s,
                                        u"xmm-input"_s,
                                        u"reenlightenment"_s,
                                        u"crash"_s,
                                        u"evmcs"_s,
                                        u"emsr-bitmap"_s}) {
            if (env.tool({u"set"_s, u"enlightened"_s, u"hyperv-functions"_s, function}).exitCode == 0) {
                works.append(function);
            }
        }
        QVERIFY(!works.isEmpty());
        // Those that this processor does not have are refused before the start, with the name.
        Outcome started;
        while (!works.isEmpty()) {
            QCOMPARE(env.tool({u"set"_s, u"enlightened"_s, u"hyperv-functions"_s, works.join(u',')}).exitCode, 0);
            started = env.tool({u"start"_s, u"enlightened"_s});
            if (started.exitCode == 0) {
                break;
            }
            const auto missing = std::ranges::find_if(works, [&](const QString &function) {
                return started.err.contains(u"hv-"_s + function);
            });
            QVERIFY2(missing != works.end(), qPrintable(started.err));
            works.erase(missing);
        }
        qInfo() << "functions of this computer:" << works;
        QVERIFY(!works.isEmpty());
        QVERIFY(env.waitForLog(u"enlightened"_s, QRegularExpression(u"login: "_s), env.bootTimeoutMs()));
    }

    // HW-7: a floppy is changed while the guest runs.
    void floppy()
    {
        QVERIFY(env.createVm(u"floppy"_s, {u"--machine"_s, u"i440fx"_s}).has_value());
        QCOMPARE(env.tool({u"floppy"_s, u"add"_s, u"floppy"_s}).exitCode, 0);
        const auto image = [this](const QString &file, const QByteArray &mark) {
            const QString path = env.workDir() + u'/' + file;
            QFile floppy(path);
            if (!floppy.open(QIODevice::WriteOnly) || floppy.write(mark + QByteArray(1440 * 1024 - mark.size(), '\0')) != 1440 * 1024) {
                return QString();
            }
            return path;
        };
        const QString first = image(u"first.img"_s, "FIRST-DISK");
        const QString second = image(u"second.img"_s, "SECOND-DISK");
        QVERIFY(!first.isEmpty() && !second.isEmpty());

        Result<SerialSession> shell = boot(u"floppy"_s);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        // The first access after a change can fail, as with a real drive: that is how the driver
        // finds out about it.
        const QString readOnce = u"dd if=/dev/fd0 bs=512 count=1 iflag=direct 2>/dev/null"_s;
        const QString read = u"{ "_s + readOnce + u" || "_s + readOnce + u"; } | tr -d '\\0'"_s;
        QString output;
        QCOMPARE(*shell->run(u"modprobe floppy; udevadm settle; test -b /dev/fd0"_s, &output), 0);

        Outcome changed = env.tool({u"floppy"_s, u"insert"_s, u"floppy"_s, u"fd0"_s, first});
        QVERIFY2(changed.exitCode == 0, qPrintable(changed.err));
        QCOMPARE(*shell->run(read, &output), 0);
        QVERIFY2(output.contains(u"FIRST-DISK"_s), qPrintable(output));
        // Not write-protected: the guest writes to the image.
        QCOMPARE(*shell->run(u"printf WRITTEN | dd of=/dev/fd0 bs=512 seek=1 conv=sync oflag=direct 2>/dev/null"_s, &output), 0);

        changed = env.tool({u"floppy"_s, u"insert"_s, u"floppy"_s, u"fd0"_s, second, u"--readonly"_s});
        QVERIFY2(changed.exitCode == 0, qPrintable(changed.err));
        QCOMPARE(*shell->run(read, &output), 0);
        QVERIFY2(output.contains(u"SECOND-DISK"_s), qPrintable(output));
        QVERIFY(*shell->run(u"printf WRITTEN | dd of=/dev/fd0 bs=512 seek=1 conv=sync oflag=direct 2>/dev/null"_s, &output) != 0);
        // The change was saved, and is not something that waits for the next start.
        QVERIFY(!env.status(u"floppy"_s).value("pendingChanges"_L1).toBool());

        QCOMPARE(env.tool({u"floppy"_s, u"eject"_s, u"floppy"_s, u"fd0"_s}).exitCode, 0);
        QVERIFY(*shell->run(read + u" | grep DISK"_s, &output) != 0);
        shell->close();

        QFile written(first);
        QVERIFY(written.open(QIODevice::ReadOnly));
        QCOMPARE(written.read(1024).mid(512, 7), QByteArray("WRITTEN"));
        QFile untouched(second);
        QVERIFY(untouched.open(QIODevice::ReadOnly));
        QVERIFY(!untouched.readAll().contains("WRITTEN"));
    }
};

QTEST_GUILESS_MAIN(HardwareITest)

#include "hardwareitest.moc"
