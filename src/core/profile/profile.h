// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/hardware.h"
#include "osinfo/oslist.h"

namespace PlasmaVm
{

/// Proposed size of a new VM.
struct ResourceDefaults {
    qint64 memoryMiB = 2048;
    int cpus = 2;
    qint64 diskBytes = 20LL * 1024 * 1024 * 1024;

    friend bool operator==(const ResourceDefaults &, const ResourceDefaults &) = default;
};

/// Default hardware for each operating system (PRO-1). A profile is used once, when a VM is
/// made; it never changes an existing VM (PRO-3).
namespace Profiles
{

/// @p driversCd: a CD with the virtio drivers will be in the second CD drive (WIZ-9).
[[nodiscard]] HardwareProfile hardware(const OsEntry &os, bool driversCd = false);

/// The hardware for an identifier as stored in `vm.json`; that of version 0.2.0 when it is
/// empty or unknown.
[[nodiscard]] HardwareProfile hardware(const QString &osId, bool driversCd = false);

/// Size of a new VM on a host with the given resources (PRO-2, OS-3).
[[nodiscard]] ResourceDefaults resources(const OsEntry &os, qint64 hostMemoryMiB, int hostCpus);
/// As above, for this computer.
[[nodiscard]] ResourceDefaults resources(const OsEntry &os);

/// How Windows gets the virtio drivers while it is being installed (WIZ-9, WIZ-10).
enum class DriverSource {
    /// Not Windows, or a version for which there are none.
    None,
    /// From a floppy image, with F6: Windows XP and Server 2003.
    Floppy,
    /// From a CD, but SATA and an Intel card are the better default: Vista to 8.1.
    CdByChoice,
    /// From a CD, which is proposed: Windows 10 and Server 2016 and later.
    Cd,
};
[[nodiscard]] DriverSource driverSource(const OsEntry &os);

/// The folder on the CD of the virtio-win project with the drivers for @p os, such as `w11`.
[[nodiscard]] QString driverFolder(const OsEntry &os);

/// What the user has to know about the drivers of the chosen hardware (WIZ-10).
struct DriverNote {
    /// It does not work this way; otherwise it is only an instruction.
    bool isWarning = false;
    QString text;

    friend bool operator==(const DriverNote &, const DriverNote &) = default;
};
/// @p driversCd: a CD with the virtio drivers is in the second CD drive. @p isInstalled: the disk has the system already,
/// so nothing is said about installing on it.
[[nodiscard]] QList<DriverNote> driverNotes(const OsEntry &os, DiskBus disk, NicModel nic, bool driversCd, bool isInstalled = false);

/// Changes @p profile for a disk that has a system already (WIZ-13). @p before: the connection that it had, when that is known.
/// Without it, a CD with drivers changes nothing for the disk, because the installed system does not have those drivers yet.
void fitToInstalledDisk(HardwareProfile &profile, const std::optional<OsEntry> &os, std::optional<DiskBus> before);
/// What to tell the user when a disk with a system gets another connection than it had, and otherwise an empty text.
[[nodiscard]] QString connectionNote(const std::optional<OsEntry> &os, DiskBus disk, std::optional<DiskBus> before);

/// What a disk or network card that is added to an existing VM gets: the same as what it
/// has already, otherwise what suits its system (SET-7).
[[nodiscard]] DiskBus diskBusFor(const VmConfig &config);
[[nodiscard]] NicModel nicModelFor(const VmConfig &config);

} // namespace Profiles

} // namespace PlasmaVm
