// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QString>

namespace PlasmaVm::PasswordHash
{

inline constexpr qsizetype MaxPasswordLength = 256;

/// The hash of a password as `/etc/shadow` has it: SHA-512 with a salt of its own, which every Linux guest reads (CIN-2).
[[nodiscard]] Result<QString> make(const QString &password);
/// Whether @p text is a hash of that kind.
[[nodiscard]] bool isHash(const QString &text);

} // namespace PlasmaVm::PasswordHash
