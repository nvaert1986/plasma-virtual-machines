// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "keyboard/keycodes.h"

#include <algorithm>
#include <array>

namespace PlasmaVm::KeyCodes
{

namespace
{

struct Pair {
    uint linuxCode;
    uint qemuCode;
};

// Codes 1 to 83 are the same in both. The rest, by Linux code; QEMU marks the keys that send
// an E0 prefix by adding 0x80. Zenkaku/Hankaku (85) and Katakana (90) are left out: QEMU has
// no key of that name and drops them.
constexpr uint LastEqualCode = 83;
constexpr std::array Others{
    Pair{86, 0x56}, // the key left of Z on ISO keyboards
    Pair{87, 0x57}, // F11
    Pair{88, 0x58}, // F12
    Pair{89, 0x73}, // Ro
    Pair{91, 0x77}, // Hiragana
    Pair{92, 0x79}, // Henkan
    Pair{93, 0x70}, // Katakana/Hiragana
    Pair{94, 0x7b}, // Muhenkan
    Pair{96, 0x9c}, // keypad Enter
    Pair{97, 0x9d}, // right Ctrl
    Pair{98, 0xb5}, // keypad /
    Pair{99, 0x54}, // Print Screen
    Pair{100, 0xb8}, // right Alt
    Pair{102, 0xc7}, // Home
    Pair{103, 0xc8}, // Up
    Pair{104, 0xc9}, // Page Up
    Pair{105, 0xcb}, // Left
    Pair{106, 0xcd}, // Right
    Pair{107, 0xcf}, // End
    Pair{108, 0xd0}, // Down
    Pair{109, 0xd1}, // Page Down
    Pair{110, 0xd2}, // Insert
    Pair{111, 0xd3}, // Delete
    Pair{113, 0xa0}, // Mute
    Pair{114, 0xae}, // volume down
    Pair{115, 0xb0}, // volume up
    Pair{117, 0x59}, // keypad =
    Pair{119, 0xc6}, // Pause
    Pair{121, 0x7e}, // keypad ,
    Pair{122, 0x72}, // Hangul
    Pair{123, 0x71}, // Hanja
    Pair{124, 0x7d}, // Yen
    Pair{125, 0xdb}, // left Meta
    Pair{126, 0xdc}, // right Meta
    Pair{127, 0xdd}, // Menu
};

} // namespace

std::optional<uint> qemuFromLinux(uint linuxCode)
{
    if (linuxCode >= 1 && linuxCode <= LastEqualCode) {
        return linuxCode;
    }
    const auto found = std::ranges::find(Others, linuxCode, &Pair::linuxCode);
    return found == Others.end() ? std::nullopt : std::optional(found->qemuCode);
}

std::optional<uint> linuxFromNative(quint32 nativeScanCode)
{
    constexpr quint32 Offset = 8;
    if (nativeScanCode <= Offset || nativeScanCode > 0x2ff + Offset) {
        return std::nullopt;
    }
    return nativeScanCode - Offset;
}

QList<uint> supported()
{
    QList<uint> codes;
    for (uint code = 1; code <= LastEqualCode; ++code) {
        codes.append(code);
    }
    for (const Pair &pair : Others) {
        codes.append(pair.linuxCode);
    }
    return codes;
}

} // namespace PlasmaVm::KeyCodes
