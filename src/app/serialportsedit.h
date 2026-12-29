// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"

#include <QWidget>

class QComboBox;
class QPushButton;
class QTreeWidget;

namespace PlasmaVm
{

/// The serial ports of a VM: which there are, and what each is connected to (SER-12).
class SerialPortsEdit : public QWidget
{
    Q_OBJECT

public:
    explicit SerialPortsEdit(QWidget *parent = nullptr);

    void setSerials(const QList<SerialConfig> &serials);
    [[nodiscard]] QList<SerialConfig> serials() const;

private:
    void refresh();
    void showSelected();
    void add();
    void remove();
    void connectSelected();
    [[nodiscard]] qsizetype selected() const;

    QList<SerialConfig> m_serials;
    QTreeWidget *m_list;
    QPushButton *m_add;
    QPushButton *m_remove;
    QComboBox *m_device;
};

} // namespace PlasmaVm
