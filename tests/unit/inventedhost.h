// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QString>

namespace PlasmaVm::TestSupport
{

/// A computer that exists only as files in a folder: its USB devices, its disks and what they are used
/// for (TST-31). The application reads it when PLASMA_VM_HOST_ROOT names the folder.
class InventedHost
{
public:
    using Values = QHash<QString, QByteArray>;

    explicit InventedHost(const QString &root)
        : m_root(root)
    {
        for (const char *folder : {"proc/self", "sys/class/block", "sys/bus/usb/devices", "sys/devices", "udev"}) {
            QDir(m_root).mkpath(QString::fromLatin1(folder));
        }
        write(QStringLiteral("proc/self/mountinfo"), "22 1 0:5 / /proc rw - proc proc rw\n");
        write(QStringLiteral("proc/swaps"), "Filename Type Size Used Priority\n");
    }

    void write(const QString &file, const QByteArray &content) const
    {
        const QString path = QDir(m_root).filePath(file);
        QDir().mkpath(QFileInfo(path).path());
        QFile target(path);
        if (target.open(QIODevice::WriteOnly)) {
            target.write(content);
        }
    }

    /// A device in a port. @p values are the files in its folder; `1.0/...` is in its first interface.
    void addUsb(const QString &port, const Values &values) const
    {
        const QString folder = usbFolder(port);
        Values all{{QStringLiteral("idVendor"), "1234"},
                   {QStringLiteral("idProduct"), "0001"},
                   {QStringLiteral("busnum"), port.section(u'-', 0, 0).toLatin1()},
                   {QStringLiteral("devnum"), "5"},
                   {QStringLiteral("bDeviceClass"), "00"},
                   {QStringLiteral("speed"), "480"}};
        all.insert(values);
        for (auto value = all.cbegin(); value != all.cend(); ++value) {
            const bool inInterface = value.key().contains(u'/');
            write(folder + u'/' + (inInterface ? port + u':' : QString()) + value.key(), value.value() + '\n');
        }
        link(QStringLiteral("sys/bus/usb/devices/") + port, folder);
    }

    void removeUsb(const QString &port) const
    {
        QFile::remove(QDir(m_root).filePath(QStringLiteral("sys/bus/usb/devices/") + port));
        QDir(QDir(m_root).filePath(usbFolder(port))).removeRecursively();
    }

    /// A disk. @p below is the folder in sys/devices of what it is connected to.
    void addDisk(const QString &name, const QByteArray &number, const QString &below, qint64 sizeBytes, const QByteArray &udev) const
    {
        const QString folder = QStringLiteral("sys/devices/") + below + QStringLiteral("/block/") + name;
        addBlock(name, folder, number, sizeBytes, udev);
        write(folder + QStringLiteral("/device/model"), "Example\n");
    }

    void addPartition(const QString &disk, const QString &name, const QByteArray &number, qint64 sizeBytes, const QByteArray &udev) const
    {
        const QString folder = QDir(m_root).relativeFilePath(QFileInfo(QDir(m_root).filePath(QStringLiteral("sys/class/block/") + disk)).canonicalFilePath()) + u'/' + name;
        addBlock(name, folder, number, sizeBytes, udev);
        write(folder + QStringLiteral("/partition"), "1\n");
    }

    /// Something of the device mapper, on top of @p below.
    void addMapper(const QString &name, const QByteArray &number, const QString &below, const QByteArray &mapperName) const
    {
        const QString folder = QStringLiteral("sys/devices/virtual/block/") + name;
        addBlock(name, folder, number, 1 << 20, {});
        write(folder + QStringLiteral("/dm/name"), mapperName + '\n');
        QDir(m_root).mkpath(QStringLiteral("sys/class/block/") + below + QStringLiteral("/holders/") + name);
    }

    void mount(const QByteArray &number, const QByteArray &source, const QByteArray &place) const
    {
        QFile file(QDir(m_root).filePath(QStringLiteral("proc/self/mountinfo")));
        if (file.open(QIODevice::Append)) {
            file.write("30 22 " + number + " / " + place + " rw,relatime shared:1 master:2 - ext4 " + source + " rw\n");
        }
    }

    static QString usbFolder(const QString &port)
    {
        return QStringLiteral("sys/devices/pci0000:00/0000:00:14.0/usb") + port.section(u'-', 0, 0) + u'/' + port;
    }

private:
    void link(const QString &name, const QString &target) const
    {
        const QString path = QDir(m_root).filePath(name);
        QDir().mkpath(QFileInfo(path).path());
        QFile::link(QDir(m_root).filePath(target), path);
    }

    void addBlock(const QString &name, const QString &folder, const QByteArray &number, qint64 sizeBytes, const QByteArray &udev) const
    {
        write(folder + QStringLiteral("/dev"), number + '\n');
        write(folder + QStringLiteral("/size"), QByteArray::number(sizeBytes / 512) + '\n');
        write(folder + QStringLiteral("/ro"), "0\n");
        QDir(m_root).mkpath(folder + QStringLiteral("/holders"));
        write(QStringLiteral("udev/") + name, udev);
        link(QStringLiteral("sys/class/block/") + name, folder);
    }

    QString m_root;
};

} // namespace PlasmaVm::TestSupport
