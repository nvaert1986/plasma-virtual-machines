// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "wrappedlabel.h"

#include <QEvent>

namespace PlasmaVm
{

WrappedLabel::WrappedLabel(const QString &text, QWidget *parent)
    : QLabel(text, parent)
{
    setWordWrap(true);
}

bool WrappedLabel::event(QEvent *event)
{
    const bool handled = QLabel::event(event);
    // A new text or another font arrives as a request for a new layout.
    if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest || event->type() == QEvent::FontChange || event->type() == QEvent::Show) {
        if (const int needed = heightForWidth(width()); needed > 0 && needed != minimumHeight()) {
            setMinimumHeight(needed);
        }
    }
    return handled;
}

} // namespace PlasmaVm
