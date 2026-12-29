// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config/hardware.h"

#include <KLocalizedString>

#include <algorithm>
#include <limits>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Hardware
{

Place placeOf(DiskBus bus)
{
    switch (bus) {
    case DiskBus::VirtioBlk:
    case DiskBus::Nvme:
        return Place::Express;
    // These share a card, see usedAddresses().
    case DiskBus::LsiSas:
    case DiskBus::Lsi53c895a:
    case DiskBus::MegaSas:
    case DiskBus::Pvscsi:
    case DiskBus::VirtioScsi:
    case DiskBus::Sata:
    case DiskBus::Ide:
    case DiskBus::Usb:
        break;
    }
    return Place::None;
}

Place placeOf(NicModel model)
{
    switch (model) {
    case NicModel::VirtioNet:
    case NicModel::E1000e:
    case NicModel::Vmxnet3:
    case NicModel::Igb:
        return Place::Express;
    case NicModel::E1000:
    case NicModel::Rtl8139:
    case NicModel::Pcnet:
    case NicModel::I82559:
    case NicModel::Tulip:
    case NicModel::Ne2000Pci:
        return Place::Conventional;
    case NicModel::Ne2000:
        break;
    }
    return Place::None;
}

Place placeOf(SoundModel model)
{
    switch (model) {
    case SoundModel::Hda:
    case SoundModel::Ac97:
    case SoundModel::Es1370:
        return Place::Conventional;
    case SoundModel::None:
    case SoundModel::Sb16:
    case SoundModel::Gus:
    case SoundModel::Adlib:
        break;
    }
    return Place::None;
}

QList<DiskBus> diskBuses(Chipset chipset)
{
    if (chipset == Chipset::I440fx) {
        return {DiskBus::Ide, DiskBus::VirtioScsi, DiskBus::VirtioBlk, DiskBus::LsiSas, DiskBus::Lsi53c895a, DiskBus::MegaSas, DiskBus::Pvscsi, DiskBus::Usb};
    }
    return {DiskBus::Sata,
            DiskBus::VirtioScsi,
            DiskBus::VirtioBlk,
            DiskBus::Nvme,
            DiskBus::LsiSas,
            DiskBus::Lsi53c895a,
            DiskBus::MegaSas,
            DiskBus::Pvscsi,
            DiskBus::Usb};
}

QList<NicModel> nicModels(Chipset chipset)
{
    if (chipset == Chipset::I440fx) {
        return {NicModel::VirtioNet,
                NicModel::E1000,
                NicModel::Rtl8139,
                NicModel::Pcnet,
                NicModel::I82559,
                NicModel::Tulip,
                NicModel::Vmxnet3,
                NicModel::Ne2000Pci,
                NicModel::Ne2000};
    }
    return {NicModel::VirtioNet,
            NicModel::E1000,
            NicModel::E1000e,
            NicModel::Igb,
            NicModel::Rtl8139,
            NicModel::Pcnet,
            NicModel::I82559,
            NicModel::Tulip,
            NicModel::Vmxnet3,
            NicModel::Ne2000Pci};
}

QList<HypervFunction> hypervFunctions()
{
    return {
        {u"hv-stimer-direct"_s,
         i18n("Direct timers"),
         i18n("A timer that ran out reaches the guest as an interrupt at once. It costs less time than with a message.")},
        {u"hv-xmm-input"_s, i18n("Fast calls"), i18n("The guest passes more to Hyper-V in the registers of the processor, without a detour through memory.")},
        {u"hv-tlbflush-ext"_s,
         i18n("Precise clearing of addresses"),
         i18n("The guest clears only the addresses that changed on other processors, and not all of them.")},
        {u"hv-tlbflush-direct"_s,
         i18n("Direct clearing for nested virtual machines"),
         i18n("Hyper-V in the guest clears addresses of its own virtual machines without help from this computer. For nested virtualization.")},
        {u"hv-emsr-bitmap"_s,
         i18n("Shared list of registers for nested virtual machines"),
         i18n("Less work each time a nested virtual machine stops for Hyper-V in the guest. For nested virtualization.")},
        {u"hv-evmcs"_s,
         i18n("Shared state for nested virtual machines"),
         i18n("Makes Hyper-V, WSL 2 and memory integrity in the guest much faster on an Intel processor. For nested virtualization.")},
        {u"hv-apicv"_s,
         i18n("Interrupts in the processor"),
         i18n("Tells the guest to leave interrupts to the processor (APICv or AVIC), when this computer can do so.")},
        {u"hv-reenlightenment"_s,
         i18n("Message after a change of the clock"),
         i18n("Tells Hyper-V in the guest that the clock of the processor has another speed. For nested virtualization. Snapshots cannot keep the running "
              "state then."),
         true},
        {u"hv-crash"_s, i18n("Report of a crash"), i18n("Microsoft Windows gives the code of a blue screen to QEMU, which writes it in its log.")},
        {u"hv-no-nonarch-coresharing"_s,
         i18n("Tell about shared cores"),
         i18n("The guest learns whether its processors can share a core of this computer without its knowledge, which counts for its protection against "
              "leaks. Snapshots cannot keep the running state then."),
         true},
    };
}

QString hypervStateObstacle(const VmConfig &config)
{
    if (!config.cpu.hyperv) {
        return {};
    }
    const QList<HypervFunction> functions = hypervFunctions();
    const auto found = std::ranges::find_if(functions, [&config](const HypervFunction &function) {
        return function.preventsState && config.cpu.hypervFunctions.contains(function.name);
    });
    return found == functions.end()
        ? QString()
        : i18n("The running state cannot be saved with the function of Hyper-V \"%1\". Make a snapshot of the disks only, or switch it off.", found->label);
}

QString stateObstacle(const VmConfig &config)
{
    if (!config.cards.isEmpty()) {
        return i18n("The running state cannot be saved while the virtual machine has a card of this computer. Make a snapshot of the disks only.");
    }
    if (config.video.acceleration) {
        return i18n("The running state cannot be saved with 3D acceleration. Make a snapshot of the disks only, or switch it off.");
    }
    return hypervStateObstacle(config);
}

QList<SoundModel> soundModels(Chipset chipset)
{
    QList<SoundModel> models{SoundModel::None, SoundModel::Hda, SoundModel::Ac97, SoundModel::Es1370};
    if (chipset == Chipset::I440fx) {
        models << SoundModel::Sb16 << SoundModel::Adlib << SoundModel::Gus;
    }
    return models;
}

QList<DiskCache> diskCaches()
{
    return {DiskCache::Standard, DiskCache::None, DiskCache::WriteThrough, DiskCache::DirectSync, DiskCache::Unsafe};
}

QList<VideoModel> videoModels()
{
    return {VideoModel::Vga, VideoModel::Virtio, VideoModel::Qxl, VideoModel::Cirrus, VideoModel::None};
}

QList<UsbController> usbControllers()
{
    return {UsbController::Xhci, UsbController::Ehci, UsbController::Uhci};
}

QList<CpuModel> cpuModels(Accel accel)
{
    // Known to every QEMU from 10.0 on; the newest first, by maker.
    QList<CpuModel> models{
        CpuModel::Max,        CpuModel::GraniteRapids,     CpuModel::SierraForest,  CpuModel::SapphireRapids, CpuModel::IcelakeServer,
        CpuModel::Cooperlake, CpuModel::CascadelakeServer, CpuModel::SkylakeServer, CpuModel::SkylakeClient,  CpuModel::Broadwell,
        CpuModel::Haswell,    CpuModel::IvyBridge,         CpuModel::SandyBridge,   CpuModel::Westmere,       CpuModel::Nehalem,
        CpuModel::Penryn,     CpuModel::Core2Duo,          CpuModel::Pentium3,      CpuModel::Pentium,        CpuModel::I486,
        CpuModel::EpycGenoa,  CpuModel::EpycMilan,         CpuModel::EpycRome,      CpuModel::Epyc,           CpuModel::OpteronG5,
        CpuModel::OpteronG4,  CpuModel::OpteronG3,         CpuModel::Kvm64,
    };
    if (accel == Accel::Kvm) {
        models.prepend(CpuModel::Host);
    }
    return models;
}

QString processors(const CpuConfig &cpu)
{
    QStringList parts;
    if (cpu.sockets > 1 || cpu.threads > 1) {
        parts << i18nc("part of a list", "sockets: %1", cpu.sockets) << i18nc("part of a list", "cores for each: %1", cpu.cores);
    }
    if (cpu.threads > 1) {
        parts << i18nc("part of a list", "threads for each core: %1", cpu.threads);
    }
    if (cpu.numa) {
        parts << i18nc("part of a list", "NUMA");
    }
    const QString total = QString::number(cpu.total());
    return parts.isEmpty() ? total : i18nc("the number of processors and how they are divided", "%1 (%2)", total, parts.join(u", "_s));
}

QString cpuModelHint()
{
    return i18nc("@info:tooltip",
                 "\"Same as this computer (local)\" is the fastest. Functions of another model that this computer does not have are left out. Some old systems "
                 "stop on a modern processor.");
}

DiskBus nearest(Chipset chipset, DiskBus bus)
{
    return diskBuses(chipset).contains(bus) ? bus : cdromBus(chipset);
}

NicModel nearest(Chipset chipset, NicModel model)
{
    if (nicModels(chipset).contains(model)) {
        return model;
    }
    return model == NicModel::Ne2000 ? NicModel::Ne2000Pci : NicModel::E1000;
}

SoundModel nearest(Chipset chipset, SoundModel model)
{
    return soundModels(chipset).contains(model) ? model : SoundModel::Ac97;
}

void fitTo(HardwareProfile &profile, Chipset chipset)
{
    profile.chipset = chipset;
    profile.disk = nearest(chipset, profile.disk);
    profile.nic = nearest(chipset, profile.nic);
    profile.sound = nearest(chipset, profile.sound);
    if (chipset == Chipset::Q35) {
        profile.floppies = 0;
    } else {
        profile.secureBoot = false;
        profile.tpm = false;
    }
}

int scsiCardUnits(DiskBus bus)
{
    switch (bus) {
    case DiskBus::LsiSas:
        return 8;
    case DiskBus::Lsi53c895a:
        // Number 7 is the card itself.
        return 7;
    case DiskBus::MegaSas:
        return 32;
    case DiskBus::Pvscsi:
        return 16;
    default:
        return 0;
    }
}

bool canStartFrom(DiskBus bus, Firmware firmware)
{
    // OVMF has drivers for three of these cards, but they are off unless the distribution switches
    // them on, and there is none for the MegaRAID. SeaBIOS sees the disk of the SAS 1068 but hands
    // over damaged data. See docs/decisions.md, D42.
    return scsiCardUnits(bus) == 0 || (firmware == Firmware::Bios && bus != DiskBus::LsiSas);
}

QString startNote(DiskBus bus, Firmware firmware)
{
    if (canStartFrom(bus, firmware)) {
        return {};
    }
    if (bus == DiskBus::LsiSas) {
        return i18n("A virtual machine cannot start from a disk on %1. Use it for an additional disk.", label(bus));
    }
    return i18n("UEFI firmware usually has no driver for %1, so the virtual machine does not start from this disk. Use BIOS, or another connection.",
                label(bus));
}

QString startNote(const VmConfig &config)
{
    static constexpr int NotInOrder = std::numeric_limits<int>::max();
    const auto position = [](const DiskConfig &disk) {
        return disk.bootIndex.value_or(NotInOrder);
    };
    const auto first = std::ranges::min_element(config.disks, {}, position);
    if (first == config.disks.end() || position(*first) == NotInOrder) {
        return {};
    }
    return startNote(first->bus, config.machine.firmware);
}

bool hasUsbController(const VmConfig &config)
{
    return config.input.tablet || !config.usbDevices.isEmpty() || std::ranges::contains(config.disks, DiskBus::Usb, &DiskConfig::bus);
}

int usbPorts(const InputConfig &input)
{
    switch (input.usbController) {
    case UsbController::Xhci:
        return input.usbPorts;
    case UsbController::Ehci:
        return 6;
    case UsbController::Uhci:
        break;
    }
    return 2;
}

int usedUsbPorts(const VmConfig &config)
{
    const auto sticks = std::ranges::count(config.disks, DiskBus::Usb, &DiskConfig::bus);
    return static_cast<int>((config.input.tablet ? 1 : 0) + config.usbDevices.size() + sticks);
}

bool needsSharedMemory(const VmConfig &config)
{
    return std::ranges::contains(config.sharedFolders, ShareWay::Virtiofs, &SharedFolderConfig::way);
}

bool canBeReadOnly(DiskBus bus)
{
    return bus != DiskBus::Sata && bus != DiskBus::Ide;
}

DiskBus cdromBus(Chipset chipset)
{
    return chipset == Chipset::I440fx ? DiskBus::Ide : DiskBus::Sata;
}

int controllerPorts(Chipset chipset)
{
    return chipset == Chipset::I440fx ? 4 : 6;
}

QString label(Chipset chipset)
{
    switch (chipset) {
    case Chipset::Q35:
        return i18nc("machine type", "Q35 (2009, for newer systems)");
    case Chipset::I440fx:
        return i18nc("machine type", "i440FX (1996, for older systems)");
    }
    return {};
}

QString label(Firmware firmware)
{
    switch (firmware) {
    case Firmware::Bios:
        return i18nc("firmware", "BIOS");
    case Firmware::Uefi:
        return i18nc("firmware", "UEFI");
    }
    return {};
}

QString label(DiskBus bus)
{
    switch (bus) {
    case DiskBus::VirtioBlk:
        return i18nc("disk connection", "VirtIO Block");
    case DiskBus::VirtioScsi:
        return i18nc("disk connection", "VirtIO SCSI");
    case DiskBus::Sata:
        return i18nc("disk connection", "SATA");
    case DiskBus::Nvme:
        return i18nc("disk connection", "NVMe");
    case DiskBus::Ide:
        return i18nc("disk connection", "IDE");
    case DiskBus::LsiSas:
        return i18nc("disk connection", "LSI Logic SAS 1068");
    case DiskBus::Lsi53c895a:
        return i18nc("disk connection", "LSI 53C895A SCSI");
    case DiskBus::MegaSas:
        return i18nc("disk connection", "LSI MegaRAID SAS");
    case DiskBus::Pvscsi:
        return i18nc("disk connection", "VMware PVSCSI");
    case DiskBus::Usb:
        return i18nc("disk connection", "USB stick");
    }
    return {};
}

QString label(NicModel model)
{
    switch (model) {
    case NicModel::VirtioNet:
        return i18nc("network card", "VirtIO");
    case NicModel::E1000e:
        return i18nc("network card", "Intel E1000E");
    case NicModel::E1000:
        return i18nc("network card", "Intel E1000");
    case NicModel::Rtl8139:
        return i18nc("network card", "Realtek RTL8139");
    case NicModel::Pcnet:
        return i18nc("network card", "AMD PCnet");
    case NicModel::Vmxnet3:
        return i18nc("network card", "VMware VMXNET3");
    case NicModel::Ne2000:
        return i18nc("network card", "NE2000 (ISA)");
    case NicModel::Igb:
        return i18nc("network card", "Intel 82576 (igb)");
    case NicModel::I82559:
        return i18nc("network card", "Intel PRO/100 (82559)");
    case NicModel::Tulip:
        return i18nc("network card", "Digital 21143 (Tulip)");
    case NicModel::Ne2000Pci:
        return i18nc("network card", "NE2000 (PCI)");
    }
    return {};
}

QString label(VideoModel model)
{
    switch (model) {
    case VideoModel::Vga:
        return i18nc("display adapter", "Standard VGA");
    case VideoModel::Virtio:
        return i18nc("display adapter", "VirtIO");
    case VideoModel::Cirrus:
        return i18nc("display adapter", "Cirrus Logic");
    case VideoModel::Qxl:
        return i18nc("display adapter", "QXL");
    case VideoModel::None:
        return i18nc("display adapter", "None (serial port only)");
    }
    return {};
}

QString label(SoundModel model)
{
    switch (model) {
    case SoundModel::None:
        return i18nc("sound card", "None");
    case SoundModel::Hda:
        return i18nc("sound card", "Intel HD Audio");
    case SoundModel::Ac97:
        return i18nc("sound card", "Intel AC97");
    case SoundModel::Es1370:
        return i18nc("sound card", "Ensoniq ES1370");
    case SoundModel::Sb16:
        return i18nc("sound card", "Sound Blaster 16");
    case SoundModel::Gus:
        return i18nc("sound card", "Gravis Ultrasound");
    case SoundModel::Adlib:
        return i18nc("sound card", "AdLib");
    }
    return {};
}

QString label(CpuModel model)
{
    switch (model) {
    case CpuModel::Host:
        return i18nc("processor model", "Same as this computer (local)");
    case CpuModel::Max:
        return i18nc("processor model", "Everything QEMU can offer");
    case CpuModel::Core2Duo:
        return i18nc("processor model", "Intel Core 2 Duo (2006)");
    case CpuModel::Pentium3:
        return i18nc("processor model", "Intel Pentium III (1999)");
    case CpuModel::Pentium:
        return i18nc("processor model", "Intel Pentium (1993)");
    case CpuModel::I486:
        return i18nc("processor model", "Intel 486 (1989)");
    case CpuModel::GraniteRapids:
        return i18nc("processor model", "Intel Xeon 6, Granite Rapids (2024)");
    case CpuModel::SierraForest:
        return i18nc("processor model", "Intel Xeon 6 E-cores, Sierra Forest (2024)");
    case CpuModel::SapphireRapids:
        return i18nc("processor model", "Intel Xeon, Sapphire Rapids (2023)");
    case CpuModel::IcelakeServer:
        return i18nc("processor model", "Intel Xeon, Ice Lake (2021)");
    case CpuModel::Cooperlake:
        return i18nc("processor model", "Intel Xeon, Cooper Lake (2020)");
    case CpuModel::CascadelakeServer:
        return i18nc("processor model", "Intel Xeon, Cascade Lake (2019)");
    case CpuModel::SkylakeServer:
        return i18nc("processor model", "Intel Xeon, Skylake (2017)");
    case CpuModel::SkylakeClient:
        return i18nc("processor model", "Intel Core, Skylake (2015)");
    case CpuModel::Broadwell:
        return i18nc("processor model", "Intel Core, Broadwell (2014)");
    case CpuModel::Haswell:
        return i18nc("processor model", "Intel Core, Haswell (2013)");
    case CpuModel::IvyBridge:
        return i18nc("processor model", "Intel Core, Ivy Bridge (2012)");
    case CpuModel::SandyBridge:
        return i18nc("processor model", "Intel Core, Sandy Bridge (2011)");
    case CpuModel::Westmere:
        return i18nc("processor model", "Intel Core, Westmere (2010)");
    case CpuModel::Nehalem:
        return i18nc("processor model", "Intel Core, Nehalem (2008)");
    case CpuModel::Penryn:
        return i18nc("processor model", "Intel Core 2, Penryn (2007)");
    case CpuModel::EpycGenoa:
        return i18nc("processor model", "AMD EPYC, Genoa (2022)");
    case CpuModel::EpycMilan:
        return i18nc("processor model", "AMD EPYC, Milan (2021)");
    case CpuModel::EpycRome:
        return i18nc("processor model", "AMD EPYC, Rome (2019)");
    case CpuModel::Epyc:
        return i18nc("processor model", "AMD EPYC, Naples (2017)");
    case CpuModel::OpteronG5:
        return i18nc("processor model", "AMD Opteron, Piledriver (2012)");
    case CpuModel::OpteronG4:
        return i18nc("processor model", "AMD Opteron, Bulldozer (2011)");
    case CpuModel::OpteronG3:
        return i18nc("processor model", "AMD Opteron, K10 (2007)");
    case CpuModel::Kvm64:
        return i18nc("processor model", "Any 64-bit processor");
    }
    return {};
}

QString label(UsbController controller)
{
    switch (controller) {
    case UsbController::Xhci:
        return i18nc("USB controller", "USB 3 (Microsoft Windows 8 and later)");
    case UsbController::Ehci:
        return i18nc("USB controller", "USB 2 (Microsoft Windows Vista and 7)");
    case UsbController::Uhci:
        return i18nc("USB controller", "USB 1 (Microsoft Windows XP and earlier)");
    }
    return {};
}

QString label(ShareWay way)
{
    switch (way) {
    case ShareWay::Virtiofs:
        return i18nc("way to share a folder", "virtiofs (Linux from 5.4, Microsoft Windows from 8)");
    case ShareWay::NineP:
        return i18nc("way to share a folder", "9p (older Linux)");
    }
    return {};
}

QString label(Iommu iommu)
{
    switch (iommu) {
    case Iommu::None:
        return i18nc("IOMMU", "None");
    case Iommu::Intel:
        return i18nc("IOMMU", "Intel VT-d (Linux and Microsoft Windows)");
    case Iommu::Virtio:
        return i18nc("IOMMU", "VirtIO (Linux)");
    }
    return {};
}

QStringList usualCertificates()
{
    return {u"id-cert"_s, u"signing-cert"_s, u"encryption-cert"_s};
}

QString label(CardSource source)
{
    switch (source) {
    case CardSource::None:
        return i18nc("@item:inlistbox smartcard reader", "None");
    case CardSource::Reader:
        return i18nc("@item:inlistbox smartcard reader", "With the card in the reader of this computer");
    case CardSource::Certificates:
        return i18nc("@item:inlistbox smartcard reader", "With certificates from a folder");
    }
    return {};
}

QString label(WatchdogAction action)
{
    switch (action) {
    case WatchdogAction::Reset:
        return i18nc("watchdog", "Reset it");
    case WatchdogAction::PowerOff:
        return i18nc("watchdog", "Turn it off");
    case WatchdogAction::Pause:
        return i18nc("watchdog", "Pause it");
    case WatchdogAction::Report:
        return i18nc("watchdog", "Only report it");
    }
    return {};
}

QString label(DiskCache cache)
{
    switch (cache) {
    case DiskCache::Standard:
        return i18nc("cache mode of a disk", "Standard (safe, uses the memory of this computer)");
    case DiskCache::None:
        return i18nc("cache mode of a disk", "None (safe, straight to the disk)");
    case DiskCache::WriteThrough:
        return i18nc("cache mode of a disk", "Write-through (very safe, slow writes)");
    case DiskCache::DirectSync:
        return i18nc("cache mode of a disk", "Direct sync (very safe, slowest)");
    case DiskCache::Unsafe:
        return i18nc("cache mode of a disk", "Unsafe (fast, a crash can destroy the disk)");
    }
    return {};
}

bool canHaveIoThread(DiskBus bus)
{
    return bus == DiskBus::VirtioBlk || bus == DiskBus::VirtioScsi;
}

bool canBeSsd(DiskBus bus)
{
    return bus != DiskBus::VirtioBlk && bus != DiskBus::Nvme && bus != DiskBus::Usb;
}

bool ssdByDefault(DiskBus bus)
{
    return bus != DiskBus::Ide;
}

bool canHaveMtu(const NicConfig &nic)
{
    return nic.model == NicModel::VirtioNet || nic.backend == NicBackend::Passt;
}

QList<UsedAddress> usedAddresses(const VmConfig &config)
{
    QList<UsedAddress> used;
    if (config.machine.pciBridge) {
        used.append({PciAddress{*config.machine.pciBridge, 0, 0}, Place::Express, u"$.machine.pciBridge"_s});
    }
    for (qsizetype i = 0; i < config.disks.size(); ++i) {
        if (placeOf(config.disks.at(i).bus) != Place::None) {
            used.append({config.disks.at(i).pci, placeOf(config.disks.at(i).bus), u"$.disks[%1].pci"_s.arg(i)});
        }
    }
    if (config.scsiController) {
        used.append({*config.scsiController, Place::Express, u"$.scsi.pci"_s});
    }
    for (qsizetype i = 0; i < config.scsiCards.size(); ++i) {
        used.append({config.scsiCards.at(i).pci, Place::Conventional, u"$.scsiCards[%1].pci"_s.arg(i)});
    }
    for (qsizetype i = 0; i < config.nics.size(); ++i) {
        if (placeOf(config.nics.at(i).model) != Place::None) {
            used.append({config.nics.at(i).pci, placeOf(config.nics.at(i).model), u"$.nics[%1].pci"_s.arg(i)});
        }
    }
    if (config.memory.balloon) {
        used.append({*config.memory.balloon, Place::Express, u"$.memory.balloon"_s});
    }
    if (config.watchdog.pci) {
        used.append({*config.watchdog.pci, Place::Conventional, u"$.watchdog.pci"_s});
    }
    for (qsizetype i = 0; i < config.cards.size(); ++i) {
        used.append({config.cards.at(i).pci, Place::Express, u"$.cards[%1].pci"_s.arg(i)});
    }
    if (config.vsock.pci) {
        used.append({*config.vsock.pci, Place::Express, u"$.vsock.pci"_s});
    }
    if (config.smartcard.pci) {
        used.append({*config.smartcard.pci, Place::Conventional, u"$.smartcard.pci"_s});
    }
    if (config.memoryBlock.pci) {
        used.append({*config.memoryBlock.pci, Place::Conventional, u"$.memoryBlock.pci"_s});
    }
    if (config.rng.pci) {
        used.append({*config.rng.pci, Place::Express, u"$.rng.pci"_s});
    }
    if (config.agents.pci) {
        used.append({*config.agents.pci, Place::Express, u"$.guestAgents.pci"_s});
    }
    for (qsizetype i = 0; i < config.sharedFolders.size(); ++i) {
        used.append({config.sharedFolders.at(i).pci, Place::Express, u"$.sharedFolders[%1].pci"_s.arg(i)});
    }
    if (config.sound.pci) {
        used.append({*config.sound.pci, Place::Conventional, u"$.sound.pci"_s});
    }
    return used;
}

QList<int> guestPosition(const VmConfig &config, const PciAddress &address)
{
    QString bus = address.bus;
    QList<int> position{address.slot, address.function};
    if (config.machine.pciBridge && bus == PciBridgeId) {
        bus = *config.machine.pciBridge;
    }
    if (const auto port = std::ranges::find(config.machine.pciPorts, bus, &PciPort::id); port != config.machine.pciPorts.end()) {
        position = QList<int>{port->slot, port->function} + position;
    }
    return position;
}

QStringList guestNicOrder(const VmConfig &config)
{
    QList<std::pair<QList<int>, QString>> found;
    QStringList last;
    for (const NicConfig &nic : config.nics) {
        if (placeOf(nic.model) == Place::None) {
            last.append(nic.id);
        } else {
            found.append({guestPosition(config, nic.pci), nic.id});
        }
    }
    std::ranges::stable_sort(found, {}, &std::pair<QList<int>, QString>::first);
    QStringList order;
    for (const auto &entry : std::as_const(found)) {
        order.append(entry.second);
    }
    return order + last;
}

} // namespace PlasmaVm::Hardware
