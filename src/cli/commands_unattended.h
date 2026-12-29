// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common.h"
#include "unattended/answerfile.h"
#include "unattended/linuxanswers.h"

#include <optional>

/// A system that installs itself (UNA-1, UNL-1).
namespace PlasmaVm::Cli
{

/// The options of `create` for it.
[[nodiscard]] QList<OptionSpec> unattendedOptions();

/// At most one of the two.
struct UnattendedAnswers {
    std::optional<WindowsAnswers> windows = {};
    std::optional<LinuxAnswers> linux = {};
};

/// The answers, for which the password is asked. Nothing without `--unattended`.
[[nodiscard]] Result<UnattendedAnswers> readAnswers(const Parsed &parsed, const QString &vmName, const QString &iso);

} // namespace PlasmaVm::Cli
