// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QString>

namespace PlasmaVm
{

/// Parses a port forward written as `tcp:2222:22`, `udp:127.0.0.1:5353:53` or
/// `tcp:[::1]:8080:80`: protocol, optional host address (default 127.0.0.1), host port,
/// guest port.
[[nodiscard]] Result<PortForward> parsePortForward(const QString &text);

/// The inverse of parsePortForward(), always with the host address.
[[nodiscard]] QString formatPortForward(const PortForward &forward);

} // namespace PlasmaVm
