// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QString>

namespace PlasmaVm::MemoryBlocks
{

/// Makes the memory that a VM shares with others, or takes the one that is there, and puts a link to it in
/// @p runtimeDir (SHM-1). Only the user can open it.
[[nodiscard]] Status prepare(const MemoryBlockConfig &block, const QString &runtimeDir);

/// Gives the memory back that no VM uses any more.
void dropUnused();

} // namespace PlasmaVm::MemoryBlocks
