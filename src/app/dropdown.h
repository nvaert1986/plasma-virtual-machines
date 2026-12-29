// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QComboBox>
#include <QList>

namespace PlasmaVm
{

/// A QComboBox whose list always opens with the chosen item highlighted. Qt (6.12) leaves the
/// highlight on the item the mouse was last over, also when that item was not chosen; Enter
/// would then choose it. Use this class for every drop-down list.
class DropDown : public QComboBox
{
    Q_OBJECT

public:
    explicit DropDown(QWidget *parent = nullptr);

    void showPopup() override;

protected:
    /// Scrolling through a page must not change the list that happens to come under the mouse.
    void wheelEvent(QWheelEvent *event) override;

public:

    /// Gives all these lists the width of the widest, so that a form looks even. To be called again
    /// after their items changed.
    static void alignWidths(const QList<QComboBox *> &lists);
};

} // namespace PlasmaVm
