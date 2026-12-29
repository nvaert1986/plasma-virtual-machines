// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "usbdevicesedit.h"

#include "dropdown.h"
#include "messages.h"

#include "config/allocator.h"

#include <KLocalizedString>

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

UsbDevicesEdit::UsbDevicesEdit(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    auto *text = new QLabel(i18n("The virtual machine gets these USB devices when it starts, and later as soon as they are plugged in. This computer cannot use them meanwhile. "
                                 "To give a device to a running virtual machine only for now, use USB Devices in the menu Virtual Machine."),
                            this);
    text->setWordWrap(true);
    layout->addWidget(text);
    auto *row = new QHBoxLayout;
    layout->addLayout(row, 1);
    m_list = new QTreeWidget(this);
    m_list->setObjectName("usbdevices"_L1);
    m_list->setAccessibleName(i18nc("@title", "USB Devices"));
    m_list->setRootIsDecorated(false);
    m_list->setHeaderLabels({i18nc("@title:column", "Device"), i18nc("@title:column", "Found by"), i18nc("@title:column", "Now")});
    row->addWidget(m_list, 1);
    auto *buttons = new QVBoxLayout;
    row->addLayout(buttons);
    m_add = new QPushButton(QIcon::fromTheme(u"list-add"_s), i18nc("@action:button", "Add"), this);
    m_add->setObjectName("addusb"_L1);
    m_menu = new QMenu(m_add);
    m_menu->setToolTipsVisible(true);
    m_add->setMenu(m_menu);
    m_remove = new QPushButton(QIcon::fromTheme(u"list-remove"_s), i18nc("@action:button", "Remove"), this);
    m_remove->setObjectName("removeusb"_L1);
    buttons->addWidget(m_add);
    buttons->addWidget(m_remove);
    buttons->addStretch();
    auto *form = new QFormLayout;
    layout->addLayout(form);
    m_match = new DropDown(this);
    m_match->setObjectName("usbmatch"_L1);
    m_match->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_match->setMinimumContentsLength(34);
    m_match->setToolTip(i18nc("@info:tooltip", "By its place, the virtual machine gets whatever is plugged in there. This can be changed while the device is plugged in."));
    form->addRow(i18nc("@label:listbox how a USB device is recognised", "Find it by:"), m_match);
    connect(m_menu, &QMenu::aboutToShow, this, &UsbDevicesEdit::fillMenu);
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &UsbDevicesEdit::showSelected);
    connect(m_remove, &QPushButton::clicked, this, &UsbDevicesEdit::remove);
    connect(m_match, &QComboBox::currentIndexChanged, this, &UsbDevicesEdit::changeMatch);
    m_timer.setInterval(2000);
    connect(&m_timer, &QTimer::timeout, this, &UsbDevicesEdit::lookAgain);
}

void UsbDevicesEdit::setDevices(const QList<UsbDeviceConfig> &devices)
{
    m_devices = devices;
    m_present = UsbDevices::read(HostUse::thisComputer());
    refresh();
}

QList<UsbDeviceConfig> UsbDevicesEdit::devices() const
{
    return m_devices;
}

void UsbDevicesEdit::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    lookAgain();
    m_timer.start();
}

void UsbDevicesEdit::hideEvent(QHideEvent *event)
{
    m_timer.stop();
    QWidget::hideEvent(event);
}

void UsbDevicesEdit::lookAgain()
{
    QList<UsbDevices::Device> now = UsbDevices::read(HostUse::thisComputer());
    if (now != m_present) {
        m_present = std::move(now);
        refresh();
    }
}

const UsbDevices::Device *UsbDevicesEdit::present(const UsbDeviceConfig &wanted) const
{
    const auto found = std::ranges::find_if(m_present, [&wanted](const UsbDevices::Device &device) {
        return UsbDevices::matches(wanted, device);
    });
    return found == m_present.end() ? nullptr : &*found;
}

qsizetype UsbDevicesEdit::selected() const
{
    return m_list->indexOfTopLevelItem(m_list->currentItem());
}

void UsbDevicesEdit::refresh()
{
    const qsizetype row = std::clamp<qsizetype>(selected(), 0, std::max<qsizetype>(m_devices.size() - 1, 0));
    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        for (qsizetype i = 0; i < m_devices.size(); ++i) {
            const UsbDeviceConfig &wanted = m_devices.at(i);
            const UsbDevices::Device *device = present(wanted);
            const QString way = wanted.match == UsbMatch::Port ? i18nc("place of a USB device", "Port %1", wanted.port) : i18nc("a USB device is recognised by itself", "The device itself");
            const QString now = device == nullptr ? i18nc("a USB device", "Not plugged in")
                : wanted.match == UsbMatch::Port  ? UsbDevices::title(*device)
                                                  : i18nc("place of a USB device", "In port %1", device->port);
            auto *item = new QTreeWidgetItem(m_list, {UsbDevices::title(wanted), way, now});
            item->setIcon(0, QIcon::fromTheme(u"drive-removable-media-usb"_s));
            if (i == row) {
                m_list->setCurrentItem(item);
            }
        }
        for (int column = 0; column < 2; ++column) {
            m_list->resizeColumnToContents(column);
        }
    }
    showSelected();
}

void UsbDevicesEdit::showSelected()
{
    const QSignalBlocker blocker(m_match);
    const qsizetype row = selected();
    m_match->clear();
    m_remove->setEnabled(row >= 0);
    m_match->setEnabled(row >= 0 && present(m_devices.at(row)) != nullptr);
    if (row < 0) {
        return;
    }
    const UsbDeviceConfig &wanted = m_devices.at(row);
    const UsbDevices::Device *device = present(wanted);
    m_match->addItem(i18nc("@item:inlistbox how a USB device is recognised", "The device itself, in any port"), static_cast<int>(UsbMatch::Device));
    const QString port = device != nullptr ? device->port : wanted.port;
    m_match->addItem(port.isEmpty() ? i18nc("@item:inlistbox how a USB device is recognised", "Its place, whatever is plugged in there")
                                    : i18nc("@item:inlistbox how a USB device is recognised", "Port %1, whatever is plugged in there", port),
                     static_cast<int>(UsbMatch::Port));
    m_match->setCurrentIndex(m_match->findData(static_cast<int>(wanted.match)));
}

void UsbDevicesEdit::fillMenu()
{
    lookAgain();
    m_menu->clear();
    for (const UsbDevices::Device &device : std::as_const(m_present)) {
        const bool chosen = std::ranges::any_of(m_devices, [&device](const UsbDeviceConfig &wanted) {
            return UsbDevices::matches(wanted, device);
        });
        if (chosen) {
            continue;
        }
        // An ampersand in a name is no shortcut.
        QAction *action = m_menu->addAction(QIcon::fromTheme(u"drive-removable-media-usb"_s),
                                            i18nc("@action:inmenu USB device and its place", "%1 (port %2)", UsbDevices::title(device), device.port).replace(u'&', u"&&"_s));
        action->setData(device.port);
        connect(action, &QAction::triggered, this, [this, device] {
            ask(device);
        });
    }
    if (m_menu->isEmpty()) {
        m_menu->addAction(i18nc("@action:inmenu", "No other USB devices are plugged in"))->setEnabled(false);
    }
}

void UsbDevicesEdit::ask(const UsbDevices::Device &device)
{
    const QString consequence = UsbDevices::consequence(device);
    if (consequence.isEmpty()) {
        add(device);
        return;
    }
    Messages::askDangerous(this, i18nc("@title:window", "Add a USB Device"), consequence, i18nc("@action:button", "Add"), u"list-add"_s, [this, device] {
        add(device);
    });
}

void UsbDevicesEdit::add(const UsbDevices::Device &device)
{
    // Whether the USB controller has a port for it, the check at saving tells.
    Allocator::addUsbDevice(m_devices, UsbDevices::choice(device, UsbMatch::Device));
    refresh();
    m_list->setCurrentItem(m_list->topLevelItem(m_list->topLevelItemCount() - 1));
}

void UsbDevicesEdit::remove()
{
    if (const qsizetype row = selected(); row >= 0) {
        m_devices.removeAt(row);
        refresh();
    }
}

void UsbDevicesEdit::changeMatch()
{
    const qsizetype row = selected();
    if (row < 0 || m_match->currentIndex() < 0) {
        return;
    }
    UsbDeviceConfig &wanted = m_devices[row];
    if (const UsbDevices::Device *device = present(wanted)) {
        const QString id = wanted.id;
        wanted = UsbDevices::choice(*device, static_cast<UsbMatch>(m_match->currentData().toInt()));
        wanted.id = id;
        refresh();
    }
}

} // namespace PlasmaVm
