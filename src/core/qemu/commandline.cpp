// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qemu/commandline.h"

#include "config/hardware.h"
#include "config/vmstore.h"
#include "qemu/qemuoption.h"
#include "switch/portsettings.h"
#include "util/paths.h"

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::CommandLine
{

namespace
{

/// How many digits of the number of a card belong to the VM.
constexpr qsizetype CardVmDigits = 9;

bool isDirect(DiskCache cache)
{
    return cache == DiskCache::None || cache == DiskCache::DirectSync;
}

/// Where the USB controller has been since version 0.2.0, on both chipsets.
constexpr int UsbControllerSlot = 0x1d;
constexpr int IommuSlot = 0x1e;

QString pciAddressText(int slot, int function)
{
    return u"0x%1.0x%2"_s.arg(slot, 0, 16).arg(function, 0, 16);
}

QString logsFile(const QString &vmFolder, const QString &fileName)
{
    return QDir(QDir(vmFolder).filePath(QString(VmStore::LogsDirName))).filePath(fileName);
}

void addMonitor(QStringList &arguments, const QString &id, const QString &socketPath)
{
    arguments << u"-chardev"_s
              << QemuOptions(u"socket"_s).add("id"_L1, id).add("path"_L1, socketPath).addOnOff("server"_L1, true).addOnOff("wait"_L1, false).text();
    arguments << u"-mon"_s << QemuOptions().add("chardev"_L1, id).add("mode"_L1, u"control"_s).text();
}

void addDevicePlacement(QemuOptions &options, const PciAddress &address)
{
    options.add("bus"_L1, address.bus).add("addr"_L1, pciAddressText(address.slot, address.function));
}

/// The nodes of an image file: the file itself and its format, which is always stated (GEN-5).
QStringList imageArguments(const QString &node, const QString &file, DiskFormat format, bool readOnly)
{
    const QString fileNode = node + u"-file"_s;
    return {
        u"-blockdev"_s,
        QemuOptions().add("driver"_L1, u"file"_s).add("filename"_L1, file).add("node-name"_L1, fileNode).addOnOff("read-only"_L1, readOnly).text(),
        u"-blockdev"_s,
        QemuOptions().add("driver"_L1, toString(format)).add("file"_L1, fileNode).add("node-name"_L1, node).addOnOff("read-only"_L1, readOnly).text(),
    };
}

/// QEMU makes as many queues as there are processors at the start. Where processors are added later that
/// number has to be fixed: a running state only fits hardware with the same number of queues.
void addQueues(QemuOptions &options, QLatin1StringView option, const CpuConfig &cpu)
{
    if (cpu.inUse != 0) {
        options.add(option, cpu.total());
    }
}

/// Places a drive on the chipset's own SATA or IDE controller. The IDE one has two drives on
/// each of its two cables.
void addControllerPort(QemuOptions &options, Chipset chipset, int unit)
{
    if (chipset == Chipset::Q35) {
        options.add("bus"_L1, u"ide."_s + QString::number(unit));
    } else {
        options.add("bus"_L1, u"ide."_s + QString::number(unit / 2)).add("unit"_L1, unit % 2);
    }
}

/// The name QEMU gives the memory by itself. With the same name, a saved running state fits a VM with
/// and without shared folders.
constexpr QLatin1StringView MainMemory{"pc.ram"};

/// Memory of the guest. When it is shared, virtiofsd can reach it.
QemuOptions memoryBackend(const QString &id, bool shared)
{
    QemuOptions memory(shared ? u"memory-backend-memfd"_s : u"memory-backend-ram"_s);
    memory.add("id"_L1, id);
    if (shared) {
        memory.addOnOff("share"_L1, true);
    }
    return memory;
}

QString machineArgument(const VmConfig &config)
{
    QemuOptions machine(config.machine.version);
    machine.add("accel"_L1, toString(config.machine.accel));
    if (Hardware::needsSharedMemory(config) && !config.cpu.numa) {
        machine.add("memory-backend"_L1, MainMemory);
    }
    if (config.machine.iommu == Iommu::Intel && config.machine.accel == Accel::Kvm) {
        // The IOMMU can only give interrupts another way when QEMU handles that part itself.
        machine.add("kernel-irqchip"_L1, u"split"_s);
    }
    if (config.uefi) {
        machine.add("pflash0"_L1, u"uefi-code"_s).add("pflash1"_L1, u"uefi-vars"_s);
        if (config.uefi->secureBoot) {
            machine.addOnOff("smm"_L1, true);
        }
    }
    if (config.video.model == VideoModel::None) {
        // The BIOS then speaks through the first serial port.
        machine.addOnOff("graphics"_L1, false);
    }
    if (config.cpu.hyperv) {
        // Windows would read the time from the slow HPET instead of from Hyper-V's clock.
        machine.addOnOff("hpet"_L1, false);
    }
    if (config.machine.chipset == Chipset::I440fx && config.sound.model != SoundModel::None) {
        machine.add("pcspk-audiodev"_L1, u"audio0"_s);
    }
    return machine.text();
}

QString cpuArgument(const CpuConfig &cpu, bool withoutMbec)
{
    QemuOptions options(toString(cpu.model));
    if (cpu.hyperv) {
        for (const QLatin1StringView name : {"hv-relaxed"_L1,
                                             "hv-vapic"_L1,
                                             "hv-vpindex"_L1,
                                             "hv-runtime"_L1,
                                             "hv-synic"_L1,
                                             "hv-stimer"_L1,
                                             "hv-time"_L1,
                                             "hv-frequencies"_L1,
                                             "hv-reset"_L1,
                                             "hv-ipi"_L1,
                                             "hv-tlbflush"_L1}) {
            options.addOnOff(name, true);
        }
        options.add("hv-spinlocks"_L1, u"0x1fff"_s);
        for (const QString &name : cpu.hypervFunctions) {
            // With "auto" the kernel answers. "on" would be a promise that nobody checks.
            options.add(QLatin1StringView(name.toLatin1()), name == "hv-no-nonarch-coresharing"_L1 ? u"auto"_s : u"on"_s);
        }
    }
    if (withoutMbec && !std::ranges::contains(cpu.features, Mbec, &CpuFeature::name)) {
        options.addOnOff(Mbec, false);
    }
    for (const CpuFeature &feature : cpu.features) {
        options.addOnOff(QLatin1StringView(feature.name.toLatin1()), feature.enabled);
    }
    return options.text();
}

QString scsiCardDriver(DiskBus model)
{
    switch (model) {
    case DiskBus::Lsi53c895a:
        return u"lsi53c895a"_s;
    case DiskBus::MegaSas:
        return u"megasas"_s;
    case DiskBus::Pvscsi:
        return u"pvscsi"_s;
    default:
        return u"mptsas1068"_s;
    }
}

QString scsiCardId(DiskBus model)
{
    return u"card-"_s + scsiCardDriver(model);
}

QString usbDriver(UsbController controller)
{
    switch (controller) {
    case UsbController::Xhci:
        return u"qemu-xhci"_s;
    case UsbController::Ehci:
        return u"usb-ehci"_s;
    case UsbController::Uhci:
        return u"piix3-usb-uhci"_s;
    }
    return {};
}

/// A node for each socket, with its processors and its share of the memory (HW-12). The guest
/// learns about it through ACPI.
void addNumaNodes(QStringList &arguments, const VmConfig &config, qint64 memoryMiB)
{
    const CpuConfig &cpu = config.cpu;
    if (!cpu.numa) {
        return;
    }
    const int perSocket = cpu.cores * cpu.threads;
    const qint64 share = memoryMiB / cpu.sockets;
    for (int node = 0; node < cpu.sockets; ++node) {
        const bool last = node == cpu.sockets - 1;
        const qint64 sizeMiB = last ? memoryMiB - (share * node) : share;
        const QString memory = u"numa%1-memory"_s.arg(node);
        const int first = node * perSocket;
        arguments << u"-object"_s << memoryBackend(memory, Hardware::needsSharedMemory(config)).add("size"_L1, QString::number(sizeMiB) + u'M').text();
        arguments
            << u"-numa"_s
            << QemuOptions(u"node"_s).add("nodeid"_L1, node).add("cpus"_L1, u"%1-%2"_s.arg(first).arg(first + perSocket - 1)).add("memdev"_L1, memory).text();
    }
}

/// Only the tables with a value. QEMU fills in the rest of those, and the other tables (ADV-9, ADV-12).
void addSmbios(QStringList &arguments, const VmConfig &config)
{
    SmbiosConfig smbios = config.smbios;
    const QList<SmbiosField> fields = smbiosFields();
    for (const int type : {0, 1, 2, 3}) {
        QemuOptions table;
        table.add("type"_L1, type);
        bool used = false;
        for (const SmbiosField &field : fields) {
            if (const QString &text = field.text(smbios); field.table == type && !text.isEmpty()) {
                table.add(field.key, text);
                used = true;
            }
        }
        if (used) {
            if (type == 0 && config.uefi) {
                table.addOnOff("uefi"_L1, true);
            }
            arguments << u"-smbios"_s << table.text();
        }
    }
    if (!smbios.texts.isEmpty()) {
        QemuOptions table;
        table.add("type"_L1, 11);
        for (const QString &text : std::as_const(smbios.texts)) {
            table.add("value"_L1, text);
        }
        arguments << u"-smbios"_s << table.text();
    }
}

void addSpecialist(QStringList &arguments, const VmConfig &config)
{
    if (config.cpu.hypervFunctions.contains("hv-crash"_L1)) {
        // Otherwise QEMU turns the VM off, before Windows has written what went wrong and started again.
        arguments << u"-action"_s << u"panic=none"_s;
    }
    if (config.watchdog.enabled) {
        const QString action = config.watchdog.action == WatchdogAction::Report ? u"none"_s : toString(config.watchdog.action);
        arguments << u"-action"_s << u"watchdog="_s + action;
        if (config.watchdog.pci) {
            QemuOptions device(u"i6300esb"_s);
            device.add("id"_L1, u"watchdog0"_s);
            addDevicePlacement(device, *config.watchdog.pci);
            arguments << u"-device"_s << device.text();
        } else {
            // Up to version 7.2 of the machine, the chipset does nothing when its watchdog runs out.
            arguments << u"-global"_s << u"ICH9-LPC.noreboot=false"_s;
        }
    }
    if (config.machine.generationId) {
        arguments << u"-device"_s << u"vmgenid,id=genid0,guid="_s + config.machine.generationId->toString(QUuid::WithoutBraces);
    }
    addSmbios(arguments, config);
}

/// Ways out of the VM that are only there when the user asks for them (SPC-1, VSK-1, SHM-1, CRD-1).
void addLinks(QStringList &arguments, const VmConfig &config, const GenContext &context)
{
    if (config.spiceScreen) {
        // No port, whatever the settings say (SPC-3). The clipboard goes through the relay of the application or not at all.
        arguments << u"-spice"_s
                  << QemuOptions()
                         .addOnOff("unix"_L1, true)
                         .add("addr"_L1, spiceScreenSocket(context.runtimeDir))
                         .addOnOff("disable-ticketing"_L1, true)
                         .addOnOff("disable-copy-paste"_L1, true)
                         .addOnOff("disable-agent-file-xfer"_L1, true)
                         .text();
    }
    for (const CardConfig &card : config.cards) {
        // Which part of a card it is, is only known when it is given.
        const QList<int> functions = card.part ? QList<int>{0} : card.functions;
        for (const int function : functions) {
            QemuOptions device(u"vfio-pci"_s);
            device.add("id"_L1, function == 0 ? card.id : card.id + u'-' + QString::number(function))
                .add("host"_L1, card.part ? partPlaceholder(card.id) : card.address.chopped(1) + QString::number(function));
            addDevicePlacement(device, PciAddress{card.pci.bus, card.pci.slot, function});
            if (function == 0 && functions.size() > 1) {
                device.addOnOff("multifunction"_L1, true);
            }
            arguments << u"-device"_s << device.text();
        }
    }
    if (config.vsock.pci) {
        QemuOptions device(u"vhost-vsock-pci"_s);
        device.add("id"_L1, u"vsock0"_s).add("guest-cid"_L1, config.vsock.number);
        addDevicePlacement(device, *config.vsock.pci);
        arguments << u"-device"_s << device.text();
    }
    if (config.memoryBlock.pci) {
        const QString memory = u"block0-memory"_s;
        arguments << u"-object"_s
                  << QemuOptions(u"memory-backend-file"_s)
                         .add("id"_L1, memory)
                         .add("mem-path"_L1, memoryBlockLink(context.runtimeDir))
                         .add("size"_L1, QString::number(config.memoryBlock.sizeMiB) + u'M')
                         .addOnOff("share"_L1, true)
                         .text();
        QemuOptions device(u"ivshmem-plain"_s);
        device.add("id"_L1, u"block0"_s).add("memdev"_L1, memory);
        addDevicePlacement(device, *config.memoryBlock.pci);
        arguments << u"-device"_s << device.text();
    }
    if (config.smartcard.pci) {
        // A controller of its own. On a USB 3 controller QEMU mixes up the answers of the reader after one of exactly 64
        // bytes, and the reader does not fit on a USB 2 controller.
        QemuOptions controller(usbDriver(UsbController::Uhci));
        controller.add("id"_L1, u"smartcard0-usb"_s);
        addDevicePlacement(controller, *config.smartcard.pci);
        arguments << u"-device"_s << controller.text();
        arguments << u"-device"_s << QemuOptions(u"usb-ccid"_s).add("id"_L1, u"smartcard0"_s).add("bus"_L1, u"smartcard0-usb.0"_s).text();
        QemuOptions card(u"ccid-card-emulated"_s);
        card.add("id"_L1, u"smartcard0-card"_s).add("bus"_L1, u"smartcard0.0"_s);
        if (config.smartcard.source == CardSource::Reader) {
            card.add("backend"_L1, u"nss-emulated"_s);
        } else {
            // Through a link, because QEMU cuts a long path off.
            card.add("backend"_L1, u"certificates"_s).add("db"_L1, certificatesLink(context.runtimeDir));
            const QStringList &names = config.smartcard.certificates;
            card.add("cert1"_L1, names.value(0)).add("cert2"_L1, names.value(1)).add("cert3"_L1, names.value(2));
        }
        arguments << u"-device"_s << card.text();
    }
}

void addSound(QStringList &arguments, const VmConfig &config, const GenContext &context)
{
    const SoundConfig &sound = config.sound;
    if (sound.model == SoundModel::None) {
        return;
    }
    // Without capture voices the guest cannot hear the microphone, whatever it does (SND-3).
    const bool play = sound.output == SoundOutput::PipeWire && context.pipewire;
    const bool listen = play && sound.microphone;
    arguments << u"-audiodev"_s << QemuOptions(play ? u"pipewire"_s : u"none"_s).add("id"_L1, u"audio0"_s).add("in.voices"_L1, listen ? 1 : 0).text();

    const auto device = [&](const QString &driver, const QString &id) {
        QemuOptions options(driver);
        options.add("id"_L1, id);
        return options;
    };
    if (sound.model == SoundModel::Sb16) {
        arguments << u"-device"_s << device(u"sb16"_s, u"sound0"_s).add("audiodev"_L1, u"audio0"_s).text();
        arguments << u"-device"_s << device(u"adlib"_s, u"sound1"_s).add("audiodev"_L1, u"audio0"_s).text();
        return;
    }
    if (sound.model == SoundModel::Gus) {
        // Its usual interrupt 7 is that of the parallel port.
        arguments << u"-device"_s << device(u"gus"_s, u"sound0"_s).add("irq"_L1, 5).add("audiodev"_L1, u"audio0"_s).text();
        return;
    }
    if (sound.model == SoundModel::Adlib) {
        arguments << u"-device"_s << device(u"adlib"_s, u"sound0"_s).add("audiodev"_L1, u"audio0"_s).text();
        return;
    }
    if (!sound.pci) {
        return;
    }
    if (sound.model == SoundModel::Hda) {
        QemuOptions controller = device(config.machine.chipset == Chipset::Q35 ? u"ich9-intel-hda"_s : u"intel-hda"_s, u"sound0"_s);
        addDevicePlacement(controller, *sound.pci);
        arguments << u"-device"_s << controller.text();
        // The codec has an input only for a VM that may listen (SND-7).
        arguments << u"-device"_s
                  << device(sound.microphone ? u"hda-duplex"_s : u"hda-output"_s, u"sound0-codec"_s)
                         .add("bus"_L1, u"sound0.0"_s)
                         .add("cad"_L1, 0)
                         .add("audiodev"_L1, u"audio0"_s)
                         .text();
        return;
    }
    QemuOptions card = device(sound.model == SoundModel::Ac97 ? u"AC97"_s : u"ES1370"_s, u"sound0"_s);
    addDevicePlacement(card, *sound.pci);
    arguments << u"-device"_s << card.add("audiodev"_L1, u"audio0"_s).text();
}

/// The ports for the guest agents. Each agent looks for its own name (AGT-1, AGT-6).
void addGuestAgents(QStringList &arguments, const VmConfig &config, const GenContext &context)
{
    if (!config.agents.pci) {
        return;
    }
    QemuOptions controller(u"virtio-serial-pci"_s);
    controller.add("id"_L1, u"agents0"_s);
    addDevicePlacement(controller, *config.agents.pci);
    arguments << u"-device"_s << controller.text();
    // The number belongs to the agent, so that switching the other one changes nothing for it.
    const auto addPort = [&](int number, const QString &id, const QString &name, const QemuOptions &socket) {
        arguments << u"-chardev"_s << socket.text();
        arguments << u"-device"_s
                  << QemuOptions(u"virtserialport"_s)
                         .add("id"_L1, id + u"-port"_s)
                         .add("bus"_L1, u"agents0.0"_s)
                         .add("nr"_L1, number)
                         .add("chardev"_L1, id)
                         .add("name"_L1, name)
                         .text();
    };
    if (config.agents.spice) {
        // QEMU stays connected to the relay, so the guest always finds somebody listening.
        const QString id = u"spice-agent"_s;
        addPort(1, id, u"com.redhat.spice.0"_s, QemuOptions(u"socket"_s).add("id"_L1, id).add("path"_L1, spiceAgentVmSocket(context.runtimeDir)));
    }
    if (config.agents.qemu) {
        const QString id = u"guest-agent"_s;
        addPort(2,
                id,
                u"org.qemu.guest_agent.0"_s,
                QemuOptions(u"socket"_s)
                    .add("id"_L1, id)
                    .add("path"_L1, guestAgentSocket(context.runtimeDir))
                    .addOnOff("server"_L1, true)
                    .addOnOff("wait"_L1, false));
    }
}

/// Replaces what belongs to one drive with a removable medium. Identifiers are fixed words
/// such as cd0, so they need no escaping here.
QStringList withDriveReplaced(const QStringList &arguments, const QString &id, const QString &driver, const QStringList &replacement)
{
    const QString deviceStart = driver + u",id="_s + id + u"-dev,"_s;
    const QString fileNode = u",node-name="_s + id + u"-file,read-only="_s;
    const QString formatStart = u"driver=raw,file="_s + id + u"-file,"_s;
    const auto isNode = [&](const QString &value) {
        return value.startsWith(formatStart) || value.endsWith(fileNode + u"on"_s) || value.endsWith(fileNode + u"off"_s);
    };
    QStringList result;
    qsizetype i = 0;
    while (i < arguments.size()) {
        const bool hasValue = i + 1 < arguments.size();
        if (hasValue && arguments.at(i) == u"-blockdev"_s && isNode(arguments.at(i + 1))) {
            i += 2;
        } else if (hasValue && arguments.at(i) == u"-device"_s && arguments.at(i + 1).startsWith(deviceStart)) {
            result << replacement;
            i += 2;
        } else {
            result << arguments.at(i);
            ++i;
        }
    }
    return result;
}

} // namespace

QString driverOf(NicModel model)
{
    switch (model) {
    case NicModel::VirtioNet:
        return u"virtio-net-pci"_s;
    case NicModel::E1000e:
        return u"e1000e"_s;
    case NicModel::E1000:
        return u"e1000"_s;
    case NicModel::Rtl8139:
        return u"rtl8139"_s;
    case NicModel::Pcnet:
        return u"pcnet"_s;
    case NicModel::Vmxnet3:
        return u"vmxnet3"_s;
    case NicModel::Ne2000:
        return u"ne2k_isa"_s;
    case NicModel::Igb:
        return u"igb"_s;
    case NicModel::I82559:
        return u"i82559c"_s;
    case NicModel::Tulip:
        return u"tulip"_s;
    case NicModel::Ne2000Pci:
        return u"ne2k_pci"_s;
    }
    return {};
}

QString driverOf(VideoModel model)
{
    switch (model) {
    case VideoModel::Vga:
        return u"VGA"_s;
    case VideoModel::Virtio:
        return u"virtio-vga"_s;
    case VideoModel::Cirrus:
        return u"cirrus-vga"_s;
    case VideoModel::Qxl:
        return u"qxl-vga"_s;
    case VideoModel::None:
        break;
    }
    return {};
}

QString sessionMonitorSocket(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"qmp.sock"_s);
}

QString controlMonitorSocket(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"qmp-ctl.sock"_s);
}

QString serialSocket(const QString &runtimeDir, const QString &serialId)
{
    return QDir(runtimeDir).filePath(serialId + u".sock"_s);
}

QString nicSocket(const QString &runtimeDir, const QString &nicId)
{
    return QDir(runtimeDir).filePath(nicId + u".sock"_s);
}

QString spiceAgentSocket(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"spice-agent.sock"_s);
}

QString spiceAgentVmSocket(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"spice-agent-vm.sock"_s);
}

QString guestAgentSocket(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"guest-agent.sock"_s);
}

QString spiceScreenSocket(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"spice.sock"_s);
}

QString memoryBlockLink(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"memory-block"_s);
}

QString certificatesLink(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"certificates"_s);
}

bool hasOwnSpice(const QStringList &extraArgs)
{
    return extraArgs.contains(u"-spice"_s) || extraArgs.contains(u"--spice"_s);
}

QString pidFile(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"qemu.pid"_s);
}

QString shareSocket(const QString &runtimeDir, const QString &folderId)
{
    return QDir(runtimeDir).filePath(folderId + u".sock"_s);
}

QString tpmSocket(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"tpm0.sock"_s);
}

QString folderLink(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"folder"_s);
}

QString tpmStateDir(const QString &vmFolder)
{
    return QDir(vmFolder).filePath(QString(VmStore::TpmDirName));
}

QString throwawayDir(const QString &vmFolder)
{
    return QDir(vmFolder).filePath(u".throwaway"_s);
}

QString throwawayImage(const QString &vmFolder, const QString &diskId)
{
    return QDir(throwawayDir(vmFolder)).filePath(diskId + u".qcow2"_s);
}

QString throwawayVariables(const QString &vmFolder)
{
    return QDir(throwawayDir(vmFolder)).filePath(u"uefi-vars"_s);
}

bool hasThrowawayLayer(const DiskConfig &disk)
{
    return !disk.physical && !disk.readOnly;
}

QString tpmLogFile(const QString &vmFolder)
{
    return logsFile(vmFolder, u"tpm0.log"_s);
}

QString printFile(const QString &vmFolder)
{
    return QDir(vmFolder).filePath(u"parallel.prn"_s);
}

QString serialLogFile(const QString &vmFolder, const QString &serialId)
{
    return logsFile(vmFolder, serialId + u".log"_s);
}

QString helperLogFile(const QString &vmFolder, const QString &nicId)
{
    return logsFile(vmFolder, nicId + u".passt.log"_s);
}

QStringList socketPaths(const VmConfig &config, const GenContext &context)
{
    QStringList paths{sessionMonitorSocket(context.runtimeDir), controlMonitorSocket(context.runtimeDir)};
    for (const SerialConfig &serial : config.serials) {
        if (serial.backend == SerialBackend::Socket) {
            paths.append(serialSocket(context.runtimeDir, serial.id));
        }
    }
    for (const NicConfig &nic : config.nics) {
        if (nic.backend == NicBackend::Passt) {
            paths.append(nicSocket(context.runtimeDir, nic.id));
        } else if (nic.backend == NicBackend::Internal) {
            paths.append(cardSocket(context.runtimeDir, config.uuid, nic));
        }
    }
    if (config.agents.spice) {
        paths.append(spiceAgentSocket(context.runtimeDir));
        paths.append(spiceAgentVmSocket(context.runtimeDir));
    }
    if (config.spiceScreen) {
        paths.append(spiceScreenSocket(context.runtimeDir));
    }
    if (config.agents.qemu) {
        paths.append(guestAgentSocket(context.runtimeDir));
    }
    if (config.tpm.enabled) {
        paths.append(tpmSocket(context.runtimeDir));
    }
    for (const SharedFolderConfig &folder : config.sharedFolders) {
        if (folder.way == ShareWay::Virtiofs) {
            paths.append(shareSocket(context.runtimeDir, folder.id));
        }
    }
    return paths;
}

QStringList cdromArguments(Chipset chipset, const CdromConfig &cdrom, const GenContext &context)
{
    QStringList arguments;
    QemuOptions device(u"ide-cd"_s);
    device.add("id"_L1, cdrom.id + u"-dev"_s);
    addControllerPort(device, chipset, cdrom.unit);
    if (!cdrom.file.isEmpty()) {
        arguments = imageArguments(cdrom.id, VmStore::resolvePath(context.vmFolder, cdrom.file), DiskFormat::Raw, true);
        device.add("drive"_L1, cdrom.id);
    }
    if (cdrom.bootIndex) {
        device.add("bootindex"_L1, *cdrom.bootIndex);
    }
    arguments << u"-device"_s << device.text();
    return arguments;
}

QStringList floppyArguments(const FloppyConfig &floppy, const GenContext &context)
{
    QStringList arguments;
    QemuOptions device(u"floppy"_s);
    // The i440FX machine has the controller itself. A fixed type of drive, so that the
    // hardware does not depend on the image that happens to be in it.
    device.add("id"_L1, floppy.id + u"-dev"_s).add("bus"_L1, u"floppy-bus.0"_s).add("unit"_L1, floppy.unit).add("drive-type"_L1, u"144"_s);
    if (!floppy.file.isEmpty()) {
        arguments = imageArguments(floppy.id, VmStore::resolvePath(context.vmFolder, floppy.file), DiskFormat::Raw, floppy.readOnly);
        device.add("drive"_L1, floppy.id);
    }
    arguments << u"-device"_s << device.text();
    return arguments;
}

QStringList withCdromReplaced(const QStringList &arguments, Chipset chipset, const CdromConfig &cdrom, const GenContext &context)
{
    return withDriveReplaced(arguments, cdrom.id, u"ide-cd"_s, cdromArguments(chipset, cdrom, context));
}

QStringList withFloppyReplaced(const QStringList &arguments, const FloppyConfig &floppy, const GenContext &context)
{
    return withDriveReplaced(arguments, floppy.id, u"floppy"_s, floppyArguments(floppy, context));
}

QString topNode(const DiskConfig &disk)
{
    return disk.limits == DiskLimits{} ? disk.id : QString(disk.id + u"-limit"_s);
}

QString limitsObject(const QString &diskId)
{
    return diskId + u"-limits"_s;
}

QJsonObject throttleLimits(const DiskLimits &limits)
{
    constexpr qint64 KiB = 1024;
    return QJsonObject{
        {u"bps-total"_s, limits.totalKiB * KiB},
        {u"bps-read"_s, limits.readKiB * KiB},
        {u"bps-write"_s, limits.writeKiB * KiB},
        {u"iops-total"_s, limits.totalOperations},
        {u"iops-read"_s, limits.readOperations},
        {u"iops-write"_s, limits.writeOperations},
    };
}

bool needsDiskKey(const VmConfig &config)
{
    return std::ranges::contains(config.disks, true, &DiskConfig::encrypted);
}

QStringList diskArguments(const VmConfig &config, const DiskConfig &disk, const GenContext &context)
{
    QStringList arguments;
    const auto addNode = [&](QemuOptions node, bool readOnly) {
        // An image that is only read for this start does not get the space back that the guest frees.
        const bool isKept = readOnly && !disk.readOnly;
        node.addOnOff("read-only"_L1, readOnly).add("discard"_L1, disk.discard && !isKept ? u"unmap"_s : u"ignore"_s);
        if (isDirect(disk.cache)) {
            node.addOnOff("cache.direct"_L1, true);
        } else if (disk.cache == DiskCache::Unsafe) {
            node.addOnOff("cache.no-flush"_L1, true);
        }
        arguments << u"-blockdev"_s << node.text();
    };
    // Two nodes: the file, and the format in it. Neither takes over an option of the other.
    const auto addContent = [&](const QString &name, DiskFormat format, bool readOnly, const QString &backing) {
        QString content = name + u"-file"_s;
        if (disk.encrypted) {
            // Around the image, and not a part of it: so its structure and the memory of the guest in a
            // snapshot are encrypted too (STO-11).
            const QString container = name + u"-luks"_s;
            addNode(
                QemuOptions().add("driver"_L1, u"luks"_s).add("file"_L1, content).add("key-secret"_L1, QString(DiskKeyObject)).add("node-name"_L1, container),
                readOnly);
            content = container;
        }
        QemuOptions node;
        node.add("driver"_L1, toString(format)).add("file"_L1, content);
        if (!backing.isEmpty()) {
            node.add("backing"_L1, backing);
        }
        addNode(node.add("node-name"_L1, name), readOnly);
    };
    const auto addFile = [&](const QString &name, const QString &file, bool readOnly) {
        addNode(QemuOptions().add("driver"_L1, u"file"_s).add("filename"_L1, file).add("node-name"_L1, name + u"-file"_s), readOnly);
    };
    if (disk.physical) {
        const QList<PhysicalDiskFile> files = physicalDiskFiles(config);
        const auto open = std::ranges::find(files, disk.id, &PhysicalDiskFile::diskId);
        const QString set = QString::number(open->fd);
        arguments << u"-add-fd"_s << QemuOptions().add("fd"_L1, open->fd).add("set"_L1, open->fd).text();
        addNode(QemuOptions().add("driver"_L1, u"host_device"_s).add("filename"_L1, u"/dev/fdset/"_s + set).add("node-name"_L1, disk.id + u"-file"_s),
                disk.readOnly);
        addContent(disk.id, disk.format, disk.readOnly, {});
    } else {
        const QString file = VmStore::resolvePath(context.vmFolder, disk.file);
        const bool layered = context.throwaway && hasThrowawayLayer(disk);
        const QString kept = layered ? QString(disk.id + u"-kept"_s) : disk.id;
        addFile(kept, file, disk.readOnly || layered);
        addContent(kept, disk.format, disk.readOnly || layered, {});
        if (layered) {
            // The image itself is only read. The layer has the name of the disk, so everything else is as always.
            addFile(disk.id, throwawayImage(context.vmFolder, disk.id), false);
            addContent(disk.id, DiskFormat::Qcow2, false, kept);
        }
    }
    if (disk.limits != DiskLimits{}) {
        const QJsonObject group{{u"qom-type"_s, u"throttle-group"_s}, {u"id"_s, limitsObject(disk.id)}, {u"limits"_s, throttleLimits(disk.limits)}};
        arguments << u"-object"_s << QString::fromUtf8(QJsonDocument(group).toJson(QJsonDocument::Compact));
        addNode(QemuOptions()
                    .add("driver"_L1, u"throttle"_s)
                    .add("file"_L1, disk.id)
                    .add("throttle-group"_L1, limitsObject(disk.id))
                    .add("node-name"_L1, topNode(disk)),
                disk.readOnly);
    }

    const auto common = [&disk](const QString &driver) {
        QemuOptions device(driver);
        device.add("id"_L1, disk.id + u"-dev"_s).add("drive"_L1, topNode(disk));
        return device;
    };
    QemuOptions device;
    switch (disk.bus) {
    case DiskBus::VirtioBlk:
        device = common(u"virtio-blk-pci"_s);
        addQueues(device, "num-queues"_L1, config.cpu);
        if (disk.ioThread) {
            arguments << u"-object"_s << u"iothread,id=%1-thread"_s.arg(disk.id);
            device.add("iothread"_L1, disk.id + u"-thread"_s);
        }
        addDevicePlacement(device, disk.pci);
        break;
    case DiskBus::Nvme:
        device = common(u"nvme"_s);
        device.add("serial"_L1, disk.id);
        addDevicePlacement(device, disk.pci);
        break;
    case DiskBus::VirtioScsi:
        device = common(u"scsi-hd"_s);
        device.add("bus"_L1, u"scsi0.0"_s).add("channel"_L1, 0).add("scsi-id"_L1, disk.unit).add("lun"_L1, 0);
        break;
    case DiskBus::LsiSas:
    case DiskBus::Lsi53c895a:
    case DiskBus::MegaSas:
    case DiskBus::Pvscsi:
        device = common(u"scsi-hd"_s);
        device.add("bus"_L1, scsiCardId(disk.bus) + u".0"_s).add("channel"_L1, 0).add("scsi-id"_L1, disk.unit).add("lun"_L1, 0);
        if (disk.bus == DiskBus::LsiSas) {
            // Without a name of its own, a SAS disk is not seen. It has to stay the same.
            const quint64 name = 0x5525400000000000ULL + (static_cast<quint64>(config.uuid.data1) * 16) + static_cast<quint64>(disk.unit);
            device.add("wwn"_L1, u"0x"_s + QString::number(name, 16));
        } else if (disk.bus == DiskBus::MegaSas) {
            // This card refuses writes with FUA, which every journal uses. Without FUA the guest
            // flushes the cache after such a write, which is just as safe.
            device.addOnOff("dpofua"_L1, false);
        }
        break;
    case DiskBus::Sata:
    case DiskBus::Ide:
        device = common(u"ide-hd"_s);
        addControllerPort(device, config.machine.chipset, disk.unit);
        break;
    case DiskBus::Usb:
        device = common(u"usb-storage"_s);
        device.add("bus"_L1, u"usb0.0"_s).add("port"_L1, disk.unit).addOnOff("removable"_L1, true);
        break;
    }
    if (disk.ssd && Hardware::canBeSsd(disk.bus)) {
        // So that Windows gives freed space back instead of defragmenting.
        device.add("rotation_rate"_L1, 1);
    }
    if (disk.cache == DiskCache::WriteThrough || disk.cache == DiskCache::DirectSync) {
        device.addOnOff("write-cache"_L1, false);
    }
    if (disk.bootIndex) {
        device.add("bootindex"_L1, *disk.bootIndex);
    }
    arguments << u"-device"_s << device.text();
    return arguments;
}

QStringList scsiControllerArguments(const VmConfig &config)
{
    QStringList arguments;
    if (!config.scsiController) {
        return arguments;
    }
    QemuOptions controller(u"virtio-scsi-pci"_s);
    controller.add("id"_L1, u"scsi0"_s);
    addQueues(controller, "num_queues"_L1, config.cpu);
    // The disks on this controller share its thread.
    const bool ownThread = std::ranges::any_of(config.disks, [](const DiskConfig &disk) {
        return disk.bus == DiskBus::VirtioScsi && disk.ioThread;
    });
    if (ownThread) {
        arguments << u"-object"_s << u"iothread,id=scsi0-thread"_s;
        controller.add("iothread"_L1, u"scsi0-thread"_s);
    }
    addDevicePlacement(controller, *config.scsiController);
    arguments << u"-device"_s << controller.text();
    return arguments;
}

QStringList nicArguments(const VmConfig &config, const NicConfig &nic, const GenContext &context)
{
    QStringList arguments;
    QemuOptions device(driverOf(nic.model));
    device.add("id"_L1, nic.id + u"-dev"_s);
    if (nic.backend == NicBackend::Passt) {
        arguments << u"-netdev"_s
                  << QemuOptions(u"stream"_s)
                         .add("id"_L1, nic.id)
                         .addOnOff("server"_L1, false)
                         .add("addr.type"_L1, u"unix"_s)
                         .add("addr.path"_L1, nicSocket(context.runtimeDir, nic.id))
                         .text();
        device.add("netdev"_L1, nic.id);
    } else if (nic.backend == NicBackend::Internal) {
        // Connects again by itself when the switch was started again (NET-19).
        arguments << u"-netdev"_s
                  << QemuOptions(u"stream"_s)
                         .add("id"_L1, nic.id)
                         .addOnOff("server"_L1, false)
                         .add("addr.type"_L1, u"unix"_s)
                         .add("addr.path"_L1, cardSocket(context.runtimeDir, config.uuid, nic))
                         .add("reconnect-ms"_L1, 1000)
                         .text();
        device.add("netdev"_L1, nic.id);
    } else if (nic.backend == NicBackend::Bridge) {
        const QList<BridgePort> ports = bridgePorts(config, context);
        const auto port = std::ranges::find(ports, nic.id, &BridgePort::nicId);
        QemuOptions tap(u"tap"_s);
        tap.add("id"_L1, nic.id).add("fd"_L1, port->tapFd);
        if (port->vhostFd >= 0) {
            tap.addOnOff("vhost"_L1, true).add("vhostfd"_L1, port->vhostFd);
        }
        arguments << u"-netdev"_s << tap.text();
        device.add("netdev"_L1, nic.id);
    }
    device.add("mac"_L1, nic.mac);
    if (nic.mtu != 0 && nic.model == NicModel::VirtioNet) {
        device.add("host_mtu"_L1, nic.mtu);
    }
    if (nic.model == NicModel::Ne2000) {
        // The usual settings of that card, which drivers of the time look for.
        device.add("iobase"_L1, u"0x300"_s).add("irq"_L1, 3);
    } else {
        addDevicePlacement(device, nic.pci);
    }
    arguments << u"-device"_s << device.text();
    return arguments;
}

QStringList memoryModuleArguments(const MemoryModule &module, bool shared)
{
    const QString memory = module.id + u"-memory"_s;
    QemuOptions device(u"pc-dimm"_s);
    device.add("id"_L1, module.id).add("memdev"_L1, memory).add("node"_L1, module.node);
    return {
        u"-object"_s,
        memoryBackend(memory, shared).add("size"_L1, module.sizeMiB * 1024 * 1024).text(),
        u"-device"_s,
        device.text(),
    };
}

QStringList sharedFolderArguments(const SharedFolderConfig &folder, const GenContext &context)
{
    if (folder.way == ShareWay::NineP) {
        QemuOptions device(u"virtio-9p-pci"_s);
        device.add("id"_L1, folder.id + u"-dev"_s).add("fsdev"_L1, folder.id).add("mount_tag"_L1, folder.name);
        addDevicePlacement(device, folder.pci);
        // With "none" the files belong to the user, as with virtiofs. The other models write what the
        // guest wants into attributes of the files.
        QemuOptions files(u"local"_s);
        files.add("id"_L1, folder.id).add("path"_L1, folder.path).add("security_model"_L1, u"none"_s).add("multidevs"_L1, u"remap"_s);
        if (folder.readOnly) {
            files.addOnOff("readonly"_L1, true);
        }
        return {u"-fsdev"_s, files.text(), u"-device"_s, device.text()};
    }
    QemuOptions device(u"vhost-user-fs-pci"_s);
    device.add("id"_L1, folder.id + u"-dev"_s).add("chardev"_L1, folder.id).add("tag"_L1, folder.name);
    addDevicePlacement(device, folder.pci);
    return {
        u"-chardev"_s,
        QemuOptions(u"socket"_s).add("id"_L1, folder.id).add("path"_L1, shareSocket(context.runtimeDir, folder.id)).text(),
        u"-device"_s,
        device.text(),
    };
}

QStringList usbDeviceArguments(const QString &id, const QString &node, int port)
{
    return {
        u"-device"_s,
        QemuOptions(u"usb-host"_s).add("id"_L1, id).add("hostdevice"_L1, node).add("bus"_L1, u"usb0.0"_s).add("port"_L1, port).text(),
    };
}

QStringList qemuArguments(const VmConfig &config, const GenContext &context)
{
    QStringList arguments;
    const Chipset chipset = config.machine.chipset;
    const bool isQ35 = chipset == Chipset::Q35;
    const QString rootBus = isQ35 ? QString(Q35RootBus) : QString(I440fxBus);

    // Identity and global behaviour.
    arguments << u"-name"_s << QemuOptions().add("guest"_L1, config.name).addOnOff("debug-threads"_L1, true).text();
    arguments << u"-uuid"_s << Paths::uuidText(config.uuid);
    arguments << u"-nodefaults"_s << u"-no-user-config"_s;
    arguments << u"-msg"_s << u"timestamp=on"_s;

    // Machine, processor and memory.
    arguments << u"-machine"_s << machineArgument(config);
    arguments << u"-cpu"_s << cpuArgument(config.cpu, context.withoutMbec);
    QemuOptions processors(QString::number(config.cpu.atStart()));
    if (config.cpu.inUse != 0) {
        processors.add("maxcpus"_L1, config.cpu.total());
    }
    arguments << u"-smp"_s << processors.add("sockets"_L1, config.cpu.sockets).add("cores"_L1, config.cpu.cores).add("threads"_L1, config.cpu.threads).text();
    // What was added to a running VM is in modules. After the next start it is ordinary memory.
    qint64 memoryMiB = config.memory.sizeMiB;
    for (const MemoryModule &module : context.modules) {
        memoryMiB -= module.sizeMiB;
    }
    QemuOptions memory(QString::number(memoryMiB) + u'M');
    if (config.memory.maximumMiB > memoryMiB) {
        memory.add("slots"_L1, Limits::MemorySlots).add("maxmem"_L1, QString::number(config.memory.maximumMiB) + u'M');
    }
    arguments << u"-m"_s << memory.text();
    if (Hardware::needsSharedMemory(config) && !config.cpu.numa) {
        arguments << u"-object"_s
                  << memoryBackend(QString(MainMemory), true)
                         .add("size"_L1, QString::number(memoryMiB) + u'M')
                         .addOnOff("x-use-canonical-path-for-ramblock-id"_L1, false)
                         .text();
    }
    addNumaNodes(arguments, config, memoryMiB);
    if (config.video.acceleration) {
        QemuOptions display(context.dbusDisplay ? u"dbus"_s : u"egl-headless"_s);
        if (context.dbusDisplay) {
            display.add("p2p"_L1, u"yes"_s).add("gl"_L1, u"on"_s);
        }
        // Without a node QEMU takes the first card that it finds.
        if (!context.renderNode.isEmpty()) {
            display.add("rendernode"_L1, context.renderNode);
        }
        arguments << u"-display"_s << display.text();
    } else {
        arguments << u"-display"_s << (context.dbusDisplay ? u"dbus,p2p=yes"_s : u"none"_s);
    }
    // Windows counts clock ticks, so ticks that came too late are made up for.
    arguments << u"-rtc"_s << (config.machine.clock == ClockBase::Utc ? u"base=utc"_s : u"base=localtime,driftfix=slew"_s);
    arguments << u"-boot"_s << u"strict=on"_s;
    // Before every device that sends its memory requests through it.
    if (config.machine.iommu == Iommu::Intel) {
        arguments << u"-device"_s << (config.cards.isEmpty() ? u"intel-iommu,id=iommu0,intremap=on"_s : u"intel-iommu,id=iommu0,intremap=on,caching-mode=on"_s);
    } else if (config.machine.iommu == Iommu::Virtio) {
        QemuOptions device(u"virtio-iommu-pci"_s);
        device.add("id"_L1, u"iommu0"_s);
        addDevicePlacement(device, PciAddress{QString(Q35RootBus), IommuSlot, 0});
        arguments << u"-device"_s << device.text();
    }
    // Guest suspend states are switched off: nothing in this version could wake the guest.
    const QString powerDevice = isQ35 ? u"ICH9-LPC"_s : u"PIIX4_PM"_s;
    arguments << u"-global"_s << powerDevice + u".disable_s3=1"_s;
    arguments << u"-global"_s << powerDevice + u".disable_s4=1"_s;
    if (config.uefi && config.uefi->secureBoot) {
        // Only the firmware itself may write to the variable store, not the guest.
        arguments << u"-global"_s << u"driver=cfi.pflash01,property=secure,value=on"_s;
    }

    // Confinement (GEN-6) and bookkeeping.
    arguments << u"-sandbox"_s << u"on,obsolete=deny,elevateprivileges=deny,spawn=deny,resourcecontrol=deny"_s;
    arguments << u"-pidfile"_s << pidFile(context.runtimeDir);

    // Two monitors (GEN-7).
    addMonitor(arguments, u"qmp0"_s, sessionMonitorSocket(context.runtimeDir));
    addMonitor(arguments, u"qmp1"_s, controlMonitorSocket(context.runtimeDir));

    if (config.uefi) {
        arguments << imageArguments(u"uefi-code"_s, context.uefiCodeFile, context.uefiCodeFormat, true);
        const QString variables = context.throwaway ? throwawayVariables(context.vmFolder) : VmStore::resolvePath(context.vmFolder, config.uefi->variables);
        arguments << imageArguments(u"uefi-vars"_s, variables, config.uefi->format, false);
    }

    // Root ports, in stored order.
    for (const PciPort &port : config.machine.pciPorts) {
        QemuOptions options(u"pcie-root-port"_s);
        options.add("id"_L1, port.id)
            .add("bus"_L1, u"pcie.0"_s)
            .add("addr"_L1, pciAddressText(port.slot, port.function))
            .add("chassis"_L1, port.chassis)
            .add("port"_L1, u"0x%1"_s.arg(port.slot * 8 + port.function, 0, 16));
        if (port.function == 0) {
            options.addOnOff("multifunction"_L1, true);
        }
        arguments << u"-device"_s << options.text();
    }

    if (config.video.model != VideoModel::None) {
        // The one with OpenGL has the same place and the same name for the guest.
        QemuOptions video(driverOf(config.video.model) + (config.video.acceleration ? u"-gl"_s : QString()));
        video.add("id"_L1, u"video0"_s);
        if (config.video.screens > 1) {
            video.add("max_outputs"_L1, QString::number(config.video.screens));
        }
        addDevicePlacement(video, PciAddress{rootBus, isQ35 ? 1 : 2, 0});
        arguments << u"-device"_s << video.text();
    } else if (config.machine.firmware == Firmware::Bios) {
        // GRUB resets the machine while starting Linux when the BIOS has no functions for a
        // screen. This gives it those, without an adapter that the guest could find (HW-14).
        arguments << u"-device"_s << u"ramfb,id=video0"_s;
    }

    if (Hardware::hasUsbController(config)) {
        QemuOptions controller(usbDriver(config.input.usbController));
        controller.add("id"_L1, u"usb0"_s);
        if (config.input.usbPorts != InputConfig{}.usbPorts) {
            // Each place is for a slow and for a fast device.
            controller.add("p2"_L1, config.input.usbPorts).add("p3"_L1, config.input.usbPorts);
        }
        addDevicePlacement(controller, PciAddress{rootBus, UsbControllerSlot, 0});
        arguments << u"-device"_s << controller.text();
        if (config.input.tablet) {
            arguments << u"-device"_s << u"usb-tablet,id=tablet0,bus=usb0.0"_s;
        }
    }

    // Older PCI cards on Q35 share one bridge.
    if (config.machine.pciBridge) {
        QemuOptions bridge(u"pcie-pci-bridge"_s);
        bridge.add("id"_L1, QString(PciBridgeId));
        addDevicePlacement(bridge, PciAddress{*config.machine.pciBridge, 0, 0});
        arguments << u"-device"_s << bridge.text();
    }

    // Serial ports.
    for (const SerialConfig &serial : config.serials) {
        const bool ofHost = serial.backend == SerialBackend::Host;
        QemuOptions options(ofHost ? u"serial"_s : u"socket"_s);
        options.add("id"_L1, serial.id);
        if (ofHost) {
            options.add("path"_L1, serial.device);
        } else {
            options.add("path"_L1, serialSocket(context.runtimeDir, serial.id)).addOnOff("server"_L1, true).addOnOff("wait"_L1, false);
        }
        if (serial.log) {
            options.add("logfile"_L1, serialLogFile(context.vmFolder, serial.id)).addOnOff("logappend"_L1, false);
        }
        arguments << u"-chardev"_s << options.text();
        arguments << u"-serial"_s << u"chardev:"_s + serial.id;
    }
    if (config.parallelPort) {
        // Added to what is there: a print of yesterday is still a print.
        arguments << u"-chardev"_s
                  << QemuOptions(u"file"_s).add("id"_L1, u"parallel0"_s).add("path"_L1, printFile(context.vmFolder)).addOnOff("append"_L1, true).text();
        arguments << u"-parallel"_s << u"chardev:parallel0"_s;
    }

    arguments << scsiControllerArguments(config);
    for (const ScsiCard &card : config.scsiCards) {
        QemuOptions device(scsiCardDriver(card.model));
        device.add("id"_L1, scsiCardId(card.model));
        addDevicePlacement(device, card.pci);
        arguments << u"-device"_s << device.text();
    }
    if (needsDiskKey(config)) {
        // From the launcher, through a pipe that can be read once (STO-12).
        arguments << u"-object"_s << QemuOptions(u"secret"_s).add("id"_L1, QString(DiskKeyObject)).add("file"_L1, u"/proc/self/fd/%1"_s.arg(DiskKeyFd)).text();
    }
    for (const DiskConfig &disk : config.disks) {
        arguments << diskArguments(config, disk, context);
    }
    for (const CdromConfig &cdrom : config.cdroms) {
        arguments << cdromArguments(chipset, cdrom, context);
    }
    for (const FloppyConfig &floppy : config.floppies) {
        arguments << floppyArguments(floppy, context);
        if (floppy.bootIndex) {
            // The boot position of a floppy drive is a property of its controller.
            arguments << u"-global"_s << u"isa-fdc.bootindex%1=%2"_s.arg(floppy.unit == 0 ? u'A' : u'B').arg(*floppy.bootIndex);
        }
    }

    for (const SharedFolderConfig &folder : config.sharedFolders) {
        arguments << sharedFolderArguments(folder, context);
    }

    // Network cards.
    for (const NicConfig &nic : config.nics) {
        arguments << nicArguments(config, nic, context);
    }

    if (config.memory.balloon) {
        // Pages that the guest frees go back by themselves, and it gets memory back before it
        // has to end programs (HW-15).
        QemuOptions device(u"virtio-balloon-pci"_s);
        device.add("id"_L1, u"balloon0"_s).addOnOff("free-page-reporting"_L1, true).addOnOff("deflate-on-oom"_L1, true);
        addDevicePlacement(device, *config.memory.balloon);
        arguments << u"-device"_s << device.text();
    }

    addGuestAgents(arguments, config, context);

    // Random number device.
    addSpecialist(arguments, config);
    if (config.rng.enabled && config.rng.pci) {
        arguments << u"-object"_s << u"rng-builtin,id=rng0-src"_s;
        QemuOptions device(u"virtio-rng-pci"_s);
        device.add("id"_L1, u"rng0"_s).add("rng"_L1, u"rng0-src"_s);
        addDevicePlacement(device, *config.rng.pci);
        arguments << u"-device"_s << device.text();
    }

    addLinks(arguments, config, context);
    addSound(arguments, config, context);
    for (const MemoryModule &module : context.modules) {
        arguments << memoryModuleArguments(module, Hardware::needsSharedMemory(config));
    }

    if (config.tpm.enabled) {
        arguments << u"-chardev"_s << QemuOptions(u"socket"_s).add("id"_L1, u"tpm0-socket"_s).add("path"_L1, tpmSocket(context.runtimeDir)).text();
        arguments << u"-tpmdev"_s << u"emulator,id=tpm0,chardev=tpm0-socket"_s;
        arguments << u"-device"_s << u"tpm-crb,id=tpm0-dev,tpmdev=tpm0"_s;
    }

    // Custom arguments, unchanged and last (CFG-15).
    arguments << config.extraArgs;
    return arguments;
}

QString streamProperties(const VmConfig &config, const GenContext &context)
{
    if (config.sound.model == SoundModel::None || config.sound.output != SoundOutput::PipeWire || !context.pipewire) {
        return {};
    }
    const QJsonObject properties{
        {u"application.name"_s, config.name},
        {u"application.icon-name"_s, u"computer"_s},
        {u"media.name"_s, config.name},
        {u"node.name"_s, QString(u"plasma-vm."_s + Paths::uuidText(config.uuid))},
    };
    return QString::fromUtf8(QJsonDocument(properties).toJson(QJsonDocument::Compact));
}

QList<BridgePort> bridgePorts(const VmConfig &config, const GenContext &context)
{
    // Far above what the launcher itself has open.
    int next = 50;
    QList<BridgePort> ports;
    for (const NicConfig &nic : config.nics) {
        if (nic.backend != NicBackend::Bridge) {
            continue;
        }
        BridgePort port{nic.id, nic.bridge, next, -1};
        ++next;
        if (context.vhostNet && nic.vhost && nic.model == NicModel::VirtioNet) {
            port.vhostFd = next;
            ++next;
        }
        ports.append(port);
    }
    return ports;
}

QString partPlaceholder(const QString &cardId)
{
    return u'@' + cardId + u'@';
}

QList<CardRequest> cardRequests(const VmConfig &config)
{
    QList<CardRequest> requests;
    for (const CardConfig &card : config.cards) {
        const QString ids = card.vendorId + u':' + card.productId;
        requests.append({card.id,
                         card.part ? u"part=%1=%2=%3=%4"_s.arg(card.address, ids, QString::number(card.makeParts), card.mac.isEmpty() ? u"-"_s : card.mac)
                                   : u"card=%1=%2"_s.arg(card.address, ids)});
    }
    return requests;
}

qint64 lockedMiB(const VmConfig &config)
{
    // What QEMU needs beside the memory of the guest, such as the memory of its own devices.
    constexpr qint64 BesideMiB = 1024;
    const qint64 memory = std::max<qint64>(config.memory.sizeMiB, config.memory.maximumMiB) + config.memoryBlock.sizeMiB;
    // With an IOMMU in the guest every function has a view of the memory of its own, and each of them counts.
    qint64 views = 1;
    if (config.machine.iommu != Iommu::None) {
        views = 0;
        for (const CardConfig &card : config.cards) {
            views += card.part ? 1 : card.functions.size();
        }
    }
    return (memory * std::max<qint64>(views, 1)) + BesideMiB;
}

QList<PhysicalDiskFile> physicalDiskFiles(const VmConfig &config)
{
    // After the numbers for the places on bridges, of which there are two for each card at most.
    int next = 120;
    QList<PhysicalDiskFile> files;
    for (const DiskConfig &disk : config.disks) {
        if (disk.physical) {
            files.append(PhysicalDiskFile{disk.id, disk.file, disk.readOnly, *disk.physical, next, isDirect(disk.cache)});
            ++next;
        }
    }
    return files;
}

QString networkSocket(const QString &runtimeDir, const QString &network)
{
    return QDir::cleanPath(QDir(runtimeDir).filePath(u"../networks/%1.sock"_s.arg(network)));
}

QString countersSocket(const QString &runtimeDir, const QString &network)
{
    return QDir::cleanPath(QDir(runtimeDir).filePath(u"../networks/%1.counters.sock"_s.arg(network)));
}

QString cardNumber(const QUuid &vm, const QString &nic)
{
    // Nine digits for the VM and three for the card, so that all of them can be found without the settings.
    const int card = nic.mid(3).toInt() + 1;
    return vm.toString(QUuid::Id128).first(CardVmDigits) + u"%1"_s.arg(card, static_cast<int>(PortSettings::CardDigits - CardVmDigits), 16, QLatin1Char('0'));
}

QString cardRequestPattern(const QUuid &vm)
{
    return u"*.c"_s + cardNumber(vm, {}).first(CardVmDigits) + u"???"_s;
}

QString cardRequestFile(const QString &runtimeDir, const QUuid &vm, const NicConfig &nic)
{
    return QDir::cleanPath(QDir(runtimeDir).filePath(u"../networks/%1.c%2"_s.arg(nic.network, cardNumber(vm, nic.id))));
}

QString cardSocket(const QString &runtimeDir, const QUuid &vm, const NicConfig &nic)
{
    return cardRequestFile(runtimeDir, vm, nic) + u".sock"_s;
}

QByteArray cardRequest(const NetworkPort &port)
{
    PortSettings settings;
    settings.toGuest = port.toGuest;
    settings.fromGuest = port.fromGuest;
    settings.vlan = static_cast<unsigned>(port.vlan);
    switch (port.use) {
    case PortUse::All:
        settings.kind = PortSettings::Kind::Open;
        settings.vlan = 0;
        break;
    case PortUse::Vlan:
        settings.kind = PortSettings::Kind::Access;
        break;
    case PortUse::Trunk:
        settings.kind = PortSettings::Kind::Trunk;
        settings.vlans = parseVlans(port.trunk.toStdString()).value_or(settings.vlans);
        break;
    case PortUse::Mirror:
        settings.kind = PortSettings::Kind::Mirror;
        settings.vlan = static_cast<unsigned>(port.mirror.vlan);
        settings.card = port.mirror.vlan != 0 ? 0 : parseCard(cardNumber(port.mirror.vm, port.mirror.nic).toStdString()).value_or(0);
        break;
    }
    return QByteArray::fromStdString(settings.toText());
}

QList<HelperCommand> helperCommands(const VmConfig &config, const GenContext &context, const HelperPrograms &programs)
{
    QList<HelperCommand> helpers;
    for (const NicConfig &nic : config.nics) {
        if (nic.backend != NicBackend::Passt) {
            continue;
        }
        HelperCommand helper;
        helper.name = nic.id + u" (passt)"_s;
        helper.program = programs.passt;
        helper.daemonizes = true;
        helper.readySocket = nicSocket(context.runtimeDir, nic.id);
        helper.logFile = helperLogFile(context.vmFolder, nic.id);
        helper.arguments << u"--socket"_s << helper.readySocket;
        // Without --quiet its start-up summary would bury the reason when it fails.
        helper.arguments << u"--one-off"_s << u"--quiet"_s;
        helper.arguments << u"--pid"_s << QDir(context.runtimeDir).filePath(nic.id + u".passt.pid"_s);
        helper.arguments << u"--log-file"_s << helper.logFile;
        if (nic.mtu != 0) {
            helper.arguments << u"--mtu"_s << QString::number(nic.mtu);
        }
        for (const PortForward &forward : nic.forwards) {
            helper.arguments << (forward.protocol == ForwardProtocol::Tcp ? u"-t"_s : u"-u"_s);
            helper.arguments << forward.hostAddress + u'/' + QString::number(forward.hostPort) + u':' + QString::number(forward.guestPort);
        }
        helpers.append(helper);
    }
    if (config.tpm.enabled) {
        HelperCommand helper;
        helper.name = u"tpm0 (swtpm)"_s;
        helper.program = programs.swtpm;
        helper.readySocket = tpmSocket(context.runtimeDir);
        helper.logFile = tpmLogFile(context.vmFolder);
        const QString link = folderLink(context.runtimeDir);
        helper.arguments << u"socket"_s << u"--tpm2"_s;
        helper.arguments << u"--tpmstate"_s << u"dir=%1,mode=0600"_s.arg(tpmStateDir(context.throwaway ? throwawayDir(link) : link));
        helper.arguments << u"--ctrl"_s << u"type=unixio,path=%1,mode=0600"_s.arg(helper.readySocket);
        helper.arguments << u"--log"_s << u"file=%1,level=1"_s.arg(tpmLogFile(link));
        // It ends with QEMU; when QEMU never connected, the unit ends it (TPM-2).
        helper.arguments << u"--terminate"_s;
        helpers.append(helper);
    }
    for (const SharedFolderConfig &folder : config.sharedFolders) {
        if (folder.way != ShareWay::Virtiofs) {
            continue;
        }
        HelperCommand helper;
        helper.name = folder.id + u" (virtiofsd)"_s;
        helper.program = programs.virtiofsd;
        helper.readySocket = shareSocket(context.runtimeDir, folder.id);
        helper.arguments << u"--socket-path"_s << helper.readySocket << u"--shared-dir"_s << folder.path;
        // It sees only the folder, and every user of the guest is the user of this computer (SHR-2, SHR-3).
        helper.arguments << u"--sandbox"_s << u"namespace"_s;
        helper.arguments << u"--translate-uid"_s << u"squash-guest:0:%1:4294967295"_s.arg(context.userId);
        helper.arguments << u"--translate-gid"_s << u"squash-guest:0:%1:4294967295"_s.arg(context.groupId);
        // A file that is gone when a running state is loaded gives an error in the guest, and does not stop the VM.
        helper.arguments << u"--migration-on-error"_s << u"guest-error"_s;
        if (folder.readOnly) {
            helper.arguments << u"--readonly"_s;
        }
        helpers.append(helper);
    }
    if (config.agents.spice) {
        HelperCommand helper;
        helper.name = u"spice-agent (relay)"_s;
        helper.program = programs.launcher;
        helper.readySocket = spiceAgentSocket(context.runtimeDir);
        helper.arguments << u"--agent-relay"_s << spiceAgentVmSocket(context.runtimeDir) << helper.readySocket;
        helpers.append(helper);
    }
    return helpers;
}

} // namespace PlasmaVm::CommandLine
