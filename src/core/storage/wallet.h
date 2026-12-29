// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QString>
#include <QUuid>

#include <optional>

/// Passwords of encrypted disks in KWallet, only when the user chose that (STO-13). Over D-Bus, so
/// that the command line tool needs nothing of the desktop. The wallet itself may ask for its own
/// password, so none of this belongs in the thread of the window.
namespace PlasmaVm::Wallet
{

[[nodiscard]] bool isAvailable();
/// Nothing when there is none, or when the user keeps the wallet closed.
[[nodiscard]] std::optional<QString> read(const QUuid &vm);
[[nodiscard]] Status write(const QUuid &vm, const QString &password);
/// Does not open a wallet that is closed for a VM of which nothing was remembered.
void remove(const QUuid &vm);
[[nodiscard]] bool has(const QUuid &vm);

} // namespace PlasmaVm::Wallet
