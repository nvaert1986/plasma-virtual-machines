// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "serialportsedit.h"

#include "dropdown.h"

#include "config/allocator.h"
#include "host/hostnetwork.h"

#include <KLocalizedString>

#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

QString connectionOf(const SerialConfig &serial)
{
    return serial.device.isEmpty() ? i18nc("@item:inlistbox serial port", "Serial console in this application")
                                   : i18nc("@item:inlistbox %1 is a serial port", "%1 of this computer", QFileInfo(serial.device).fileName());
}

} // namespace

SerialPortsEdit::SerialPortsEdit(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    auto *text = new QLabel(
        i18n("The guest counts the ports in this order: the first is COM1 in Microsoft Windows and ttyS0 in Linux. A port can be shown in this application, "
             "or be a serial port or USB adapter of this computer, to reach a switch or a router with it."),
        this);
    text->setWordWrap(true);
    layout->addWidget(text);
    auto *row = new QHBoxLayout;
    layout->addLayout(row, 1);
    m_list = new QTreeWidget(this);
    m_list->setObjectName("serials"_L1);
    m_list->setAccessibleName(i18nc("@title", "Serial Ports"));
    m_list->setRootIsDecorated(false);
    m_list->setHeaderLabels({i18nc("@title:column", "Port"), i18nc("@title:column", "In the Guest"), i18nc("@title:column", "Connected to")});
    row->addWidget(m_list, 1);
    auto *buttons = new QVBoxLayout;
    row->addLayout(buttons);
    m_add = new QPushButton(QIcon::fromTheme(u"list-add"_s), i18nc("@action:button", "Add"), this);
    m_add->setObjectName("addserial"_L1);
    m_remove = new QPushButton(QIcon::fromTheme(u"list-remove"_s), i18nc("@action:button", "Remove"), this);
    m_remove->setObjectName("removeserial"_L1);
    buttons->addWidget(m_add);
    buttons->addWidget(m_remove);
    buttons->addStretch();
    auto *form = new QFormLayout;
    layout->addLayout(form);
    m_device = new DropDown(this);
    m_device->setObjectName("serial"_L1);
    m_device->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_device->setMinimumContentsLength(34);
    m_device->setToolTip(
        i18nc("@info:tooltip", "A serial port or USB adapter of this computer can be given to the virtual machine, to reach a switch or a router with it."));
    form->addRow(i18nc("@label:listbox", "Connected to:"), m_device);
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &SerialPortsEdit::showSelected);
    connect(m_add, &QPushButton::clicked, this, &SerialPortsEdit::add);
    connect(m_remove, &QPushButton::clicked, this, &SerialPortsEdit::remove);
    connect(m_device, &QComboBox::currentIndexChanged, this, &SerialPortsEdit::connectSelected);
}

void SerialPortsEdit::setSerials(const QList<SerialConfig> &serials)
{
    m_serials = serials;
    refresh();
}

QList<SerialConfig> SerialPortsEdit::serials() const
{
    return m_serials;
}

qsizetype SerialPortsEdit::selected() const
{
    return m_list->indexOfTopLevelItem(m_list->currentItem());
}

void SerialPortsEdit::refresh()
{
    const qsizetype row = std::clamp<qsizetype>(selected(), 0, std::max<qsizetype>(m_serials.size() - 1, 0));
    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        for (qsizetype i = 0; i < m_serials.size(); ++i) {
            const SerialConfig &serial = m_serials.at(i);
            auto *item = new QTreeWidgetItem(m_list, {serial.id, i18nc("names of a serial port", "COM%1, ttyS%2", i + 1, i), connectionOf(serial)});
            item->setIcon(0, QIcon::fromTheme(serial.device.isEmpty() ? u"utilities-terminal"_s : u"network-connect"_s));
            if (i == row) {
                m_list->setCurrentItem(item);
            }
        }
        m_list->resizeColumnToContents(0);
        m_list->resizeColumnToContents(1);
    }
    m_add->setEnabled(m_serials.size() < Limits::MaxSerials);
    showSelected();
}

void SerialPortsEdit::showSelected()
{
    const QSignalBlocker blocker(m_device);
    const qsizetype row = selected();
    m_device->clear();
    m_device->setEnabled(row >= 0);
    m_remove->setEnabled(row >= 0);
    if (row < 0) {
        return;
    }
    m_device->addItem(QIcon::fromTheme(u"utilities-terminal"_s), connectionOf({}), QString());
    const QString device = m_serials.at(row).device;
    QStringList ports = HostNetwork::serialPorts();
    if (!device.isEmpty() && !ports.contains(device)) {
        // An adapter that is not plugged in now.
        ports.append(device);
    }
    for (const QString &port : std::as_const(ports)) {
        const QString name = QFileInfo(port).fileName();
        m_device->addItem(QIcon::fromTheme(u"network-connect"_s),
                          QFileInfo::exists(port) ? i18nc("@item:inlistbox %1 is a serial port", "%1 of this computer", name)
                                                  : i18nc("@item:inlistbox %1 is a serial port", "%1 (not plugged in)", name),
                          port);
    }
    m_device->setCurrentIndex(m_device->findData(device));
}

void SerialPortsEdit::add()
{
    if (Allocator::addSerial(m_serials)) {
        refresh();
        m_list->setCurrentItem(m_list->topLevelItem(m_list->topLevelItemCount() - 1));
    }
}

void SerialPortsEdit::remove()
{
    if (const qsizetype row = selected(); row >= 0 && Allocator::removeSerial(m_serials, m_serials.at(row).id)) {
        refresh();
    }
}

void SerialPortsEdit::connectSelected()
{
    const qsizetype row = selected();
    if (row < 0 || m_device->currentIndex() < 0) {
        return;
    }
    SerialConfig &serial = m_serials[row];
    serial.device = m_device->currentData().toString();
    serial.backend = serial.device.isEmpty() ? SerialBackend::Socket : SerialBackend::Host;
    QTreeWidgetItem *item = m_list->topLevelItem(static_cast<int>(row));
    item->setText(2, connectionOf(serial));
    item->setIcon(0, QIcon::fromTheme(serial.device.isEmpty() ? u"utilities-terminal"_s : u"network-connect"_s));
}

} // namespace PlasmaVm
