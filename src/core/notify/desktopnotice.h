// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QString>

namespace PlasmaVm::DesktopNotice
{

/// A notification from a program without a window, such as one that a timer started. @p event is one of the notifyrc file.
void send(const QString &event, const QString &title, const QString &text);

} // namespace PlasmaVm::DesktopNotice
