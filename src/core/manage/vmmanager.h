// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/allocator.h"
#include "config/vmconfig.h"
#include "manage/inventory.h"
#include "unattended/answerfile.h"
#include "unattended/cloudinit.h"
#include "unattended/linuxanswers.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QString>

#include <optional>

/// Operations on whole VMs, shared by the application and `plasma-vm`. They may take long
/// and are meant to run outside the user interface thread.
namespace PlasmaVm::VmManager
{

/// The largest disk that can be made.
inline constexpr qint64 MaxDiskBytes = 64LL * 1024 * 1024 * 1024 * 1024;

/// Where the content of a disk comes from.
struct DiskSource {
    enum class Kind {
        /// A new, empty qcow2 image in the VM folder.
        New,
        /// A copy of @p file, converted to qcow2, in the VM folder.
        Import,
        /// The file itself, wherever it is.
        UseInPlace,
        /// A whole disk of this computer; @p file is its lasting name (PHY-1).
        Physical,
    };
    Kind kind = Kind::New;
    qint64 sizeBytes = 0;
    QString file;
    /// The format of @p file. Empty: detect it. A file that is not recognised is only
    /// accepted when the caller states `raw` here (IMP-2).
    QString format;
    /// For a physical disk: the one that the user saw, when that is known (PHY-2).
    std::optional<PhysicalDiskIdentity> identity = {};
    /// A new image, or a copy, gets the password of the DiskKey::Scope (STO-11).
    bool encrypt = false;
};

struct AddedDisk {
    QString id;
    QString imagePath;
    /// The image was made by this call, so it is removed again when saving fails.
    bool createdFile = false;
};

/// Makes the image when needed and adds the disk to @p config, which is not saved. The
/// disk gets the first place in the boot order when nothing else has one.
[[nodiscard]] Result<AddedDisk>
addDisk(VmConfig &config, const QString &folder, const DiskSource &source, DiskBus bus, bool readOnly = false, const TaskControl &control = {});

/// The size of a disk as the guest sees it.
[[nodiscard]] Result<qint64> diskSize(const KnownVm &vm, const DiskConfig &disk);

/// True for connections whose guest notices a larger disk while it runs.
[[nodiscard]] bool canGrowWhileRunning(DiskBus bus);

/// Makes a disk larger, also of a running VM (STO-7, STO-8). This happens at once and cannot be
/// undone. Partitions stay as they are. Returns the new size, rounded up to whole MiB.
[[nodiscard]] Result<qint64> growDisk(const KnownVm &vm, const DiskConfig &disk, qint64 sizeBytes);

/// What a network card is connected to.
struct NicLink {
    NicBackend backend = NicBackend::Passt;
    QString bridge = {};
    QString network = {};
    QString hostInterface = {};
    NetworkPort port = {};

    friend bool operator==(const NicLink &, const NicLink &) = default;
};

/// Adds a NAT or unplugged network card to @p config.
[[nodiscard]] Result<QString> addNic(VmConfig &config, const NicLink &link, NicModel model, const QSet<QString> &takenMacs);

/// Whether a VM can get this name. @p exceptFolder is the VM that has it already.
[[nodiscard]] Status checkName(const QString &name, const Inventory &inventory, const QString &exceptFolder = {});

/// Gives a copy of a VM its own number, generation ID, MAC addresses and vsock number (CFG-4, COPY-2).
void makeAnother(VmConfig &config, const Inventory &inventory);

/// Adds a location to the registry, unless it is there: a VM outside every known location is invisible.
[[nodiscard]] Status makeLocationKnown(const QString &location);

/// `disks/disk0.qcow2`, or with a number when an image kept from an earlier disk has that name.
[[nodiscard]] QString freeImagePath(const QString &folder, const QString &diskId);

/// What a card is connected to now.
[[nodiscard]] NicLink linkOf(const NicConfig &nic);
/// Whether the names in @p link can be names of a bridge, a network and an interface (CFG-30).
[[nodiscard]] Status checkLink(const NicLink &link);
/// Connects a card without checking anything, for a dialog in which a name is being typed.
void setLink(NicConfig &nic, const NicLink &link);
/// Connects a card to something else (NET-10, NET-15). Port forwards only stay with NAT.
[[nodiscard]] Status connectNic(VmConfig &config, const QString &nicId, const NicLink &link);

/// Everything the user chooses for a new VM.
struct CreateRequest {
    /// The machine version is filled in when empty. `options.hardware` has the connection of
    /// the disk, the model of the network card and everything else.
    NewVmOptions options;
    /// Folder to create the VM folder in; empty for the default location.
    QString location;
    std::optional<DiskSource> disk;
    /// An ISO file for a CD drive. Set but empty: an empty drive.
    std::optional<QString> iso;
    /// An ISO file with drivers for a second CD drive (WIZ-9). Set but empty: an empty drive.
    std::optional<QString> driversIso;
    bool nic = true;
    NicLink nicLink = {};
    /// Cards after the first, on the internal network of the application (APL-1).
    int extraNics = 0;
    /// Microsoft Windows installs itself with these answers (UNA-1). Needs a new disk and an ISO file.
    std::optional<WindowsAnswers> answers = {};
    /// The same for Debian and Fedora (UNL-1). Not together with the one above.
    std::optional<LinuxAnswers> linuxAnswers = {};
    /// A guest with cloud-init sets itself up with this (CIN-1).
    std::optional<FirstStartData> firstStart = {};
};

/// The folder a request would create.
[[nodiscard]] QString targetFolder(const CreateRequest &request, const Inventory &inventory);

/// Checks everything that can be checked without creating anything (WIZ-3).
[[nodiscard]] Status checkRequest(const CreateRequest &request, const Inventory &inventory);

/// Creates a VM. When it fails or is cancelled nothing is left behind (WIZ-4). Returns the
/// folder of the new VM.
[[nodiscard]] Result<QString> create(CreateRequest request, const TaskControl &control = {});

/// Changes only the setting of the firmware. The configuration then needs another variable
/// store, which saveSettings() makes.
void chooseFirmware(VmConfig &config, Firmware firmware, bool secureBoot);

/// Saves changed settings of a VM (SET-5). When @p next needs another variable store than
/// @p before had, or @p resetUefi asks for a new one, that is made too; the old one stays in
/// the folder as a backup. When saving fails everything is as it was.
[[nodiscard]] Status saveSettings(const QString &folder, const VmConfig &before, VmConfig &next, bool resetUefi = false);

/// Changes the firmware of a stopped VM and makes the variable store that belongs to it
/// (FW-1). The store of before is kept in the folder. @p config is not saved.
[[nodiscard]] Status setFirmware(VmConfig &config, const QString &folder, Firmware firmware, bool secureBoot);

/// Makes a new variable store for a stopped VM and saves that (FW-5). Returns the path under
/// which the old one was kept.
[[nodiscard]] Result<QString> resetUefi(const KnownVm &vm);

/// True when the unit of this VM is active and was started from this folder. For a copied
/// folder the unit of the original must not count as the copy running.
[[nodiscard]] bool isRunningFromFolder(const KnownVm &vm);

/// What to say when a protected VM or its images would be deleted (LIFE-16).
/// The images of all VMs except the one in @p folder, as real paths.
[[nodiscard]] QStringList imagesOfOthers(const QString &folder, const QList<KnownVm> &all);

[[nodiscard]] QString protectedText(const QString &name);

/// Deletes a stopped VM. Images outside its folder are never deleted (STO-4). Returns true
/// when the folder is gone, false when it holds other files and was kept.
[[nodiscard]] Result<bool> remove(const KnownVm &known, bool keepDisks);

/// Renames a stopped VM, and its folder when that carried the old name. Returns the folder
/// it is in now.
[[nodiscard]] Result<QString> rename(const KnownVm &vm, const QString &newName);

/// Gives a copied VM its own identity and MAC addresses (CFG-4). An empty name keeps the
/// present one.
[[nodiscard]] Result<VmConfig> newIdentity(const KnownVm &vm, const QString &newName);

} // namespace PlasmaVm::VmManager
