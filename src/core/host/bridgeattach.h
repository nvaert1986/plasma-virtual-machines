// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QString>

namespace PlasmaVm
{

/// Attaches a new interface to @p bridge with QEMU's own helper, which has the right to do so for
/// the bridges that the administrator allows (NET-10). Returns the open file; it closes when
/// another program is executed, and belongs to the caller.
[[nodiscard]] Result<int> attachToBridge(const QString &helperProgram, const QString &bridge);

} // namespace PlasmaVm
