// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QLabel>

namespace PlasmaVm
{

/// Text over several lines that is never cut off. A QLabel in a layout inside another one can get
/// less height than its lines need.
class WrappedLabel : public QLabel
{
    Q_OBJECT

public:
    explicit WrappedLabel(const QString &text = {}, QWidget *parent = nullptr);

protected:
    bool event(QEvent *event) override;
};

} // namespace PlasmaVm
