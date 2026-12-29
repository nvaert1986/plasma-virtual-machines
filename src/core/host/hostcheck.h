// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "host/qemuprobe.h"
#include "registry/registry.h"

#include <QList>
#include <QString>

#include <optional>

namespace PlasmaVm
{

enum class CheckLevel {
    Ok,
    Info,
    Warning,
    Error,
};

/// The outcome of one prerequisite check (CHK-1).
struct CheckResult {
    QString id;
    QString title;
    CheckLevel level = CheckLevel::Ok;
    /// What was found.
    QString message;
    /// What to do about it; empty when nothing needs doing.
    QString fix;
};

namespace HostCheck
{

[[nodiscard]] QString levelName(CheckLevel level);

/// True when any result is an error.
[[nodiscard]] bool hasErrors(const QList<CheckResult> &results);

/// The individual checks.
[[nodiscard]] CheckResult checkKvm();
[[nodiscard]] CheckResult checkRuntimeDir();
[[nodiscard]] CheckResult checkSystemd();
[[nodiscard]] CheckResult checkPasst();
/// Whether the user can use vhost-net (NET-14).
[[nodiscard]] bool hasVhostNet();
[[nodiscard]] CheckResult checkQemuImg();
[[nodiscard]] CheckResult checkVhostNet();
/// Whether the kernel has vsock channels for VMs (VSK-1).
[[nodiscard]] CheckResult checkVsock();
[[nodiscard]] CheckResult checkLinger();
[[nodiscard]] CheckResult checkLauncher();
[[nodiscard]] CheckResult checkUefi();
[[nodiscard]] CheckResult checkSwtpm();
[[nodiscard]] CheckResult checkVirtiofsd();
[[nodiscard]] CheckResult checkPipeWire();

/// True when PipeWire runs for this user and QEMU can use it (SND-4).
[[nodiscard]] bool canPlaySound();

/// Says that a VM that should play sound cannot do so now. Empty otherwise.
[[nodiscard]] QString soundWarning(const VmConfig &config);

/// Checks QEMU and returns what it offers when it is usable.
[[nodiscard]] CheckResult checkQemu(std::optional<QemuInfo> *info);

/// Everything `plasma-vm doctor` reports (CHK-2).
[[nodiscard]] QList<CheckResult> runAll();

/// The checks that must pass before @p vm is started (CHK-3). @p others are the other
/// known VMs, for the shared image check. Only problems are returned.
[[nodiscard]] QList<CheckResult> preflight(const KnownVm &vm, const QList<KnownVm> &others);

/// Warnings about a VM that do not block a start (CHK-4, shutdown timeout).
[[nodiscard]] QStringList warnings(const VmConfig &config, const std::optional<QemuInfo> &qemu);

} // namespace HostCheck

} // namespace PlasmaVm
