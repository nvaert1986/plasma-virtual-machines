// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/registry.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QByteArray>
#include <QJsonValue>
#include <QString>
#include <QStringList>

#include <optional>

/// Runs a command in a guest through the QEMU guest agent (GCM-1). What comes back is data from the guest.
namespace PlasmaVm::GuestCommand
{

/// Of the output and of the errors, each.
inline constexpr qsizetype MaxOutputBytes = 4LL * 1024 * 1024;

struct Outcome {
    int exitCode = 0;
    /// The guest ended it, for example with "kill".
    std::optional<int> signal = {};
    QByteArray output = {};
    QByteArray errors = {};
    /// There was more than the agent or MaxOutputBytes allows.
    bool isCut = false;

    friend bool operator==(const Outcome &, const Outcome &) = default;
};

/// Runs @p program with @p arguments, without a shell, and waits until it ends. A cancelled wait does not end the
/// command in the guest.
[[nodiscard]] Result<Outcome> run(const KnownVm &vm, const QString &program, const QStringList &arguments, const TaskControl &control = {});

/// Lets the shell of the guest read @p line: cmd.exe in Microsoft Windows, sh elsewhere.
[[nodiscard]] Result<Outcome> runLine(const KnownVm &vm, const QString &line, const TaskControl &control = {});

/// The parts of it that know no VM.
[[nodiscard]] Result<Outcome> runAt(const QString &socketPath, const QString &program, const QStringList &arguments, const TaskControl &control = {});
/// Nothing while the command still runs.
[[nodiscard]] Result<std::optional<Outcome>> parseStatus(const QJsonValue &value);

/// Output as text that is safe to show: without colours, movements of the cursor and other control characters, except
/// new lines and tabs (GCM-3).
[[nodiscard]] QString readable(const QByteArray &output);

} // namespace PlasmaVm::GuestCommand
