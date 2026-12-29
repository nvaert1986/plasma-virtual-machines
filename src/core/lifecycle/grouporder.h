// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/groups.h"
#include "registry/registry.h"
#include "util/result.h"

#include <QList>
#include <QString>

#include <functional>

namespace PlasmaVm::GroupOrder
{

/// How long a guest has until its agent answers.
inline constexpr int AgentWaitSec = 300;

/// The VMs of @p group in the order in which they start: first those with a place, then by name.
[[nodiscard]] QList<KnownVm> members(const Groups &groups, const QString &group, const QList<KnownVm> &vms);

/// The new places of @p vms, from 1. The waits stay.
[[nodiscard]] Status arrange(Groups &groups, const QList<QUuid> &vms);

/// Whether each VM that has to be waited for can answer. Asked before the first one starts.
[[nodiscard]] Status check(const Groups &groups, const QList<KnownVm> &members);

/// Asks once, for at most some seconds.
[[nodiscard]] bool agentAnswers(const VmConfig &config);

/// Waits after the start of @p vm, for a command. A VM that ends while it is waited for is an error.
[[nodiscard]] Status waitAfter(const KnownVm &vm, const GroupStep &step);

/// The message when one of a group fails: which one, why, and which were left alone.
[[nodiscard]] Error stoppedAt(const QString &vm, const Error &error, const QStringList &others);

} // namespace PlasmaVm::GroupOrder
