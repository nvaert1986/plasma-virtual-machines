// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QUuid>

namespace PlasmaVm
{

/// How the picture of the guest is fitted in the window (SCR-15).
enum class Scaling {
    /// Smaller when needed, never larger than one guest pixel for each point of the desktop.
    ShrinkToFit,
    /// As large as possible, with the right proportions.
    Fit,
    /// Two, three or more times as large, and sharp.
    WholeSteps,
    /// One guest pixel is one pixel of the monitor.
    RealSize,
};

/// Which way copied text goes between the desktop and a guest (CLP-1).
enum class ClipboardMode {
    Off,
    Both,
    IntoGuest,
    OutOfGuest,
};

/// How the user likes to see one screen of a VM. This says nothing about the VM, so it is in the
/// state file of the application and not in the folder of the VM (SCR-16).
struct ScreenPreferences {
    Scaling scaling = Scaling::ShrinkToFit;
    /// Shortcuts of the desktop go to the guest, also when it is not in full screen (SCR-19).
    bool shortcutsToGuest = false;
    /// Offer a tablet when the guest has none (SCR-22).
    bool tabletHint = true;
    /// The guest uses the size that its screen has here (SCR-27).
    bool followWindow = true;
    /// Of the window of its own (SCR-13).
    QByteArray geometry = {};

    [[nodiscard]] static ScreenPreferences load(const QUuid &vm, int console = 0);
    void save(const QUuid &vm, int console = 0) const;
    /// The clipboard is one for all screens of a VM (CLP-1, CLP-8).
    [[nodiscard]] static ClipboardMode loadClipboard(const QUuid &vm);
    static void saveClipboard(const QUuid &vm, ClipboardMode mode);
    /// For a VM that is deleted.
    static void forget(const QUuid &vm);

    /// Whether the user was told how to leave full screen (SCR-12). For all VMs together.
    [[nodiscard]] static bool knowsFullScreen();
    static void setKnowsFullScreen();

    friend bool operator==(const ScreenPreferences &, const ScreenPreferences &) = default;
};

} // namespace PlasmaVm
