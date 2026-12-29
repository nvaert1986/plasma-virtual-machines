// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

namespace PlasmaVm
{

/// A command for the monitor of a running VM.
struct PlugCommand {
    QString command;
    QJsonObject arguments;

    friend bool operator==(const PlugCommand &, const PlugCommand &) = default;
};

/// Devices of a running VM, made from the same text as their part of the command line. What is
/// added while the VM runs is thereby the same as after the next start.
namespace PlugCommands
{

/// The value of an option such as `virtio-net-pci,id=net0-dev,mac=...` as the object that QMP
/// expects. The word before the first comma gets the key @p head. Dotted keys become objects.
[[nodiscard]] Result<QJsonObject> parseOption(const QString &text, const QString &head);

/// The commands for `-object`, `-blockdev`, `-netdev` and `-device`, in the same order. Any other
/// argument is an error.
[[nodiscard]] Result<QList<PlugCommand>> fromArguments(const QStringList &arguments);

} // namespace PlugCommands

} // namespace PlasmaVm
