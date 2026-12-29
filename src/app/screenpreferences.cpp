// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "screenpreferences.h"

#include <KConfigGroup>
#include <KSharedConfig>

#include <algorithm>
#include <array>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr std::array ScalingNames{
    std::pair{Scaling::ShrinkToFit, "ShrinkToFit"_L1},
    std::pair{Scaling::Fit, "Fit"_L1},
    std::pair{Scaling::WholeSteps, "WholeSteps"_L1},
    std::pair{Scaling::RealSize, "RealSize"_L1},
};

constexpr std::array ClipboardNames{
    std::pair{ClipboardMode::Off, "Off"_L1},
    std::pair{ClipboardMode::Both, "Both"_L1},
    std::pair{ClipboardMode::IntoGuest, "IntoGuest"_L1},
    std::pair{ClipboardMode::OutOfGuest, "OutOfGuest"_L1},
};

KConfigGroup screenGroup()
{
    return KSharedConfig::openStateConfig()->group(u"Screen"_s);
}

/// The other screens of a VM have groups inside the one of the VM.
KConfigGroup groupOf(const QUuid &vm, int console = 0)
{
    const KConfigGroup group = screenGroup().group(vm.toString(QUuid::WithoutBraces));
    return console == 0 ? group : group.group(QString::number(console + 1));
}

} // namespace

ScreenPreferences ScreenPreferences::load(const QUuid &vm, int console)
{
    ScreenPreferences result;
    if (vm.isNull()) {
        return result;
    }
    const KConfigGroup group = groupOf(vm, console);
    const QString name = group.readEntry("Scaling", QString());
    if (const auto found = std::ranges::find(ScalingNames, name, &decltype(ScalingNames)::value_type::second); found != ScalingNames.end()) {
        result.scaling = found->first;
    }
    result.shortcutsToGuest = group.readEntry("ShortcutsToGuest", result.shortcutsToGuest);
    result.tabletHint = group.readEntry("TabletHint", result.tabletHint);
    result.followWindow = group.readEntry("FollowWindow", result.followWindow);
    result.geometry = group.readEntry("Geometry", QByteArray());
    return result;
}

void ScreenPreferences::save(const QUuid &vm, int console) const
{
    if (vm.isNull()) {
        return;
    }
    KConfigGroup group = groupOf(vm, console);
    group.writeEntry("Scaling", QString(std::ranges::find(ScalingNames, scaling, &decltype(ScalingNames)::value_type::first)->second));
    group.writeEntry("ShortcutsToGuest", shortcutsToGuest);
    group.writeEntry("TabletHint", tabletHint);
    group.writeEntry("FollowWindow", followWindow);
    if (geometry.isEmpty()) {
        group.deleteEntry("Geometry");
    } else {
        group.writeEntry("Geometry", geometry);
    }
}

ClipboardMode ScreenPreferences::loadClipboard(const QUuid &vm)
{
    if (vm.isNull()) {
        return ClipboardMode::Off;
    }
    // Anything that is not understood is off.
    const QString name = groupOf(vm).readEntry("Clipboard", QString());
    const auto found = std::ranges::find(ClipboardNames, name, &decltype(ClipboardNames)::value_type::second);
    return found != ClipboardNames.end() ? found->first : ClipboardMode::Off;
}

void ScreenPreferences::saveClipboard(const QUuid &vm, ClipboardMode mode)
{
    if (!vm.isNull()) {
        groupOf(vm).writeEntry("Clipboard", QString(std::ranges::find(ClipboardNames, mode, &decltype(ClipboardNames)::value_type::first)->second));
    }
}

void ScreenPreferences::forget(const QUuid &vm)
{
    groupOf(vm).deleteGroup();
}

bool ScreenPreferences::knowsFullScreen()
{
    return screenGroup().readEntry("KnowsFullScreen", false);
}

void ScreenPreferences::setKnowsFullScreen()
{
    screenGroup().writeEntry("KnowsFullScreen", true);
}

} // namespace PlasmaVm
