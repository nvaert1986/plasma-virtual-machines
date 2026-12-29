// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QString>

class QFormLayout;

namespace PlasmaVm::FormGroups
{

/// Starts a group in a form: a heading with an icon and a line (LOOK-2). The labels of all groups
/// stay in one column, which separate boxes would not do.
void add(QFormLayout *form, const QString &iconName, const QString &title);

} // namespace PlasmaVm::FormGroups
