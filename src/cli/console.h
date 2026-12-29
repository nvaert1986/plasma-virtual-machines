// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QString>

namespace PlasmaVm::Cli
{

/// Connects the terminal to a serial port socket until the user presses Ctrl+] or the
/// VM closes the port (SER-2). The terminal is restored on every way out.
[[nodiscard]] Status runConsole(const QString &socketPath);

} // namespace PlasmaVm::Cli
