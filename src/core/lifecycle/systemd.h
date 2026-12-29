// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QDateTime>
#include <QString>
#include <QStringList>

#include <optional>

namespace PlasmaVm
{

/// For a program that reads what somebody else made: it has no network, and of the files of this computer only
/// its own libraries and what is named here.
struct ClosedOff {
    QStringList readable;
    /// A folder, for example for a socket.
    QString writable;
    qint64 memoryBytes = 512LL * 1024 * 1024;
};

/// A transient service unit to start (LIFE-1).
struct UnitSpec {
    QString name;
    QString description;
    /// Program and arguments of the main process.
    QStringList execStart;
    QStringList execStop;
    QStringList execStopPost;
    int timeoutStopSec = 90;
    QString workingDirectory;
    QString slice;
    /// The program reports itself that it is ready.
    bool notifies = false;
    /// Ends with the last unit that needs it, and is started again when it fails.
    bool shared = false;
    /// Shared units that have to be ready before this one starts. One that exists already is used.
    QList<UnitSpec> companions = {};
    /// A unit that this one belongs to. It ends after that one (PLUG-9).
    QString partOf = {};
    /// The unit stays after its program ended, for the sake of its companions.
    bool remains = false;
    /// What others may not do with the files it makes. Those of a VM are only for the user.
    unsigned fileMask = 077;
    /// Variables, as NAME=value.
    QStringList environment = {};
    /// An open file that becomes the standard input of the program; -1 for none. systemd gets a copy.
    int standardInput = -1;
    /// 150 for one and a half processors, 0 for no limit (ADV-5).
    int cpuLimitPercent = 0;
    /// Processors of this computer that the unit stays on; empty for all (ADV-6).
    QList<int> cpus = {};
    std::optional<ClosedOff> closedOff = {};
};

enum class UnitState {
    Absent,
    Inactive,
    Activating,
    Active,
    Deactivating,
    Failed,
};

/// Access to the systemd user manager over its D-Bus interface.
namespace Systemd
{

/// Succeeds when the user manager answers.
[[nodiscard]] Status available();

/// Tells systemd that this process, a unit with UnitSpec::notifies, is ready.
void notifyReady();

/// Creates and starts a transient service and waits for its start job. Success means
/// the main process was executed, not that it is still running.
[[nodiscard]] Status startTransient(const UnitSpec &spec, int timeoutMs);

[[nodiscard]] Result<UnitState> state(const QString &unit);

/// Where a running service is on this computer.
struct Place {
    qint64 mainPid = 0;
    /// Below /sys/fs/cgroup, with a slash in front.
    QString controlGroup;
};
[[nodiscard]] Result<Place> place(const QString &unit);

/// Stops a unit and waits for the stop job. A unit that does not exist counts as stopped.
[[nodiscard]] Status stop(const QString &unit, int timeoutMs);

/// Changes how much processor time a running unit may use, 0 for no limit.
[[nodiscard]] Status setCpuLimit(const QString &unit, int percent);

/// Sends SIGKILL to all processes of the unit.
[[nodiscard]] Status kill(const QString &unit);

/// Names of loaded units that start with @p prefix.
[[nodiscard]] Result<QStringList> unitsWithPrefix(const QString &prefix);

/// The last lines the unit wrote to the journal since @p since.
[[nodiscard]] QStringList journalTail(const QString &unit, const QDateTime &since, int lines = 30);

} // namespace Systemd

} // namespace PlasmaVm
