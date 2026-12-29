// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QString>

/// What the hardware is for, in plain words (LOOK-4). The wizard and the settings say the same.
namespace PlasmaVm::Hints
{

[[nodiscard]] QString chipset();
[[nodiscard]] QString firmware();
[[nodiscard]] QString secureBoot();
[[nodiscard]] QString tpm();
[[nodiscard]] QString diskConnection();
[[nodiscard]] QString nicModel();
[[nodiscard]] QString displayAdapter();
[[nodiscard]] QString soundCard();
[[nodiscard]] QString hyperV();
[[nodiscard]] QString microphone();
[[nodiscard]] QString acceleration();
[[nodiscard]] QString spiceAgent();
[[nodiscard]] QString qemuAgent();
/// The VM was started without a channel for the agent of SPICE (AGT-3).
[[nodiscard]] QString noAgentChannel();
/// Nothing in the guest answers on it.
[[nodiscard]] QString agentIsSilent();

} // namespace PlasmaVm::Hints
