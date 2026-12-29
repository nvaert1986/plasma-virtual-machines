// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <KPageWidget>

namespace PlasmaVm
{

/// The pages of a wizard with a list of its steps at the left (LOOK-1). A step that is done can be
/// clicked to go back to it; a later one cannot.
class StepsPages : public KPageWidget
{
    Q_OBJECT

public:
    using KPageWidget::KPageWidget;

protected:
    QAbstractItemView *createView() override;
};

} // namespace PlasmaVm
