// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "dropdown.h"

#include <QAbstractItemView>
#include <QWheelEvent>

#include <algorithm>

namespace PlasmaVm
{

DropDown::DropDown(QWidget *parent)
    : QComboBox(parent)
{
    // Without this the wheel would give it the focus first.
    setFocusPolicy(Qt::StrongFocus);
}

void DropDown::wheelEvent(QWheelEvent *event)
{
    if (hasFocus()) {
        QComboBox::wheelEvent(event);
    } else {
        event->ignore();
    }
}

void DropDown::showPopup()
{
    view()->setCurrentIndex(model()->index(currentIndex(), modelColumn(), rootModelIndex()));
    QComboBox::showPopup();
}

void DropDown::alignWidths(const QList<QComboBox *> &lists)
{
    int width = 0;
    for (QComboBox *list : lists) {
        // The default measures only what is in the list when it is shown for the first time. A list with
        // a width of its own, because its entries can be very long, keeps that.
        if (list->sizeAdjustPolicy() == QComboBox::AdjustToContentsOnFirstShow) {
            list->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        }
        width = std::max(width, list->sizeHint().width());
    }
    for (QComboBox *list : lists) {
        list->setFixedWidth(width);
    }
}

} // namespace PlasmaVm
