// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common.h"

#include <QString>

namespace PlasmaVm::Cli
{

/// The words of a command and its placeholders, such as `disk add <vm>`.
[[nodiscard]] QString commandUsage(const CommandSpec &command);

/// Help text listing all commands.
[[nodiscard]] QString overviewHelp();

/// Help text of one command.
[[nodiscard]] QString commandHelp(const CommandSpec &command);

/// Help text for a first word that has sub-commands, such as `disk`.
[[nodiscard]] QString groupHelp(const QString &word);

/// The manual page in roff format, built from the same command table as the help
/// (CLI-5).
[[nodiscard]] QString manPage();

} // namespace PlasmaVm::Cli
