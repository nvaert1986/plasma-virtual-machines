// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include <vector>

/// What runs as root to give cards to a VM and to give them back (CARD-6 to CARD-14).
namespace TakeCards
{

/// The program ends with this when a card cannot be given. It says why on the standard output, as
/// "problem <word> <address> <detail>".
inline constexpr int ExitProblem = 65;

/// Gives the cards to the program that started pkexec, which becomes QEMU. The first argument is how much memory it may lock, in
/// MiB. Each of the others is a card:
///   card=<address>=<vendor>:<device>
///   part=<address>=<vendor>:<device>=<how many to make when there are none>=<MAC address or ->
/// For each it writes the address that the VM gets.
[[nodiscard]] int take(const std::vector<std::string> &arguments);

/// Waits until the process ends, and gives the functions their drivers back: <process> <start time> <address>=<driver>...
/// Runs as a service of the system, so that it also works when the session of the user ends (CARD-8).
[[nodiscard]] int giveBack(const std::vector<std::string> &arguments);

} // namespace TakeCards
