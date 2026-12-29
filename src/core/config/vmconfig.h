// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/jsonreader.h"
#include "switch/linksimulator.h"
#include "util/result.h"

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUuid>

#include <optional>

namespace PlasmaVm
{

/// Format version written by this version of the application.
inline constexpr int CurrentFormatVersion = 16;

/// Largest configuration file that is accepted.
inline constexpr qint64 MaxConfigBytes = 1024LL * 1024;

/// Location of a device on a PCI bus. On Q35 `bus` names a root port of the VM, or the PCI
/// bridge (PciBridgeId); on i440FX it is the only bus (I440fxBus).
struct PciAddress {
    QString bus;
    int slot = 0;
    int function = 0;

    friend bool operator==(const PciAddress &, const PciAddress &) = default;
};

/// A PCIe root port on the root bus of a q35 machine.
struct PciPort {
    QString id;
    int slot = 0;
    int function = 0;
    int chassis = 0;

    friend bool operator==(const PciPort &, const PciPort &) = default;
};

enum class Chipset {
    Q35,
    I440fx
};
enum class Accel {
    Kvm,
    Tcg
};
enum class Firmware {
    Bios,
    Uefi
};
enum class ClockBase {
    Utc,
    LocalTime
};
enum class CpuModel {
    Host,
    Max,
    I486,
    Pentium,
    Pentium3,
    Core2Duo,
    GraniteRapids,
    SierraForest,
    SapphireRapids,
    IcelakeServer,
    Cooperlake,
    CascadelakeServer,
    SkylakeServer,
    SkylakeClient,
    Broadwell,
    Haswell,
    IvyBridge,
    SandyBridge,
    Westmere,
    Nehalem,
    Penryn,
    EpycGenoa,
    EpycMilan,
    EpycRome,
    Epyc,
    OpteronG5,
    OpteronG4,
    OpteronG3,
    Kvm64,
};
enum class DiskBus {
    VirtioBlk,
    VirtioScsi,
    Sata,
    Nvme,
    Ide,
    LsiSas,
    Lsi53c895a,
    MegaSas,
    Pvscsi,
    Usb
};
enum class DiskFormat {
    Qcow2,
    Raw
};
/// How writes of the guest reach the disk of this computer (STO-8).
enum class DiskCache {
    Standard,
    None,
    WriteThrough,
    DirectSync,
    Unsafe
};
enum class NicModel {
    VirtioNet,
    E1000e,
    E1000,
    Rtl8139,
    Pcnet,
    Vmxnet3,
    Ne2000,
    Igb,
    I82559,
    Tulip,
    Ne2000Pci
};
enum class NicBackend {
    None,
    Passt,
    Bridge,
    Internal
};
enum class ForwardProtocol {
    Tcp,
    Udp
};
enum class SerialBackend {
    Socket,
    Host
};
enum class VideoModel {
    Vga,
    Virtio,
    Cirrus,
    None,
    Qxl
};
enum class SoundModel {
    None,
    Hda,
    Ac97,
    Es1370,
    Sb16,
    Gus,
    Adlib
};
enum class SoundOutput {
    Off,
    PipeWire
};
enum class UsbController {
    Xhci,
    Ehci,
    Uhci
};
/// How a USB device of this computer is found: as itself, or as whatever is in one port (USB-2).
enum class UsbMatch {
    Device,
    Port
};
/// How a folder of this computer reaches the guest (SHR-4).
enum class ShareWay {
    Virtiofs,
    NineP
};

/// The IOMMU that the guest finds (ADV-7).
enum class Iommu {
    None,
    Intel,
    Virtio
};
/// What happens when the guest does not answer its watchdog any more (ADV-8).
enum class WatchdogAction {
    Reset,
    PowerOff,
    Pause,
    Report
};

/// Bus names used in addresses that do not name a root port.
inline constexpr QLatin1StringView I440fxBus{"pci.0"};
inline constexpr QLatin1StringView PciBridgeId{"pci1"};
inline constexpr QLatin1StringView Q35RootBus{"pcie.0"};

struct MachineConfig {
    Chipset chipset = Chipset::Q35;
    QString version;
    Accel accel = Accel::Kvm;
    Firmware firmware = Firmware::Bios;
    ClockBase clock = ClockBase::Utc;
    /// Q35 only.
    QList<PciPort> pciPorts;
    /// The root port with the bridge for older PCI cards; Q35 only, added when needed.
    std::optional<QString> pciBridge;
    /// Q35 only.
    Iommu iommu = Iommu::None;
    /// What Windows compares to notice that it was put back or copied (ADV-10).
    std::optional<QUuid> generationId = {};

    friend bool operator==(const MachineConfig &, const MachineConfig &) = default;
};

/// Present exactly when the firmware is UEFI.
struct UefiConfig {
    bool secureBoot = false;
    /// The VM's own copy of the variable store.
    QString variables;
    DiskFormat format = DiskFormat::Qcow2;
    /// Size of the variable store as the guest sees it. Together with the format it tells
    /// which firmware images fit when the distribution has moved or replaced them (FW-2).
    qint64 sizeBytes = 540672;

    friend bool operator==(const UefiConfig &, const UefiConfig &) = default;
};

struct TpmConfig {
    bool enabled = false;

    friend bool operator==(const TpmConfig &, const TpmConfig &) = default;
};

/// A function of the processor that differs from what the model has (ADV-2).
struct CpuFeature {
    /// As QEMU calls it.
    QString name;
    bool enabled = false;

    friend bool operator==(const CpuFeature &, const CpuFeature &) = default;
};

struct CpuConfig {
    CpuModel model = CpuModel::Host;
    /// QEMU's Hyper-V functions, for Windows Vista and later (HW-6).
    bool hyperv = false;
    /// More of them by the names of QEMU, in the order of Hardware::hypervFunctions() (ADV-13).
    QStringList hypervFunctions = {};
    int sockets = 1;
    int cores = 1;
    int threads = 1;
    /// Each socket is a NUMA node with an equal share of the memory (HW-12).
    bool numa = false;
    /// How many of them the guest has, for a VM where that can change while it runs (PLUG-7).
    /// 0 when it cannot, and then it has all.
    int inUse = 0;
    QList<CpuFeature> features = {};

    [[nodiscard]] int total() const
    {
        return sockets * cores * threads;
    }
    /// What the guest finds at the start.
    [[nodiscard]] int atStart() const
    {
        return inUse == 0 ? total() : inUse;
    }

    friend bool operator==(const CpuConfig &, const CpuConfig &) = default;
};

struct MemoryConfig {
    qint64 sizeMiB = 0;
    /// How far it can grow while the VM runs (PLUG-8). 0 when it cannot.
    qint64 maximumMiB = 0;
    /// The VirtIO balloon, present when memory can go back to this computer (HW-15).
    std::optional<PciAddress> balloon;

    friend bool operator==(const MemoryConfig &, const MemoryConfig &) = default;
};

/// What tells one physical disk from another, compared at every start (PHY-2).
struct PhysicalDiskIdentity {
    qint64 sizeBytes = 0;
    /// Empty for a disk without one.
    QString serial;

    friend bool operator==(const PhysicalDiskIdentity &, const PhysicalDiskIdentity &) = default;
};

/// The most a disk may do in a second (STO-10). 0 for no limit. A limit for the total excludes the others.
struct DiskLimits {
    qint64 totalKiB = 0;
    qint64 readKiB = 0;
    qint64 writeKiB = 0;
    qint64 totalOperations = 0;
    qint64 readOperations = 0;
    qint64 writeOperations = 0;

    friend bool operator==(const DiskLimits &, const DiskLimits &) = default;
};

struct DiskConfig {
    QString id;
    DiskBus bus = DiskBus::VirtioBlk;
    QString file;
    DiskFormat format = DiskFormat::Qcow2;
    bool readOnly = false;
    bool discard = true;
    DiskCache cache = DiskCache::Standard;
    /// Shown to the guest as an SSD. Only SATA, IDE and SCSI disks can say so.
    bool ssd = true;
    /// A thread of its own in QEMU; VirtIO only.
    bool ioThread = false;
    std::optional<int> bootIndex;
    /// For VirtIO Block and NVMe.
    PciAddress pci;
    /// For the others: the port of the SATA, IDE or USB controller, or the SCSI number.
    int unit = 0;
    /// Present for a whole disk of this computer. Its file is then a name in /dev/disk/by-id (PHY-1).
    std::optional<PhysicalDiskIdentity> physical = {};
    DiskLimits limits = {};
    /// The image is in a LUKS container, so that it needs a password (STO-11).
    bool encrypted = false;

    friend bool operator==(const DiskConfig &, const DiskConfig &) = default;
};

/// A CD-ROM drive on the chipset's own SATA (Q35) or IDE (i440FX) controller (CD-1, HW-8).
struct CdromConfig {
    QString id;
    /// Port of that controller, shared with the disks on it.
    int unit = 0;
    /// The ISO file in the drive; empty for an empty drive.
    QString file;
    std::optional<int> bootIndex;

    friend bool operator==(const CdromConfig &, const CdromConfig &) = default;
};

/// A floppy drive (HW-7); i440FX only.
struct FloppyConfig {
    QString id;
    int unit = 0;
    /// The image in the drive; empty for an empty drive.
    QString file;
    bool readOnly = false;
    std::optional<int> bootIndex;

    friend bool operator==(const FloppyConfig &, const FloppyConfig &) = default;
};

struct PortForward {
    ForwardProtocol protocol = ForwardProtocol::Tcp;
    QString hostAddress;
    int hostPort = 0;
    int guestPort = 0;

    friend bool operator==(const PortForward &, const PortForward &) = default;
};

/// What the port of a card in an internal network is for.
enum class PortUse {
    /// The card gets all frames, tagged ones included.
    All,
    /// It is in one VLAN (NET-24).
    Vlan,
    /// It gets some VLANs, with their tags (NET-34).
    Trunk,
    /// It gets copies of the traffic of another card or of a VLAN (NET-33).
    Mirror,
};

/// With PortUse::Mirror: a VLAN, or the network card @p nic of the virtual machine @p vm.
struct MirrorSource {
    int vlan = 0;
    QUuid vm = {};
    QString nic = {};

    friend bool operator==(const MirrorSource &, const MirrorSource &) = default;
};

/// The port of a card in an internal network.
struct NetworkPort {
    PortUse use = PortUse::All;
    /// With Vlan: that VLAN. With Trunk: the VLAN that has no tag there, or 0 for none.
    int vlan = 0;
    /// With Trunk: the VLANs with a tag, such as "10,20-30".
    QString trunk = {};
    MirrorSource mirror = {};
    /// How bad the cable is, in each direction (NET-31).
    LinkQuality toGuest = {};
    LinkQuality fromGuest = {};

    friend bool operator==(const NetworkPort &, const NetworkPort &) = default;
};

struct NicConfig {
    QString id;
    NicModel model = NicModel::VirtioNet;
    QString mac;
    NicBackend backend = NicBackend::None;
    QList<PortForward> forwards;
    /// With NicBackend::Bridge: the bridge of this computer.
    QString bridge = {};
    /// With NicBackend::Bridge: a VirtIO card lets the kernel move its traffic when that can. QEMU then
    /// sees nothing of it, so that it cannot be captured (NET-30).
    bool vhost = true;
    /// With NicBackend::Internal: the name of the network, and for a host-only network the TAP
    /// interface with which this computer takes part in it.
    QString network = {};
    QString hostInterface = {};
    /// With NicBackend::Internal.
    NetworkPort port = {};
    /// Whether the cable is plugged in (NIC-13).
    bool cable = true;
    /// 0 to leave it to the guest and the network (NET-27).
    int mtu = 0;
    /// Not used by the NE2000, which is an ISA card.
    PciAddress pci;

    friend bool operator==(const NicConfig &, const NicConfig &) = default;
};

struct SerialConfig {
    QString id;
    SerialBackend backend = SerialBackend::Socket;
    bool log = true;
    /// With SerialBackend::Host: the serial port of this computer.
    QString device = {};

    friend bool operator==(const SerialConfig &, const SerialConfig &) = default;
};

struct RngConfig {
    bool enabled = false;
    /// Present exactly when the device is enabled.
    std::optional<PciAddress> pci;

    friend bool operator==(const RngConfig &, const RngConfig &) = default;
};

/// Ports through which programs in the guest talk to this application. They share a VirtIO serial
/// controller.
struct GuestAgentConfig {
    /// For the agent of SPICE: clipboard and resolution (AGT-1).
    bool spice = false;
    /// For the QEMU guest agent: shutting down, name and addresses (AGT-6).
    bool qemu = false;
    /// Present exactly when one of them is.
    std::optional<PciAddress> pci = {};

    friend bool operator==(const GuestAgentConfig &, const GuestAgentConfig &) = default;
};

struct VideoConfig {
    VideoModel model = VideoModel::Vga;
    /// How many screens the guest can use. More than one needs VirtIO (SCR-24).
    int screens = 1;
    /// The guest draws with the graphics card of this computer (GL-1).
    bool acceleration = false;
    /// Which one, by its PCI address (GL-3). Empty for the one of the screen.
    QString renderCard = {};

    friend bool operator==(const VideoConfig &, const VideoConfig &) = default;
};

struct InputConfig {
    /// An absolute pointing device, so the mouse works without being captured.
    bool tablet = false;
    UsbController usbController = UsbController::Xhci;
    /// Places for devices on an xHCI controller. The others have a fixed number.
    int usbPorts = 4;
    /// The layout that the guest has, for typing a text into it (KEY-2). Empty: not known yet.
    QString keyboardLayout;

    friend bool operator==(const InputConfig &, const InputConfig &) = default;
};

/// A USB device of this computer that the VM gets at every start (USB-2).
struct UsbDeviceConfig {
    QString id;
    UsbMatch match = UsbMatch::Device;
    /// With UsbMatch::Device: four hexadecimal digits each, and the serial number when it has one.
    QString vendorId = {};
    QString productId = {};
    QString serial = {};
    /// With UsbMatch::Port: the bus and the ports on the way, such as 1-4.2.
    QString port = {};
    /// What the user reads when the device is not there.
    QString name = {};

    friend bool operator==(const UsbDeviceConfig &, const UsbDeviceConfig &) = default;
};

/// A PCI card of this computer that the VM gets while it runs, or a part of one (CARD-3, CARD-12).
struct CardConfig {
    QString id;
    /// Where it is, such as 0000:01:00.0. Of a card with several functions the first one.
    QString address;
    /// Four hexadecimal digits each, so that another card at that place is noticed (CARD-4).
    QString vendorId = {};
    QString productId = {};
    /// What the user reads when the card is not there.
    QString name = {};
    /// The numbers of its functions, which go together. Empty for a part.
    QList<int> functions = {};
    /// A part of a card that can be divided (SR-IOV).
    bool part = false;
    /// How many parts are made when there are none.
    int makeParts = 0;
    /// For a part of a network card (CARD-13).
    QString mac = {};
    PciAddress pci = {};

    friend bool operator==(const CardConfig &, const CardConfig &) = default;
};

/// A folder of this computer in the guest (SHR-1).
struct SharedFolderConfig {
    QString id;
    /// What the guest calls it.
    QString name;
    QString path;
    bool readOnly = false;
    ShareWay way = ShareWay::Virtiofs;
    PciAddress pci;

    friend bool operator==(const SharedFolderConfig &, const SharedFolderConfig &) = default;
};

struct SoundConfig {
    SoundModel model = SoundModel::None;
    SoundOutput output = SoundOutput::Off;
    /// The guest can listen to the microphone of this computer (SND-7). Needs the output.
    bool microphone = false;
    /// Present exactly for the models on the PCI bus.
    std::optional<PciAddress> pci;

    friend bool operator==(const SoundConfig &, const SoundConfig &) = default;
};

/// How much of this computer the VM may use. The guest does not see it (ADV-5, ADV-6).
struct HostShareConfig {
    /// 150 for one and a half processors, 0 for no limit.
    int limitPercent = 0;
    /// Processors of this computer the VM stays on; empty for all.
    QList<int> cpus = {};

    friend bool operator==(const HostShareConfig &, const HostShareConfig &) = default;
};

/// A channel between programs of the guest and of this computer without a network (VSK-1).
struct VsockConfig {
    /// The number under which this computer finds the guest. 0 without a channel.
    qint64 number = 0;
    /// Present exactly when there is a number.
    std::optional<PciAddress> pci = {};

    friend bool operator==(const VsockConfig &, const VsockConfig &) = default;
};

/// Memory that the VMs of this user with the same name share (SHM-1).
struct MemoryBlockConfig {
    /// Empty without shared memory.
    QString name = {};
    /// A power of two, as the card with it needs.
    int sizeMiB = 0;
    /// Present exactly when there is a name.
    std::optional<PciAddress> pci = {};

    friend bool operator==(const MemoryBlockConfig &, const MemoryBlockConfig &) = default;
};

/// Where the card in the smartcard reader of the guest comes from (CRD-1).
enum class CardSource {
    /// No reader.
    None,
    /// The card in the reader of this computer.
    Reader,
    /// Three certificates of a folder with an NSS database.
    Certificates,
};

struct SmartcardConfig {
    CardSource source = CardSource::None;
    /// Only for certificates.
    QString folder = {};
    QStringList certificates = {};
    /// The USB 1 controller of the reader. Present exactly when there is one.
    std::optional<PciAddress> pci = {};

    friend bool operator==(const SmartcardConfig &, const SmartcardConfig &) = default;
};

struct WatchdogConfig {
    bool enabled = false;
    WatchdogAction action = WatchdogAction::Reset;
    /// Present exactly when it is enabled with the i440FX chipset. Q35 has one of its own.
    std::optional<PciAddress> pci = {};

    friend bool operator==(const WatchdogConfig &, const WatchdogConfig &) = default;
};

/// SMBIOS type 0.
struct SmbiosFirmware {
    QString vendor = {};
    QString version = {};
    QString date = {};
    /// Two numbers, such as 4.2.
    QString release = {};

    friend bool operator==(const SmbiosFirmware &, const SmbiosFirmware &) = default;
};

/// SMBIOS type 2.
struct SmbiosBoard {
    QString manufacturer = {};
    QString product = {};
    QString version = {};
    QString serial = {};
    QString asset = {};
    QString location = {};

    friend bool operator==(const SmbiosBoard &, const SmbiosBoard &) = default;
};

/// SMBIOS type 3.
struct SmbiosChassis {
    QString manufacturer = {};
    QString version = {};
    QString serial = {};
    QString asset = {};
    QString sku = {};

    friend bool operator==(const SmbiosChassis &, const SmbiosChassis &) = default;
};

/// What the guest reads about the computer it runs on. Empty for what QEMU says by itself (ADV-9).
struct SmbiosConfig {
    QString manufacturer;
    QString product;
    QString version;
    QString serial;
    QString sku;
    QString family;
    SmbiosFirmware firmware = {};
    SmbiosBoard board = {};
    SmbiosChassis chassis = {};
    /// SMBIOS type 11.
    QStringList texts = {};

    friend bool operator==(const SmbiosConfig &, const SmbiosConfig &) = default;
};

/// One of the values above, for everything that goes through all of them.
struct SmbiosField {
    int table = 0;
    /// Empty for the values of the system itself.
    QLatin1StringView group;
    /// As in the configuration and in QEMU.
    QLatin1StringView key;
    QString &(*text)(SmbiosConfig &);
};
[[nodiscard]] QList<SmbiosField> smbiosFields();

/// When a VM makes a snapshot by itself (ASN-1).
enum class SnapshotSchedule {
    Off,
    /// Before each start.
    Start,
    Hour,
    Day,
    Week,
};

struct AutoSnapshotConfig {
    SnapshotSchedule schedule = SnapshotSchedule::Off;
    /// How many of them stay.
    int keep = 7;

    friend bool operator==(const AutoSnapshotConfig &, const AutoSnapshotConfig &) = default;
};

struct LifecycleConfig {
    bool autostart = false;
    int shutdownTimeoutSec = 90;
    /// Place in the row at login, from 1; 0 for after all that have one (LIFE-15).
    int startOrder = 0;
    /// How long the next VM waits after this one started.
    int startDelaySec = 0;
    /// Neither the VM nor its images can be deleted (LIFE-16).
    bool isProtected = false;
    /// Paused while this computer sleeps, unless that is off for all (SLP-5).
    bool pauseAtSleep = true;
    AutoSnapshotConfig autoSnapshots = {};

    friend bool operator==(const LifecycleConfig &, const LifecycleConfig &) = default;
};

/// The content of one `vm.json`.
/// An emulated SCSI card, for disks of systems that expect it. A VM has one of a kind at most.
struct ScsiCard {
    DiskBus model = DiskBus::LsiSas;
    PciAddress pci;

    friend bool operator==(const ScsiCard &, const ScsiCard &) = default;
};

struct VmConfig {
    int formatVersion = CurrentFormatVersion;
    QUuid uuid;
    QString name;
    QString description;
    QString os;
    QDateTime created;
    qint64 revision = 0;
    MachineConfig machine;
    std::optional<UefiConfig> uefi;
    TpmConfig tpm;
    CpuConfig cpu;
    MemoryConfig memory;
    QList<DiskConfig> disks;
    /// The VirtIO SCSI controller; present when there is a disk on it.
    std::optional<PciAddress> scsiController;
    /// The other SCSI cards that have a disk.
    QList<ScsiCard> scsiCards;
    QList<CdromConfig> cdroms;
    QList<FloppyConfig> floppies;
    QList<NicConfig> nics;
    QList<SerialConfig> serials;
    /// What the guest prints through it is written to a file of the VM (HW-20).
    bool parallelPort = false;
    RngConfig rng;
    GuestAgentConfig agents;
    VideoConfig video;
    SoundConfig sound;
    InputConfig input;
    QList<UsbDeviceConfig> usbDevices;
    QList<SharedFolderConfig> sharedFolders;
    HostShareConfig hostShare;
    WatchdogConfig watchdog;
    /// Programs of this computer such as remote-viewer can show the screen too (SPC-1). They get it through a
    /// socket that only the user can open. There is no setting for a port, on purpose (SPC-3).
    bool spiceScreen = false;
    VsockConfig vsock;
    QList<CardConfig> cards;
    MemoryBlockConfig memoryBlock;
    SmartcardConfig smartcard;
    SmbiosConfig smbios;
    LifecycleConfig lifecycle;
    /// An example for other VMs, which cannot be started itself (TPL-1).
    bool isTemplate = false;
    QStringList extraArgs;

    friend bool operator==(const VmConfig &, const VmConfig &) = default;

    /// Parses and fully validates a configuration document. A document of an older format
    /// version is upgraded in memory (CFG-7, CFG-25).
    [[nodiscard]] static Result<VmConfig> fromJson(const QByteArray &data);

    /// The format version a document states, without looking at the rest of it.
    [[nodiscard]] static Result<int> storedFormatVersion(const QByteArray &data);

    /// Serialises the configuration. The output is deterministic.
    [[nodiscard]] QByteArray toJson() const;

    /// Checks everything that fromJson() checks beyond the JSON structure. Used on
    /// configurations built or changed in memory before they are saved.
    [[nodiscard]] QList<ConfigIssue> validate() const;

    /// validate() as a Status.
    [[nodiscard]] Status check() const;
};

/// True for a name such as 1-4.2 of a USB port.
[[nodiscard]] bool isUsbPort(const QString &port);
/// True when a guest can use @p name for a shared folder.
[[nodiscard]] bool isShareName(const QString &name);
/// True for a name that a block of shared memory can have. It becomes the name of a file.
[[nodiscard]] bool isMemoryBlockName(const QString &name);
/// True for a size that a block of shared memory can have.
[[nodiscard]] bool isMemoryBlockSize(qint64 sizeMiB);
/// True for a name of a certificate that QEMU can be given.
[[nodiscard]] bool isCertificateName(const QString &name);
/// True for a word that can be the name of a processor function. Whether QEMU knows it is another matter.
[[nodiscard]] bool isCpuFeatureName(const QString &name);
/// True for a lasting name of a physical disk (PHY-2).
[[nodiscard]] bool isLastingDiskName(const QString &file);

/// True when @p name is acceptable as a VM name (CFG-2).
[[nodiscard]] bool isValidVmName(const QString &name);

/// Limits shared by the parser, the allocator and the command line tool.
namespace Limits
{
inline constexpr int MaxCpus = 255;
/// 0 to 2 have a meaning of their own, and the last one means "any".
inline constexpr qint64 MinVsockNumber = 3;
inline constexpr qint64 MaxVsockNumber = 0xfffffffeLL;
inline constexpr int MaxMemoryBlockMiB = 1024;
/// A card has one certificate for logging in, one for signing and one for encryption.
inline constexpr int CardCertificates = 3;
/// QEMU cuts longer texts off without a word.
inline constexpr int MaxCertificateName = 20;
inline constexpr int MaxSockets = 8;
inline constexpr int MaxThreads = 2;
inline constexpr int MaxCpuFeatures = 64;
/// More than any processor number of Linux on x86.
inline constexpr int MaxHostCpus = 8192;
inline constexpr int MinLimitPercent = 5;
inline constexpr int MaxSmbiosText = 64;
inline constexpr int MaxSmbiosTexts = 16;
inline constexpr int MaxSmbiosOwnText = 255;
inline constexpr qint64 MinDiskKiB = 64;
inline constexpr qint64 MaxDiskKiB = 100LL * 1024 * 1024;
inline constexpr qint64 MinDiskOperations = 10;
inline constexpr qint64 MaxDiskOperations = 10LL * 1000 * 1000;
inline constexpr int MinMtu = 1280;
inline constexpr int MaxMtu = 9000;
inline constexpr int MaxStartOrder = 999;
inline constexpr int MaxStartDelaySec = 3600;
inline constexpr int MaxAutoSnapshots = 100;
inline constexpr qint64 MinMemoryMiB = 16;
inline constexpr qint64 MaxMemoryMiB = 16LL * 1024 * 1024;
/// Memory is added to a running VM in steps of this size, which is what Linux can take.
inline constexpr qint64 MemoryStepMiB = 128;
inline constexpr int MemorySlots = 32;
inline constexpr int MaxDisks = 64;
inline constexpr int MaxDescription = 4096;
inline constexpr int MaxCdroms = 4;
inline constexpr qint64 MinVariablesBytes = 64LL * 1024;
inline constexpr qint64 MaxVariablesBytes = 64LL * 1024 * 1024;
inline constexpr int MaxFloppies = 2;
inline constexpr int MaxScsiCards = 4;
inline constexpr int MaxScsiDisks = 32;
inline constexpr int MaxUsbPorts = 15;
inline constexpr int MaxCards = 4;
/// Of one card (CARD-12).
inline constexpr int MaxCardParts = 256;
inline constexpr int MaxSharedFolders = 16;
inline constexpr int MaxNics = 32;
inline constexpr int MaxVlan = 4094;
inline constexpr int MaxScreens = 4;
inline constexpr int MaxSerials = 4;
inline constexpr int MaxForwards = 64;
inline constexpr int MaxPciPorts = 192;
inline constexpr int MaxExtraArgs = 256;
inline constexpr int MaxShutdownTimeoutSec = 3600;
/// First and last root bus slot used for root ports (see the plan, section 3).
inline constexpr int FirstPortSlot = 2;
inline constexpr int LastPortSlot = 25;
/// Slots for devices on the only bus of i440FX. Slots 0 to 2 are the chipset and the display.
inline constexpr int FirstI440fxSlot = 3;
inline constexpr int LastI440fxSlot = 0x1c;
/// Where HD Audio has always been on Q35.
inline constexpr int Q35HdaSlot = 0x1b;
} // namespace Limits

/// Whether the text is the place of a PCI card, such as 0000:01:00.0.
[[nodiscard]] bool isCardAddress(const QString &text);

/// Names used in the JSON document for enumeration values.
[[nodiscard]] QString toString(Chipset chipset);
[[nodiscard]] QString toString(Firmware firmware);
[[nodiscard]] QString toString(SnapshotSchedule schedule);
[[nodiscard]] QString toString(ClockBase clock);
[[nodiscard]] QString toString(DiskBus bus);
[[nodiscard]] QString toString(NicModel model);
[[nodiscard]] QString toString(SoundModel model);
[[nodiscard]] QString toString(SoundOutput output);
[[nodiscard]] QString toString(UsbController controller);
[[nodiscard]] QString toString(UsbMatch match);
[[nodiscard]] QString toString(ShareWay way);
[[nodiscard]] QString toString(Iommu iommu);
[[nodiscard]] QString toString(WatchdogAction action);
[[nodiscard]] QString toString(CardSource source);
[[nodiscard]] QString toString(Accel accel);
[[nodiscard]] QString toString(CpuModel model);
[[nodiscard]] QString toString(DiskFormat format);
[[nodiscard]] QString toString(DiskCache cache);
[[nodiscard]] QString toString(NicBackend backend);
[[nodiscard]] QString toString(SerialBackend backend);
/// Whether the kernel accepts @p name for a network interface (CFG-30).
[[nodiscard]] bool isInterfaceName(const QString &name);
/// Whether @p name can be the name of an internal network (CFG-30).
[[nodiscard]] bool isNetworkName(const QString &name);
/// A list of VLANs such as "10,20-30", in order and as short as possible. Empty when it is not one.
[[nodiscard]] QString normalizedVlans(const QString &text);
[[nodiscard]] QString toString(VideoModel model);
[[nodiscard]] QString toString(ForwardProtocol protocol);

} // namespace PlasmaVm
