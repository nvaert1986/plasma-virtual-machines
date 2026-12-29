// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QString>
#include <QStringList>

#include <optional>

/// What the network and the serial ports of this computer offer. Everything here only looks; the
/// application never changes the network of the computer (G4).
namespace PlasmaVm::HostNetwork
{

/// The bridges of this computer (NET-13).
[[nodiscard]] QStringList bridges();
/// The TAP interfaces that the user may use (NET-22).
[[nodiscard]] QStringList tapInterfaces();
[[nodiscard]] bool isBridge(const QString &name);
[[nodiscard]] bool exists(const QString &name);
[[nodiscard]] bool isOwnTap(const QString &name);

/// Whether the rules in @p text, the content of QEMU's bridge.conf, allow @p bridge. Empty when
/// they refer to another file, whose rules are not known here.
[[nodiscard]] std::optional<bool> isAllowed(const QString &text, const QString &bridge);
/// The same for the file of this computer; empty as well when the user cannot read it.
[[nodiscard]] std::optional<bool> isAllowed(const QString &bridge);
/// What the administrator has to do once for a bridge.
[[nodiscard]] QString allowCommand(const QString &bridge);
/// Whether the helper program has the right to attach interfaces.
[[nodiscard]] bool hasRights(const QString &helper);

/// An address in a private network that the computer is not in, such as 192.168.56.1/24.
[[nodiscard]] QString freeAddress();
/// The arguments with which nmcli makes a TAP interface of the user (NET-22).
[[nodiscard]] QStringList tapArguments(const QString &name, const QString &address);

/// The serial ports of this computer, by the names that stay the same (SER-12).
[[nodiscard]] QStringList serialPorts();

} // namespace PlasmaVm::HostNetwork
