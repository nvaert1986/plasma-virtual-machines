// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QString>

/// Passwords of encrypted disks on the terminal (STO-12).
namespace PlasmaVm::Cli::Password
{

/// Reads passwords from the standard input, one on each line, in place of asking for them.
void readFromInput();
/// Remembers the next password that opens the disks in KWallet (STO-13).
void rememberNext();
/// Only what KWallet has. For the start at login, where nobody can answer.
void neverAsk();

/// Lets operations ask when they need the password.
void install();

/// A password for something new, asked twice on a terminal. Says what it means first (STO-17).
[[nodiscard]] Result<QString> askNew();

/// The password of an account in Microsoft Windows, asked twice on a terminal.
[[nodiscard]] Result<QString> askForAccount(const QString &name);

/// Something that exists already, such as the key of a partition in a guest.
[[nodiscard]] Result<QString> askForKey(const QString &question);

} // namespace PlasmaVm::Cli::Password
