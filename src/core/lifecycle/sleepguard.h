// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/systemd.h"
#include "util/result.h"

/// Pauses the running VMs before this computer sleeps, and lets them go on after it (SLP-1).
///
/// A small service does it that all VMs share. It comes with the first one and ends with the last (SLP-2).
namespace PlasmaVm::SleepGuard
{

/// The service, as a companion of a VM.
[[nodiscard]] UnitSpec unit();

/// What the service runs: waits for the computer to sleep, until it is ended. Returns the process exit code.
[[nodiscard]] int watch();

/// Pauses each VM that runs and wants it, and notes which.
void pauseAll();
/// Lets the VMs go on that pauseAll() paused, and sets their clocks right (SLP-4).
void resumeAll();

/// The switch for all VMs (SLP-5).
[[nodiscard]] bool isOn();
[[nodiscard]] Status setOn(bool on);

} // namespace PlasmaVm::SleepGuard
