// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

namespace PlasmaVm
{

/// Stands between QEMU, which connects to @p vmSocket, and the application, which connects to
/// @p applicationSocket whenever it wants (AGT-3).
///
/// The guest notices when nobody listens to its desktop agent, and the one for Windows then gives up
/// until the next start of the system. With this in between, somebody always listens. What the guest
/// says while the application is away is lost, and both sides always get whole messages.
///
/// Returns when QEMU ends: 0, or 1 when the sockets could not be made.
int runAgentRelay(const char *vmSocket, const char *applicationSocket);

} // namespace PlasmaVm
