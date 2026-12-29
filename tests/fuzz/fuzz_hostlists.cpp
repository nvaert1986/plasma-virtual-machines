// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Fuzzes the lists of mounts, swap space, USB devices and disks of this computer (TST-32).

#include "fuzzcommon.h"

#include "host/hostuse.h"
#include "host/physicaldisks.h"
#include "host/processor.h"
#include "host/qemuprobe.h"
#include "host/usbdevices.h"
#include "inventedhost.h"

#include <QTemporaryDir>

#include <fuzzer/FuzzedDataProvider.h>

using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;
using namespace Qt::StringLiterals;

namespace
{

bool isClean(const QString &text)
{
    return std::ranges::all_of(text, [](QChar c) {
        return c.isPrint();
    });
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    FuzzedDataProvider input(data, size);
    const auto text = [&input](std::size_t longest) {
        return QByteArray::fromStdString(input.ConsumeRandomLengthString(longest));
    };
    // Reading files is slow, so most runs only use the texts.
    if (input.ConsumeIntegralInRange<int>(0, 15) != 0) {
        HostUse::State state;
        const int devices = input.ConsumeIntegralInRange<int>(0, 6);
        const auto name = [&input] {
            return QString(QChar(u'a' + input.ConsumeIntegralInRange<int>(0, 5)));
        };
        for (int i = 0; i < devices; ++i) {
            state.devices.append({name(), QString::fromUtf8(text(6)), u"/sys/"_s + name(), input.ConsumeBool() ? name() : QString(), {name(), name()}, QString::fromUtf8(text(6))});
        }
        // ADV-3, ADV-6.
        const QString words = QString::fromUtf8(text(100));
        const QList<int> numbers = Processor::parseList(words);
        FUZZ_REQUIRE(std::ranges::is_sorted(numbers) && Processor::parseList(Processor::listText(numbers)) == numbers);
        if (const Result<QList<CpuFeature>> features = Processor::parseFunctions(words, {})) {
            const Result<QList<CpuFeature>> again = Processor::parseFunctions(Processor::functionsText(*features), {});
            FUZZ_REQUIRE(again && *again == *features);
        }
        const QStringList names = QemuProbe::parseCpuFunctions(text(20) + "CPUID flags:\n " + text(100));
        FUZZ_REQUIRE(std::ranges::all_of(names, isCpuFeatureName));
        state.swaps = HostUse::parseSwaps(text(200));
        const QByteArray mounts = QByteArray::fromStdString(input.ConsumeRemainingBytesAsString());
        state.mounts = HostUse::parseMounts(mounts);
        FUZZ_REQUIRE(state.mounts.size() <= mounts.count('\n') + 1);
        for (const HostUse::BlockDevice &device : std::as_const(state.devices)) {
            const QStringList uses = HostUse::usesOf(state, device.name);
            FUZZ_REQUIRE(QSet<QString>(uses.begin(), uses.end()).size() == uses.size());
            // The other way round: a mount of the device itself is never missed.
            const auto first = std::ranges::find(state.devices, device.name, &HostUse::BlockDevice::name);
            FUZZ_REQUIRE(!uses.isEmpty() || !std::ranges::contains(state.mounts, first->number, &HostUse::Mount::number));
        }
        return 0;
    }

    static const QTemporaryDir folder(u"/dev/shm/plasma-vm-fuzz-XXXXXX"_s);
    QDir(folder.path()).removeRecursively();
    const InventedHost host(folder.path());
    host.addUsb(u"1-2"_s,
                {{u"idVendor"_s, text(6)}, {u"idProduct"_s, text(6)}, {u"devnum"_s, text(5)}, {u"manufacturer"_s, text(200)}, {u"product"_s, text(200)}, {u"serial"_s, text(200)}, {u"speed"_s, text(8)}, {u"1.0/bInterfaceClass"_s, text(3)}});
    host.addDisk(u"sda"_s, text(8), u"pci/usb1/1-2/host0"_s, input.ConsumeIntegral<qint64>(), text(400));
    host.addPartition(u"sda"_s, u"sda1"_s, text(8), input.ConsumeIntegral<qint64>(), text(200));
    host.write(u"proc/self/mountinfo"_s, text(400));
    const HostUse::Source source{folder.path(), [&](const QString &name) {
                                     QHash<QString, QString> values;
                                     QFile file(folder.filePath(u"udev/"_s + name));
                                     if (file.open(QIODevice::ReadOnly)) {
                                         const QList<QByteArray> lines = file.readAll().split('\n');
                                         for (const QByteArray &line : lines) {
                                             values.insert(QString::fromUtf8(line.left(line.indexOf(0x3d))), QString::fromUtf8(line.mid(line.indexOf(0x3d) + 1)));
                                         }
                                     }
                                     return values;
                                 }};
    const HostUse::State state = HostUse::read(source);
    const QList<UsbDevices::Device> devices = UsbDevices::read(source);
    for (const UsbDevices::Device &device : devices) {
        FUZZ_REQUIRE(isClean(UsbDevices::title(device)));
        VmConfig config;
        for (const UsbMatch match : {UsbMatch::Device, UsbMatch::Port}) {
            UsbDeviceConfig choice = UsbDevices::choice(device, match);
            FUZZ_REQUIRE(UsbDevices::matches(choice, device));
            choice.id = u"usbdev%1"_s.arg(config.usbDevices.size());
            config.usbDevices.append(choice);
        }
        const QStringList issues = issueTexts(config.validate());
        // Whatever a device says about itself, the choice can be stored.
        FUZZ_REQUIRE(issues.filter(u"$.usbDevices"_s).isEmpty());
        (void)UsbDevices::inUse(device, state);
    }
    const QList<PhysicalDisks::Disk> disks = PhysicalDisks::read(source);
    for (const PhysicalDisks::Disk &disk : disks) {
        FUZZ_REQUIRE(disk.identity.sizeBytes > 0);
        FUZZ_REQUIRE(disk.lastingName.isEmpty() || isLastingDiskName(disk.lastingName));
        (void)PhysicalDisks::title(disk);
    }
    return 0;
}
