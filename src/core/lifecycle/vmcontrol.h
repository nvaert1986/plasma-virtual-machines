// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/capture.h"
#include "lifecycle/lastexit.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/systemd.h"
#include "qemu/commandline.h"
#include "qmp/qemuguestagent.h"
#include "qmp/qmpclient.h"
#include "registry/registry.h"
#include "unattended/unattendedinstall.h"
#include "util/result.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

namespace PlasmaVm
{

enum class VmState {
    Stopped,
    Starting,
    Running,
    Paused,
    Stopping,
};

[[nodiscard]] QString toString(VmState state);

/// What `status` reports about one VM (LIFE-6, LIFE-14).
struct VmStatus {
    VmState state = VmState::Stopped;
    /// The guest status as QEMU names it, when it is not simply running or paused.
    QString guestStatus;
    std::optional<LastExit> lastExit;
    bool pendingChanges = false;
    QStringList warnings;
    /// Of a running VM (NET-29).
    QList<Capture::State> captures = {};
    /// Nothing of this run is kept (THR-3).
    bool throwaway = false;
    /// While Microsoft Windows installs itself, and after that until the VM is off (UNA-10).
    std::optional<UnattendedState> installation = {};

    [[nodiscard]] bool isInstalling() const
    {
        return installation && !installation->isReady;
    }
};

/// Operations on a VM. There is no background process: every call works from the state
/// of the systemd unit, the runtime directory and the VM folder.
struct GenContext;

/// The context a start of the VM in @p folder uses, with the abilities of the installed QEMU.
[[nodiscard]] GenContext generationContext(const VmConfig &config, const QString &folder, const QString &runtimeDir);

/// The helper programs of this computer.
[[nodiscard]] CommandLine::HelperPrograms helperPrograms();

namespace VmControl
{

[[nodiscard]] Result<VmStatus> status(const KnownVm &vm);

/// Whether `vm.json` says something else than what runs, for the next start.
[[nodiscard]] bool hasPendingChanges(const KnownVm &vm, const QString &runtimeDir);

/// Only the state, without the extra information of status().
[[nodiscard]] Result<VmState> state(const VmConfig &config);

/// What the QEMU guest agent of a running VM says about the guest (AGT-7). Empty when the VM has no
/// port for it, or when no agent answers.
[[nodiscard]] GuestFacts guestFacts(const VmConfig &config);

/// The running state of a snapshot, for a start that goes on from there (SNAP-7).
struct SavedState {
    /// Memory that had been added to the VM.
    QList<MemoryModule> modules;
    /// Loads the state into a QEMU whose guest stands still, and lets the guest go on when it was
    /// running.
    std::function<Status(QmpClient &)> load;
};

enum class Keep {
    Changes,
    /// Everything is as before when the VM is off again (THR-1).
    Nothing,
};

/// Starts a VM and returns when its guest is running (LIFE-2). @p all are all known
/// VMs, for the preflight.
[[nodiscard]] Status start(const KnownVm &vm, const QList<KnownVm> &all, const std::optional<SavedState> &saved = {}, Keep keep = Keep::Changes);

/// The shared units with the switches of the internal networks of a VM (NET-16), and the files that
/// have to exist before a card is connected to one of them.
[[nodiscard]] QList<UnitSpec> networkSwitches(const VmConfig &config, const QString &runtimeDir);
[[nodiscard]] Status prepareNetworks(const VmConfig &config, const QString &runtimeDir);

/// Stops a VM. Without @p force the guest is asked to shut down (LIFE-7); with it QEMU
/// is ended at once (LIFE-9).
[[nodiscard]] Status stop(const KnownVm &vm, bool force);

[[nodiscard]] Status pause(const KnownVm &vm);
[[nodiscard]] Status resume(const KnownVm &vm);
[[nodiscard]] Status reset(const KnownVm &vm);

/// Plugs in or pulls the cable of a network card of a running VM (NIC-13).
[[nodiscard]] Status setCable(const KnownVm &vm, const QString &nicId, bool pluggedIn);

/// Less than this ends programs in any guest that has a balloon driver.
inline constexpr qint64 MinGuestMemoryMiB = 128;

/// Asks the guest of a running VM to do with this much memory (HW-15). It gives back the rest
/// when it can, through its balloon driver.
[[nodiscard]] Status setGuestMemory(const KnownVm &vm, qint64 sizeMiB);

/// The part of a disk that its device uses in a running QEMU. There is a speed limit in front of the image
/// when the VM started with one, whatever the limit is now.
[[nodiscard]] QString topNodeOf(QmpClient &client, const QString &diskId);

/// Tells the guest of a running VM that a disk has become larger, and makes it so (STO-7).
[[nodiscard]] Status growDisk(const KnownVm &vm, const QString &diskId, qint64 sizeBytes);

/// The stop command of the unit (`ExecStop`). Asks the guest to shut down and waits.
/// Returns the process exit code.
[[nodiscard]] int unitStop(const QString &uuidText);

/// The cleanup command of the unit (`ExecStopPost`). Records how the run ended and
/// removes the runtime directory. Returns the process exit code.
[[nodiscard]] int unitCleanup(const QString &uuidText);

/// Notes that a VM whose running state was loaded stands still because it was paused. QEMU itself
/// says the same as before a first start.
void markPaused(const QString &runtimeDir);

/// Removes the runtime directory of a VM that is not running.
void removeRuntimeDir(const QUuid &uuid);

/// What the launcher gets to start a VM with its present configuration.
[[nodiscard]] LaunchPlan launchPlan(const KnownVm &vm, const QString &runtimeDir, const QList<MemoryModule> &modules = {});

} // namespace VmControl

} // namespace PlasmaVm
