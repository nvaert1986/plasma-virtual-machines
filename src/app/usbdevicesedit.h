// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "host/usbdevices.h"

#include <QTimer>
#include <QWidget>

class QComboBox;
class QMenu;
class QPushButton;
class QTreeWidget;

namespace PlasmaVm
{

/// The USB devices of this computer that a VM gets at every start (USB-1, USB-2).
class UsbDevicesEdit : public QWidget
{
    Q_OBJECT

public:
    explicit UsbDevicesEdit(QWidget *parent = nullptr);

    void setDevices(const QList<UsbDeviceConfig> &devices);
    [[nodiscard]] QList<UsbDeviceConfig> devices() const;

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    /// Looks at what is plugged in now.
    void lookAgain();
    void refresh();
    void showSelected();
    void fillMenu();
    void ask(const UsbDevices::Device &device);
    void add(const UsbDevices::Device &device);
    void remove();
    void changeMatch();
    [[nodiscard]] qsizetype selected() const;
    [[nodiscard]] const UsbDevices::Device *present(const UsbDeviceConfig &wanted) const;

    QList<UsbDeviceConfig> m_devices;
    QList<UsbDevices::Device> m_present;
    QTreeWidget *m_list;
    QPushButton *m_add;
    QMenu *m_menu;
    QPushButton *m_remove;
    QComboBox *m_match;
    QTimer m_timer;
};

} // namespace PlasmaVm
