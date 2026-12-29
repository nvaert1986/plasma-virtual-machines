// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/registry.h"
#include "util/result.h"

/// The screen of a VM in another program of this computer (SPC-1).
namespace PlasmaVm::OtherViewer
{

/// True when the VM runs and was started with its screen offered.
[[nodiscard]] bool isPossible(const VmConfig &config);

/// Starts remote-viewer with the screen of the VM.
[[nodiscard]] Status open(const KnownVm &vm);

} // namespace PlasmaVm::OtherViewer
