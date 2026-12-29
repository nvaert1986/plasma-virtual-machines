// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "keyboard/texttyper.h"
#include "registry/registry.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

namespace PlasmaVm
{
class QmpClient;
}

/// Short exchanges with a running VM through its control monitor.
namespace PlasmaVm::GuestControl
{

/// Puts the ISO file @p isoPath in a CD drive, or empties the drive when it is empty
/// (CD-2). The change is saved; a running VM changes at once. When the guest has locked
/// the tray the result is ErrorCode::Busy, unless @p force is set.
[[nodiscard]] Status changeCd(const KnownVm &vm, const QString &cdromId, const QString &isoPath, bool force);

/// Whether a file can be put in a floppy drive: small enough, and writable when it is not
/// write-protected.
[[nodiscard]] Status checkFloppyImage(const QString &imagePath, bool readOnly);

/// Puts an image in a floppy drive, or empties the drive when @p imagePath is empty (HW-7).
/// The change is saved; a running VM changes at once.
[[nodiscard]] Status changeFloppy(const KnownVm &vm, const QString &floppyId, const QString &imagePath, bool readOnly);

/// Presses keys together and releases them, such as `ctrl-alt-delete`. The names are
/// QEMU's key names plus a few common ones (`super`, `del`, `enter`, `print`).
[[nodiscard]] Status sendKeys(const KnownVm &vm, const QString &combination);

/// The longest text that typeText() takes, in characters. It would take some minutes.
inline constexpr qsizetype MaxTypedCharacters = 10000;

/// Sends key presses one after the other, as TextTyper makes them (KEY-1). When it is cancelled or fails, no key
/// stays down (KEY-6).
[[nodiscard]] Status typeKeys(const KnownVm &vm, const QList<KeyPress> &presses, const TaskControl &control = {});
/// The part of it that knows no VM. @p pauseMs is the time after each press and each release.
[[nodiscard]] Status typeKeys(QmpClient &client, const QList<KeyPress> &presses, int pauseMs, const std::function<bool()> &cancelled = {});

/// Turns a combination into QEMU's key names.
[[nodiscard]] Result<QStringList> parseKeys(const QString &combination);

/// Saves the guest's screen as a PNG file. An existing file is replaced.
[[nodiscard]] Status screenshot(const KnownVm &vm, const QString &filePath);

} // namespace PlasmaVm::GuestControl
