// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/registry.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>

#include <functional>

/// VMs that are only there to make others from (TPL-1). A template is a usual VM with a mark in its settings, which
/// cannot be started or changed.
namespace PlasmaVm::Templates
{

/// Makes a template of a VM that is off, or a VM of a template.
[[nodiscard]] Status change(const KnownVm &vm, bool toTemplate);

/// What every VM made from it would have in common, and how to avoid that (TPL-5). One text for each matter.
[[nodiscard]] QStringList advice(const KnownVm &vm);

/// Whether sysprep is what prepares it (TPL-6).
[[nodiscard]] bool isWindows(const VmConfig &config);

/// Runs sysprep in a running Microsoft Windows through its QEMU guest agent, waits until that turned it off, and makes
/// the template. When sysprep fails, or @p control is cancelled, the VM stays a VM.
[[nodiscard]] Status prepareAndChange(const KnownVm &vm, const TaskControl &control = {});

/// Asks the guest agent something.
using AgentCall = std::function<Result<QJsonValue>(const QString &command, const QJsonObject &arguments)>;
struct SysprepTimes {
    int pollMs = 2000;
    /// From the end of sysprep until the guest is off. When sysprep fails, it does not turn the guest off.
    int offMs = 300000;
    /// For all of it.
    int limitMs = 3600000;
};
/// The part of it that knows no VM. Success means that the guest is off.
[[nodiscard]] Status runSysprep(const AgentCall &ask, const std::function<bool()> &isOff, const TaskControl &control, const SysprepTimes &times = {});

/// An error for a template, for whatever would start or change it.
[[nodiscard]] Status checkNoTemplate(const VmConfig &config);

} // namespace PlasmaVm::Templates
