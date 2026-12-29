// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusObjectPath>
#include <QDBusUnixFileDescriptor>
#include <QMutex>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QThread>
#include <QVariantMap>

#include <fcntl.h>
#include <unistd.h>

namespace PlasmaVm::TestSupport
{

/// Answers for UDisks. Every "disk" is one file (TST-31).
class InventedUdisksObject : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.UDisks2.Manager")

public:
    /// The file that is opened, and the name of the error that is given instead.
    QString file;
    QString error;
    QStringList calls;
    QMutex mutex;

public Q_SLOTS:
    QList<QDBusObjectPath> ResolveDevice(const QVariantMap &device, const QVariantMap &)
    {
        const QMutexLocker lock(&mutex);
        calls.append(device.value(QStringLiteral("path")).toString());
        return {QDBusObjectPath(QStringLiteral("/org/freedesktop/UDisks2/block_devices/example"))};
    }

    QDBusUnixFileDescriptor open(const QString &mode, const QVariantMap &options)
    {
        const QMutexLocker lock(&mutex);
        calls.append(mode + u' ' + QString::number(options.value(QStringLiteral("flags")).toInt()));
        const int descriptor = ::open(file.toUtf8().constData(), (mode == QStringLiteral("r") ? O_RDONLY : O_RDWR) | O_CLOEXEC | (options.value(QStringLiteral("flags")).toInt() & O_DIRECT));
        const QDBusUnixFileDescriptor result(descriptor);
        if (descriptor >= 0) {
            ::close(descriptor);
        }
        return result;
    }
};

class InventedUdisksBlock : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.UDisks2.Block")

public:
    explicit InventedUdisksBlock(InventedUdisksObject *manager)
        : m_manager(manager)
    {
    }

public Q_SLOTS:
    QDBusUnixFileDescriptor OpenDevice(const QString &mode, const QVariantMap &options)
    {
        QString error;
        {
            const QMutexLocker lock(&m_manager->mutex);
            error = m_manager->error;
        }
        if (!error.isEmpty()) {
            sendErrorReply(error, QStringLiteral("example"));
            return {};
        }
        return m_manager->open(mode, options);
    }

private:
    InventedUdisksObject *m_manager;
};

/// A bus of its own with a replacement for UDisks on it. PLASMA_VM_UDISKS_BUS names the bus.
class InventedUdisks
{
public:
    InventedUdisks()
        : m_block(&manager)
    {
        m_bus.start(QStringLiteral("dbus-daemon"), {QStringLiteral("--session"), QStringLiteral("--nofork"), QStringLiteral("--print-address=1")});
        if (!m_bus.waitForReadyRead(10000)) {
            return;
        }
        address = QString::fromUtf8(m_bus.readLine()).trimmed();
        // The calls of the test block its own thread, so the answers come from another one.
        manager.moveToThread(&m_thread);
        m_block.moveToThread(&m_thread);
        m_thread.start();
        QDBusConnection connection = QDBusConnection::connectToBus(address, QStringLiteral("invented-udisks"));
        works = connection.registerObject(QStringLiteral("/org/freedesktop/UDisks2/Manager"), &manager, QDBusConnection::ExportAllSlots)
            && connection.registerObject(QStringLiteral("/org/freedesktop/UDisks2/block_devices/example"), &m_block, QDBusConnection::ExportAllSlots)
            && connection.registerService(QStringLiteral("org.freedesktop.UDisks2"));
    }

    ~InventedUdisks()
    {
        QDBusConnection::disconnectFromBus(QStringLiteral("invented-udisks"));
        m_thread.quit();
        m_thread.wait();
        m_bus.terminate();
        m_bus.waitForFinished(5000);
    }
    InventedUdisks(const InventedUdisks &) = delete;
    InventedUdisks &operator=(const InventedUdisks &) = delete;

    void answer(const QString &file, const QString &error = {})
    {
        const QMutexLocker lock(&manager.mutex);
        manager.file = file;
        manager.error = error;
        manager.calls.clear();
    }

    QStringList calls()
    {
        const QMutexLocker lock(&manager.mutex);
        return manager.calls;
    }

    InventedUdisksObject manager;
    QString address;
    bool works = false;

private:
    InventedUdisksBlock m_block;
    QThread m_thread;
    QProcess m_bus;
};

} // namespace PlasmaVm::TestSupport
