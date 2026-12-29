// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "host/hostuse.h"
#include "util/result.h"

#include <QList>
#include <QString>
#include <QStringList>

/// The USB devices of this computer (USB-1).
namespace PlasmaVm::UsbDevices
{

/// Things that this computer misses when a VM has the device (USB-6).
enum class Role { Keyboard, Mouse, Network, Bluetooth };

struct Device {
    int bus = 0;
    int address = 0;
    /// The bus and the ports on the way, such as 1-4.2.
    QString port;
    /// Four hexadecimal digits each.
    QString vendorId;
    QString productId;
    QString maker;
    QString product;
    QString serial;
    /// In Mbit/s.
    int speed = 0;
    QList<Role> roles;
    /// Its folder in /sys.
    QString path;
    /// The file through which programs use the device. A new one each time it is plugged in.
    QString node;

    friend bool operator==(const Device &, const Device &) = default;
};

/// All devices without the hubs, by port.
[[nodiscard]] QList<Device> read(const HostUse::Source &source);

/// Maker and product for the user, or the numbers when it does not say them.
[[nodiscard]] QString title(const Device &device);
/// The same for a device that the VM should get, which may not be there.
[[nodiscard]] QString title(const UsbDeviceConfig &device);

[[nodiscard]] bool matches(const UsbDeviceConfig &wanted, const Device &device);
/// The device that @p text names: a port such as 1-4.2, or vendor:product as in 046d:c52b.
[[nodiscard]] Result<Device> find(const QList<Device> &devices, const QString &text);
/// How to find @p device again: as itself, or as what is in its port.
[[nodiscard]] UsbDeviceConfig choice(const Device &device, UsbMatch match);

/// Why the device cannot go to a VM because this computer uses it, and otherwise an empty text (USB-5).
[[nodiscard]] QString inUse(const Device &device, const HostUse::State &state);
/// What stops working here while a VM has the device; empty when nothing important does (USB-6).
[[nodiscard]] QString consequence(const Device &device);

/// What to do when the user has no rights on that file, and otherwise an empty text (USB-8).
[[nodiscard]] QString rightsProblem(const Device &device);
/// Why the USB controller of a VM may not be able to have the device, and otherwise an empty text (USB-9).
[[nodiscard]] QString speedProblem(const Device &device, UsbController controller);

} // namespace PlasmaVm::UsbDevices
