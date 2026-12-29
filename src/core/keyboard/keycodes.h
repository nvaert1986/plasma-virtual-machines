// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QList>
#include <QtTypes>

#include <optional>

/// Keys by their position on the keyboard (SCR-4).
///
/// The guest has its own keyboard layout, so it must learn which key was pressed and not
/// which letter this computer makes of it. Linux numbers the positions (KEY_* in
/// linux/input-event-codes.h); QEMU uses the PC scan codes of the XT keyboard.
namespace PlasmaVm::KeyCodes
{

/// The code QEMU wants for a Linux key code, or nothing for a key that
/// QEMU does not know.
[[nodiscard]] std::optional<uint> qemuFromLinux(uint linuxCode);

/// The Linux key code behind QKeyEvent::nativeScanCode(), which on Wayland and X11 is the
/// key code plus 8.
[[nodiscard]] std::optional<uint> linuxFromNative(quint32 nativeScanCode);

/// All Linux key codes that can be sent.
[[nodiscard]] QList<uint> supported();

} // namespace PlasmaVm::KeyCodes
