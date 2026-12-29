// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "host/usbdevices.h"
#include "util/result.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

/// USB devices of this computer in a running VM (USB-2 to USB-9).
///
/// QEMU could look for devices itself. Then it would also take one that is mounted here, or that another
/// VM has. So a small program next to QEMU, the watcher, follows what is plugged in and out, and every
/// device goes through the same checks.
namespace PlasmaVm::UsbControl
{

/// A device that a running VM has.
struct Attached {
    /// The name QEMU knows it by.
    QString id;
    /// Its port and its file, which together tell whether it is still the same one.
    QString port;
    QString node;
    QString title;
    /// The port of the VM it is in.
    int vmPort = 0;
    /// The device of the settings it is; empty when it is there for now only (USB-4).
    QString choice;

    friend bool operator==(const Attached &, const Attached &) = default;
};

/// What `usb.json` in the runtime directory of a VM holds.
struct State {
    QString vmName;
    QList<Attached> devices;
    /// Devices of the settings that the user took back for now. They stay here until they are plugged in again.
    QStringList released;
    /// Why a device of the settings is here but not with the VM.
    QHash<QString, QString> problems;

    friend bool operator==(const State &, const State &) = default;

    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] static Result<State> fromJson(const QByteArray &data);
    /// Without the file nothing is attached.
    [[nodiscard]] static Result<State> load(const QString &runtimeDir);
};

/// What has to change so that the VM has the devices of its settings that are here. A pure function.
struct Changes {
    /// Identifiers of what goes: unplugged here, or no longer in the settings.
    QStringList remove;
    /// What comes, with the device of the settings that it is.
    QList<std::pair<UsbDevices::Device, QString>> add;
    /// What was connected by hand, with the device of the settings that it turns out to be.
    QList<std::pair<QString, QString>> link;
    /// What the user took back and is still plugged in.
    QStringList released;
};
[[nodiscard]] Changes changes(const QList<UsbDeviceConfig> &wanted, const QList<UsbDevices::Device> &present, const State &state);

/// The highest free port of the USB controller, or 0 (USB-9). USB sticks have the lowest ones.
[[nodiscard]] int freePort(const VmConfig &running, const State &state);

/// Name of the running VM that has the device, or its disk as a physical disk; empty when none has (USB-7).
[[nodiscard]] QString holder(const UsbDevices::Device &device);

/// Gives a device to a running VM for now (USB-4). The caller asked the question of USB-6 before.
[[nodiscard]] Status attach(const VmConfig &config, const UsbDevices::Device &device);
/// Takes a device back from a running VM. @p port is that of this computer.
[[nodiscard]] Status release(const VmConfig &config, const QString &port);

/// Brings the VM in line with its settings and with what is plugged in. A VM that is not running is no error.
[[nodiscard]] Status follow(const QUuid &uuid, const QString &vmFolder);

/// Starts the watcher when the settings name a device or the VM has one, and it does not run yet.
[[nodiscard]] Status startWatcher(const VmConfig &config);
/// The watcher itself. Runs until it is ended.
int watch(const QUuid &uuid);

} // namespace PlasmaVm::UsbControl
