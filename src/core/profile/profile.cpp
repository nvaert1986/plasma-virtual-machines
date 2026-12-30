// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "profile/profile.h"

#include "profile/appliances.h"

#include <KLocalizedString>

#include <QRegularExpression>
#include <QThread>

#include <sys/sysinfo.h>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Profiles
{

namespace
{

constexpr qint64 MiB = 1024LL * 1024;
constexpr qint64 GiB = 1024 * MiB;

/// The lines of the table in specification 003, section 3.6.
enum class Era {
    /// Windows 11, Server 2025 and whatever comes next.
    Windows11,
    /// Windows 10, Server 2016 to 2022.
    Windows10,
    /// Windows 8 and 8.1, Server 2012 and 2012 R2.
    Windows8,
    /// Windows Vista and 7, Server 2008 and 2008 R2: no driver for USB 3.
    WindowsVista,
    /// Windows XP, Server 2003.
    WindowsXp,
    Windows2000,
    WindowsNt,
    Windows95,
    /// Windows 98 can use a USB tablet.
    Windows98,
    WindowsMe,
    /// MS-DOS, FreeDOS and Windows 1 to 3.1.
    Dos,
    /// Everything else.
    Free,
};

Era windowsServerEra(int year, bool secondRelease)
{
    // The database writes them as win2k3, win2k8r2, win2k25.
    if (year >= 25) {
        return Era::Windows11;
    }
    if (year >= 16) {
        return Era::Windows10;
    }
    if (year >= 12) {
        return Era::Windows8;
    }
    if (year >= 8) {
        return Era::WindowsVista;
    }
    return secondRelease || year == 3 ? Era::WindowsXp : Era::Windows2000;
}

Era windowsEra(int version)
{
    if (version <= 3) {
        return Era::Dos;
    }
    if (version == 95) {
        return Era::Windows95;
    }
    if (version == 98) {
        return Era::Windows98;
    }
    if (version >= 11) {
        return Era::Windows11;
    }
    if (version == 10) {
        return Era::Windows10;
    }
    return version >= 8 ? Era::Windows8 : Era::WindowsVista;
}

Era eraOf(const OsEntry &os)
{
    if (os.id.startsWith(u"msdos"_s) || os.id.startsWith(u"freedos"_s)) {
        return Era::Dos;
    }
    if (os.family != OsFamily::Windows) {
        return Era::Free;
    }
    static const QRegularExpression server(u"^win2k([0-9]{1,3})(r2)?\\z"_s);
    static const QRegularExpression numbered(u"^win([0-9]{1,3})(\\.[0-9]{1,3})?\\z"_s);
    if (const QRegularExpressionMatch match = server.match(os.id); match.hasMatch()) {
        return windowsServerEra(match.captured(1).toInt(), match.hasCaptured(2));
    }
    if (const QRegularExpressionMatch match = numbered.match(os.id); match.hasMatch()) {
        return windowsEra(match.captured(1).toInt());
    }
    if (os.id == u"win2k"_s) {
        return Era::Windows2000;
    }
    if (os.id == u"winxp"_s) {
        return Era::WindowsXp;
    }
    if (os.id == u"winvista"_s) {
        return Era::WindowsVista;
    }
    if (os.id == u"winme"_s) {
        return Era::WindowsMe;
    }
    if (os.id.startsWith(u"winnt"_s)) {
        return Era::WindowsNt;
    }
    // "Other Windows", and names this version does not know.
    return Era::Windows10;
}

HardwareProfile windowsOnQ35(Era era, bool virtio, bool image32Bit, bool hasAgents)
{
    HardwareProfile profile;
    profile.clock = ClockBase::LocalTime;
    profile.hyperv = true;
    profile.disk = virtio ? DiskBus::VirtioScsi : DiskBus::Sata;
    profile.nic = virtio ? NicModel::VirtioNet : NicModel::E1000;
    // Without its driver this would only be an unknown device in the guest.
    profile.rng = virtio;
    // There are agents and drivers for Windows 7, Server 2008 R2 and later.
    profile.agents = hasAgents;
    profile.sound = SoundModel::Hda;
    // Secure Boot works from Windows 8 and Server 2012 on. The firmware is a 64-bit one and
    // starts no 32-bit Windows.
    if (era != Era::WindowsVista && !image32Bit) {
        profile.firmware = Firmware::Uefi;
        profile.secureBoot = true;
    }
    profile.tpm = era == Era::Windows11;
    profile.generationId = era != Era::WindowsVista;
    if (era == Era::WindowsVista) {
        profile.usbController = UsbController::Ehci;
    }
    return profile;
}

/// Everything from before Windows Vista.
HardwareProfile onI440fx(Era era)
{
    HardwareProfile profile;
    profile.chipset = Chipset::I440fx;
    profile.clock = ClockBase::LocalTime;
    profile.disk = DiskBus::Ide;
    profile.usbController = UsbController::Uhci;
    profile.rng = false;
    if (era == Era::WindowsXp || era == Era::Windows2000) {
        profile.nic = NicModel::Rtl8139;
        profile.video = era == Era::Windows2000 ? VideoModel::Cirrus : VideoModel::Vga;
        profile.sound = SoundModel::Ac97;
        return profile;
    }
    profile.nic = NicModel::Pcnet;
    profile.video = VideoModel::Cirrus;
    profile.sound = era == Era::WindowsMe ? SoundModel::Ac97 : SoundModel::Sb16;
    profile.cpu = CpuModel::Pentium;
    profile.tablet = era == Era::Windows98 || era == Era::WindowsMe;
    profile.floppies = 1;
    // Setup of Windows NT restarts only when the disk can start by itself, and its CD does not
    // ask for a key first: with the CD in front it would begin again every time.
    profile.removableFirst = era != Era::WindowsNt;
    return profile;
}

HardwareProfile freeSystem(const OsEntry &os)
{
    HardwareProfile profile;
    if (const Appliance *appliance = Appliances::find(os.id)) {
        // Its screen is a console, and it plays nothing.
        profile.agents = appliance->isCloudImage;
        return profile;
    }
    if (os.virtioDisk) {
        profile.video = os.virtioVideo ? VideoModel::Virtio : VideoModel::Vga;
        profile.sound = SoundModel::Hda;
        profile.agents = true;
        return profile;
    }
    profile.chipset = Chipset::I440fx;
    profile.disk = DiskBus::Ide;
    profile.nic = NicModel::E1000;
    profile.sound = SoundModel::Ac97;
    profile.usbController = UsbController::Uhci;
    profile.rng = false;
    return profile;
}

ResourceDefaults tableOf(Era era)
{
    switch (era) {
    case Era::Windows11:
        return {8192, 2, 80 * GiB};
    case Era::Windows10:
        return {4096, 2, 50 * GiB};
    case Era::Windows8:
    case Era::WindowsVista:
        return {2048, 2, 40 * GiB};
    case Era::WindowsXp:
    case Era::Windows2000:
        return {512, 1, 10 * GiB};
    case Era::WindowsNt:
    case Era::Windows95:
    case Era::Windows98:
    case Era::WindowsMe:
        return {128, 1, 2 * GiB};
    case Era::Dos:
        return {32, 1, 1 * GiB};
    case Era::Free:
        break;
    }
    return {};
}

} // namespace

HardwareProfile hardware(const OsEntry &os, bool driversCd)
{
    const Era era = eraOf(os);
    switch (era) {
    case Era::Windows11:
    case Era::Windows10:
        return windowsOnQ35(era, driversCd, os.image32Bit, true);
    case Era::Windows8:
    case Era::WindowsVista:
        return windowsOnQ35(era, false, os.image32Bit, os.id != u"winvista"_s && os.id != u"win2k8"_s);
    case Era::Free:
        return freeSystem(os);
    default:
        return onI440fx(era);
    }
}

HardwareProfile hardware(const QString &osId, bool driversCd)
{
    if (!osId.isEmpty()) {
        if (const std::optional<OsEntry> os = OsList::find(osId)) {
            return hardware(*os, driversCd);
        }
    }
    // Without a known system it is taken for a present-day Linux.
    HardwareProfile profile;
    profile.agents = true;
    return profile;
}

ResourceDefaults resources(const OsEntry &os, qint64 hostMemoryMiB, int hostCpus)
{
    const Era era = eraOf(os);
    ResourceDefaults result = tableOf(era);
    if (era == Era::Free) {
        result.memoryMiB = os.memoryMiB > 0 ? os.memoryMiB : result.memoryMiB;
        result.cpus = os.cpus > 0 ? os.cpus : result.cpus;
        result.diskBytes = os.diskBytes > 0 ? os.diskBytes : result.diskBytes;
    } else {
        // What the database recommends dates from the release of the system, so it can only
        // raise the table.
        if (os.memoryIsRecommended) {
            result.memoryMiB = std::max(result.memoryMiB, os.memoryMiB);
        }
        if (os.diskIsRecommended) {
            result.diskBytes = std::max(result.diskBytes, os.diskBytes);
        }
    }
    result.memoryMiB = std::clamp<qint64>(result.memoryMiB, 16, std::max<qint64>(hostMemoryMiB / 2, 16));
    result.cpus = std::clamp(result.cpus, 1, std::max(hostCpus / 2, 1));
    return result;
}

ResourceDefaults resources(const OsEntry &os)
{
    struct sysinfo info = {};
    qint64 hostMemoryMiB = 4096;
    if (sysinfo(&info) == 0) {
        hostMemoryMiB = static_cast<qint64>(info.totalram * info.mem_unit / static_cast<unsigned long>(MiB));
    }
    return resources(os, hostMemoryMiB, QThread::idealThreadCount());
}

DriverSource driverSource(const OsEntry &os)
{
    switch (eraOf(os)) {
    case Era::Windows11:
    case Era::Windows10:
        return DriverSource::Cd;
    case Era::Windows8:
    case Era::WindowsVista:
        return DriverSource::CdByChoice;
    case Era::WindowsXp:
        return DriverSource::Floppy;
    default:
        return DriverSource::None;
    }
}

QString driverFolder(const OsEntry &os)
{
    if (driverSource(os) == DriverSource::None) {
        return {};
    }
    static const QHash<QString, QString> folders{
        {u"winxp"_s, u"xp"_s},
        {u"winvista"_s, u"2k8"_s},
        {u"win7"_s, u"w7"_s},
        {u"win8"_s, u"w8"_s},
        {u"win8.1"_s, u"w8.1"_s},
        {u"win10"_s, u"w10"_s},
        {u"win11"_s, u"w11"_s},
        {u"win2k3r2"_s, u"2k3"_s},
    };
    if (const QString known = folders.value(os.id); !known.isEmpty()) {
        return known;
    }
    // Server versions carry the name they have in the database: 2k8r2, 2k19, 2k25.
    return os.id.startsWith(u"win2k"_s) ? os.id.sliced(3).replace(u"r2"_s, u"R2"_s) : QString();
}

QList<DriverNote> driverNotes(const OsEntry &os, DiskBus disk, NicModel nic, bool driversCd, bool isInstalled)
{
    if (const Appliance *appliance = Appliances::find(os.id)) {
        return {{false, appliance->note}};
    }
    const bool virtioDisk = !isInstalled && (disk == DiskBus::VirtioBlk || disk == DiskBus::VirtioScsi);
    const bool virtioNic = nic == NicModel::VirtioNet;
    if (os.family != OsFamily::Windows || (!virtioDisk && !virtioNic)) {
        return {};
    }
    switch (driverSource(os)) {
    case DriverSource::None:
        return {{true, i18n("There are no VirtIO drivers for this system, so it cannot use a VirtIO disk or network card.")}};
    case DriverSource::Floppy: {
        QList<DriverNote> notes;
        if (virtioDisk) {
            notes.append({true,
                          i18n("This system needs a VirtIO driver from a floppy disk to see the disk. Insert the image of an older virtio-win release in the "
                               "floppy drive, and press F6 when the installation starts.")});
        }
        if (virtioNic) {
            notes.append({true, i18n("The network card needs a VirtIO driver of an older virtio-win release, which is installed afterwards.")});
        }
        return notes;
    }
    case DriverSource::CdByChoice:
    case DriverSource::Cd:
        break;
    }
    if (!driversCd) {
        QStringList devices;
        if (virtioDisk) {
            devices.append(i18n("Microsoft Windows has no driver for a VirtIO disk. Without the CD with drivers its installer shows no disk."));
        }
        if (virtioNic) {
            devices.append(i18n("Microsoft Windows has no driver for a VirtIO network card. Without the CD with drivers there is no network."));
        }
        return {{true, devices.join(u' ')}};
    }
    QList<DriverNote> notes;
    if (virtioDisk) {
        const QString driver = disk == DiskBus::VirtioScsi ? u"vioscsi"_s : u"viostor"_s;
        const QString version = driverFolder(os);
        const QString folder = version.isEmpty() ? driver : driver + u'\\' + version + (os.image32Bit ? u"\\x86"_s : u"\\amd64"_s);
        notes.append(
            {false,
             i18n("The installer of Microsoft Windows shows no disk at first. Choose \"Load driver\" there, and then the folder %1 on the CD with drivers.",
                  folder)});
    }
    if (virtioNic) {
        notes.append({false, i18n("The network works after virtio-win-guest-tools.exe on the CD with drivers was run in Microsoft Windows.")});
    }
    return notes;
}

void fitToInstalledDisk(HardwareProfile &profile, const std::optional<OsEntry> &os, std::optional<DiskBus> before)
{
    if (!before) {
        if (os) {
            profile.disk = hardware(*os, false).disk;
        }
        return;
    }
    if (!Hardware::diskBuses(profile.chipset).contains(*before)) {
        // Only the older machine type has IDE, and only the newer one has SATA and NVMe.
        Hardware::fitTo(profile, profile.chipset == Chipset::Q35 ? Chipset::I440fx : Chipset::Q35);
    }
    profile.disk = *before;
}

QString connectionNote(const std::optional<OsEntry> &os, DiskBus disk, std::optional<DiskBus> before)
{
    if (before) {
        return *before == disk ? QString()
                               : i18n("The disk had the connection %1 before. The system on it may not start with %2, because it can miss the driver.",
                                      Hardware::label(*before),
                                      Hardware::label(disk));
    }
    if (!os || os->family != OsFamily::Windows || disk == DiskBus::Sata || disk == DiskBus::Ide) {
        return {};
    }
    return i18n("The system on the disk only starts with %1 when it has the driver already, so when the disk had this connection before.",
                Hardware::label(disk));
}

DiskBus diskBusFor(const VmConfig &config)
{
    return config.disks.isEmpty() ? Hardware::nearest(config.machine.chipset, hardware(config.os).disk) : config.disks.constFirst().bus;
}

NicModel nicModelFor(const VmConfig &config)
{
    const NicModel model = config.nics.isEmpty() ? hardware(config.os).nic : config.nics.constFirst().model;
    // There can be only one NE2000.
    if (model == NicModel::Ne2000 && !config.nics.isEmpty()) {
        return NicModel::Pcnet;
    }
    return Hardware::nearest(config.machine.chipset, model);
}

} // namespace PlasmaVm::Profiles
