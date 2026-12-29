// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QString>

class KFileItem;

/// What a file is for the menu and the properties, by what Dolphin knows of it already.
namespace PlasmaVm::FileKinds
{

[[nodiscard]] bool isIso(const KFileItem &item);
[[nodiscard]] bool isDiskImage(const KFileItem &item);
/// A whole virtual machine, of this application or another, that can be imported.
[[nodiscard]] bool isMachine(const KFileItem &item);
/// The path on this computer, or empty.
[[nodiscard]] QString pathOf(const KFileItem &item);

} // namespace PlasmaVm::FileKinds
