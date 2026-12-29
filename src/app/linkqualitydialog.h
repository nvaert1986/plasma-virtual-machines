// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "switch/linksimulator.h"

#include <QDialog>

class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QSpinBox;

namespace PlasmaVm
{

/// Makes the cable of a card in an internal network worse, for testing (NET-31).
class LinkQualityDialog : public QDialog
{
    Q_OBJECT

public:
    LinkQualityDialog(const LinkQuality &toGuest, const LinkQuality &fromGuest, QWidget *parent = nullptr);

    [[nodiscard]] LinkQuality toGuest() const;
    [[nodiscard]] LinkQuality fromGuest() const;

private:
    /// The fields of one direction.
    struct Fields {
        QLabel *title = nullptr;
        QSpinBox *delay = nullptr;
        QSpinBox *jitter = nullptr;
        QDoubleSpinBox *loss = nullptr;
        QSpinBox *rate = nullptr;
    };

    Fields makeFields(const QString &name, int column);
    static void show(const Fields &fields, const LinkQuality &quality);
    static LinkQuality read(const Fields &fields);
    void showDirections();

    Fields m_toGuest;
    Fields m_fromGuest;
    QCheckBox *m_same;
};

} // namespace PlasmaVm
