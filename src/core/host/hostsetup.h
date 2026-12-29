// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "qemu/commandline.h"
#include "util/result.h"

#include <QString>

/// The only places where the application changes the network of this computer, each at the explicit
/// request of the user (NET-22, NET-25). They wait for a password, so they belong in the background.
namespace PlasmaVm::HostSetup
{

/// Allows QEMU's bridge helper to use @p bridge, after the password of an administrator. It stays
/// allowed.
[[nodiscard]] Status allowBridge(const QString &bridge);

/// Whether other users, such as UDisks, may use what a program of the user shows with FUSE (BRW-25).
[[nodiscard]] bool isFuseShared();
/// Adds the line for that to /etc/fuse.conf, after the password of an administrator.
[[nodiscard]] Status shareFuse();
/// The same as a command for root.
[[nodiscard]] QString shareFuseCommand();

/// Asks an administrator to give these cards to the program that calls this, which becomes QEMU (CARD-6). They go back by
/// themselves when it ends. Returns the address of each.
[[nodiscard]] Result<QStringList> takeCards(const QList<CardRequest> &cards, qint64 lockedMiB);

/// Checks an address such as 192.168.56.1/24 for a host interface: it has to be an address in an
/// IPv4 network that the computer is not in yet.
[[nodiscard]] Status checkAddress(const QString &address);

/// Makes a TAP interface that belongs to the user, through NetworkManager. It is there again after
/// a restart of the computer. NetworkManager decides whether that needs a password.
[[nodiscard]] Status createHostInterface(const QString &name, const QString &address);

} // namespace PlasmaVm::HostSetup
