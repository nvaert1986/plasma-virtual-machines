// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "qemu/commandline.h"
#include "util/result.h"

/// Opens a whole disk through UDisks, which asks for the password (PHY-5).
namespace PlasmaVm::DiskAccess
{

/// How long the user has for the password.
inline constexpr int PasswordTimeoutMs = 5 * 60 * 1000;

/// Returns the open file. While it is open, nothing on this computer can mount the disk or open it for
/// another VM (PHY-4). The disk is compared with the one that was chosen after it is open, so that
/// another one that was plugged in meanwhile is never used (PHY-2).
[[nodiscard]] Result<int> open(const PhysicalDiskFile &disk);

} // namespace PlasmaVm::DiskAccess
