// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"

#include <QJsonObject>
#include <QLatin1StringView>
#include <QList>
#include <QString>
#include <QStringList>

namespace PlasmaVm
{

/// Memory that was added to a running VM (PLUG-8).
struct MemoryModule {
    QString id;
    qint64 sizeMiB = 0;
    /// The NUMA node it belongs to; 0 without NUMA.
    int node = 0;

    friend bool operator==(const MemoryModule &, const MemoryModule &) = default;
};

/// "Mode-based execute control": other rights to execute for the kernel and for programs, in the page tables of a
/// hypervisor. The name in QEMU, which knows it from 11.0 on.
inline constexpr QLatin1StringView Mbec{"vmx-mbec"};

/// What a command line depends on besides the configuration (GEN-1).
struct GenContext {
    QString vmFolder;
    QString runtimeDir;
    /// Whether QEMU offers its screen over D-Bus. The guest cannot see the difference.
    bool dbusDisplay = true;
    /// Whether sound can be played now. Without it the guest keeps its sound card (SND-4).
    bool pipewire = true;
    /// The UEFI image, for a VM that has UEFI.
    QString uefiCodeFile = {};
    DiskFormat uefiCodeFormat = DiskFormat::Raw;
    /// Whether the kernel can move the frames of VirtIO cards on a bridge (NET-14). The guest
    /// cannot see the difference.
    bool vhostNet = false;
    /// Memory that was added while the VM ran, for starting it with exactly that hardware (PLUG-10).
    QList<MemoryModule> modules = {};
    /// The user of this computer, who owns what the guest writes in a shared folder (SHR-3).
    unsigned int userId = 1000;
    unsigned int groupId = 1000;
    /// With 3D acceleration: the graphics card that draws, such as /dev/dri/renderD128 (GL-2).
    QString renderNode = {};
    /// Hides one function of nested virtualization, with which Microsoft Windows does not start (HW-22).
    bool withoutMbec = false;
    /// Nothing of this run is kept (THR-1): the guest writes into the folder throwawayDir().
    bool throwaway = false;
};

/// A place on a bridge that the launcher opens for QEMU (NET-10). The numbers are those of the
/// open files that the command line of QEMU names.
struct BridgePort {
    QString nicId;
    QString bridge;
    int tapFd = -1;
    /// -1 without vhost-net.
    int vhostFd = -1;

    friend bool operator==(const BridgePort &, const BridgePort &) = default;
};

/// A card that an administrator gives to QEMU (CARD-6). The request is what the part with rights understands.
struct CardRequest {
    QString cardId;
    QString request;

    friend bool operator==(const CardRequest &, const CardRequest &) = default;
};

/// A physical disk that UDisks opens for QEMU (PHY-5). The number is that of the open file.
struct PhysicalDiskFile {
    QString diskId;
    QString device;
    bool readOnly = false;
    PhysicalDiskIdentity identity = {};
    int fd = -1;
    /// Without the memory of this computer. QEMU only takes a file that was opened that way.
    bool direct = false;

    friend bool operator==(const PhysicalDiskFile &, const PhysicalDiskFile &) = default;
};

/// A program that must run next to QEMU, such as passt for a NAT network card.
struct HelperCommand {
    /// Short name for messages, such as `net0 (passt)`.
    QString name;
    QString program;
    QStringList arguments;
    /// The helper puts itself in the background once it is ready; its parent's exit
    /// status then tells whether it started.
    bool daemonizes = false;
    /// Socket that must exist before QEMU is started.
    QString readySocket;
    /// Log file of the helper, shown when it fails.
    QString logFile;

    friend bool operator==(const HelperCommand &, const HelperCommand &) = default;
};

namespace CommandLine
{

/// Paths inside the runtime directory.
[[nodiscard]] QString sessionMonitorSocket(const QString &runtimeDir);
[[nodiscard]] QString controlMonitorSocket(const QString &runtimeDir);
[[nodiscard]] QString serialSocket(const QString &runtimeDir, const QString &serialId);
[[nodiscard]] QString nicSocket(const QString &runtimeDir, const QString &nicId);
/// Where the application meets the desktop agent, and where QEMU does: the relay is in between.
[[nodiscard]] QString spiceAgentSocket(const QString &runtimeDir);
[[nodiscard]] QString spiceAgentVmSocket(const QString &runtimeDir);
[[nodiscard]] QString guestAgentSocket(const QString &runtimeDir);
/// Where another viewer finds the screen (SPC-2).
[[nodiscard]] QString spiceScreenSocket(const QString &runtimeDir);
/// Links in the runtime directory to the shared memory and to the folder with certificates.
[[nodiscard]] QString memoryBlockLink(const QString &runtimeDir);
[[nodiscard]] QString certificatesLink(const QString &runtimeDir);
/// True when @p extraArgs have a screen over SPICE of their own, which could open a port (SPC-3).
[[nodiscard]] bool hasOwnSpice(const QStringList &extraArgs);
[[nodiscard]] QString pidFile(const QString &runtimeDir);

[[nodiscard]] QString shareSocket(const QString &runtimeDir, const QString &folderId);
[[nodiscard]] QString tpmSocket(const QString &runtimeDir);
/// A link to the VM folder. It gives swtpm, which splits its options at every comma, a path
/// without any.
[[nodiscard]] QString folderLink(const QString &runtimeDir);

/// Paths inside the VM folder.
[[nodiscard]] QString tpmStateDir(const QString &vmFolder);
[[nodiscard]] QString tpmLogFile(const QString &vmFolder);
/// What the guest changes in a start that keeps nothing (THR-2), and what is in there: an image in front of
/// each disk that it can write, and a copy of the UEFI variables. The TPM is in tpmStateDir() of that folder.
[[nodiscard]] QString throwawayDir(const QString &vmFolder);
[[nodiscard]] QString throwawayImage(const QString &vmFolder, const QString &diskId);
[[nodiscard]] QString throwawayVariables(const QString &vmFolder);
[[nodiscard]] bool hasThrowawayLayer(const DiskConfig &disk);
/// What the guest printed through its parallel port (HW-20).
[[nodiscard]] QString printFile(const QString &vmFolder);
[[nodiscard]] QString serialLogFile(const QString &vmFolder, const QString &serialId);
[[nodiscard]] QString helperLogFile(const QString &vmFolder, const QString &nicId);

/// The names QEMU has for these devices; empty for none.
[[nodiscard]] QString driverOf(NicModel model);
[[nodiscard]] QString driverOf(VideoModel model);

/// All socket paths a start will create, for the length check of CHK-3.
[[nodiscard]] QStringList socketPaths(const VmConfig &config, const GenContext &context);

/// The arguments for QEMU, without the program name. A pure function of its inputs.
[[nodiscard]] QStringList qemuArguments(const VmConfig &config, const GenContext &context);

/// The arguments for one disk, for the VirtIO SCSI controller, one network card and one memory
/// module. They are also how these are added to a running VM (PLUG-1).
/// The name in QEMU for the password of the encrypted disks, and the open file that it is read from.
inline constexpr QLatin1StringView DiskKeyObject{"disk-key"};
inline constexpr int DiskKeyFd = 199;
/// Whether a VM has encrypted disks.
[[nodiscard]] bool needsDiskKey(const VmConfig &config);

/// The part of a disk in QEMU that its device uses: the image, or the speed limit in front of it.
/// The image itself has the name of the disk.
[[nodiscard]] QString topNode(const DiskConfig &disk);
[[nodiscard]] QString limitsObject(const QString &diskId);
/// The limits as QEMU wants them, also those that are not set.
[[nodiscard]] QJsonObject throttleLimits(const DiskLimits &limits);

[[nodiscard]] QStringList diskArguments(const VmConfig &config, const DiskConfig &disk, const GenContext &context);
[[nodiscard]] QStringList scsiControllerArguments(const VmConfig &config);
[[nodiscard]] QStringList nicArguments(const VmConfig &config, const NicConfig &nic, const GenContext &context);
/// @p shared when a program next to QEMU has to reach it, as for a shared folder.
[[nodiscard]] QStringList memoryModuleArguments(const MemoryModule &module, bool shared);
[[nodiscard]] QStringList sharedFolderArguments(const SharedFolderConfig &folder, const GenContext &context);
/// A USB device of this computer, by its file. @p port is that of the VM.
[[nodiscard]] QStringList usbDeviceArguments(const QString &id, const QString &node, int port);

/// The arguments for one CD drive.
[[nodiscard]] QStringList cdromArguments(Chipset chipset, const CdromConfig &cdrom, const GenContext &context);

/// The arguments for one floppy drive.
[[nodiscard]] QStringList floppyArguments(const FloppyConfig &floppy, const GenContext &context);

/// The arguments of a running VM after the CD in one of its drives was changed (CD-2).
[[nodiscard]] QStringList withCdromReplaced(const QStringList &arguments, Chipset chipset, const CdromConfig &cdrom, const GenContext &context);

/// The same for a floppy drive (HW-7).
[[nodiscard]] QStringList withFloppyReplaced(const QStringList &arguments, const FloppyConfig &floppy, const GenContext &context);

/// The programs that can be needed next to QEMU.
struct HelperPrograms {
    QString passt;
    QString swtpm;
    QString launcher;
    QString virtiofsd = {};
};

/// How the sound of the VM is called for PipeWire, as JSON; empty when it has none (SND-5).
[[nodiscard]] QString streamProperties(const VmConfig &config, const GenContext &context);

/// The places on bridges that the VM needs before QEMU starts.
[[nodiscard]] QList<BridgePort> bridgePorts(const VmConfig &config, const GenContext &context);
/// The cards that have to be taken before QEMU starts, and how much memory it may lock then (CARD-10).
[[nodiscard]] QList<CardRequest> cardRequests(const VmConfig &config);
[[nodiscard]] qint64 lockedMiB(const VmConfig &config);
/// Stands on the command line for the address of a part, which is known when it is given.
[[nodiscard]] QString partPlaceholder(const QString &cardId);

/// The physical disks that have to be open before QEMU starts.
[[nodiscard]] QList<PhysicalDiskFile> physicalDiskFiles(const VmConfig &config);
/// The socket of the switch of an internal network. All VMs of the user share it (NET-15).
[[nodiscard]] QString networkSocket(const QString &runtimeDir, const QString &network);
/// Where that switch tells how much traffic each card had.
[[nodiscard]] QString countersSocket(const QString &runtimeDir, const QString &network);
/// The file that asks that switch for the socket of one card, and has the settings of its port. The
/// switch reads it again when it changes.
[[nodiscard]] QString cardRequestFile(const QString &runtimeDir, const QUuid &vm, const NicConfig &nic);
[[nodiscard]] QByteArray cardRequest(const NetworkPort &port);
[[nodiscard]] QString cardSocket(const QString &runtimeDir, const QUuid &vm, const NicConfig &nic);
/// The number by which the switch knows a card. All cards of a VM begin with the same digits.
[[nodiscard]] QString cardNumber(const QUuid &vm, const QString &nic);
/// The names of the files for all cards of a VM, in any network.
[[nodiscard]] QString cardRequestPattern(const QUuid &vm);
/// The helper programs the VM needs, in start order.
[[nodiscard]] QList<HelperCommand> helperCommands(const VmConfig &config, const GenContext &context, const HelperPrograms &programs);

} // namespace CommandLine

} // namespace PlasmaVm
