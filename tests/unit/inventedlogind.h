// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusUnixFileDescriptor>
#include <QMutex>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QThread>

#include <array>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace PlasmaVm::TestSupport
{

/// Answers for the login manager, so that no test makes this computer sleep (TST-48).
class InventedLogindObject : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.login1.Manager")

public:
    QStringList allCalls()
    {
        const QMutexLocker lock(&m_mutex);
        return m_calls;
    }

    ~InventedLogindObject() override
    {
        closeEnd();
    }

    /// Whether the program still holds the lock that it asked for last.
    bool isHeld()
    {
        const QMutexLocker lock(&m_mutex);
        char byte = 0;
        return m_end >= 0 && ::read(m_end, &byte, 1) < 0 && errno == EAGAIN;
    }

public Q_SLOTS:
    QDBusUnixFileDescriptor Inhibit(const QString &what, const QString &who, const QString &why, const QString &mode)
    {
        const QMutexLocker lock(&m_mutex);
        m_calls.append(QStringList{what, who, why, mode}.join(u'|'));
        closeEnd();
        std::array<int, 2> ends{-1, -1};
        if (::pipe2(ends.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
            return {};
        }
        m_end = ends[0];
        const QDBusUnixFileDescriptor given(ends[1]);
        ::close(ends[1]);
        return given;
    }

private:
    void closeEnd()
    {
        if (m_end >= 0) {
            ::close(m_end);
            m_end = -1;
        }
    }

    QMutex m_mutex;
    QStringList m_calls;
    int m_end = -1;
};

/// A bus of its own with that on it. PLASMA_VM_LOGIND_BUS names the bus.
class InventedLogind
{
public:
    InventedLogind()
    {
        m_bus.start(QStringLiteral("dbus-daemon"), {QStringLiteral("--session"), QStringLiteral("--nofork"), QStringLiteral("--print-address=1")});
        if (!m_bus.waitForReadyRead(10000)) {
            return;
        }
        address = QString::fromUtf8(m_bus.readLine()).trimmed();
        // The test itself often waits for a program, so the answers come from another thread.
        manager.moveToThread(&m_thread);
        m_thread.start();
        QDBusConnection connection = QDBusConnection::connectToBus(address, QStringLiteral("invented-logind"));
        works = connection.registerObject(QStringLiteral("/org/freedesktop/login1"), &manager, QDBusConnection::ExportAllSlots)
            && connection.registerService(QStringLiteral("org.freedesktop.login1"));
    }

    ~InventedLogind()
    {
        QDBusConnection::disconnectFromBus(QStringLiteral("invented-logind"));
        m_thread.quit();
        m_thread.wait();
        m_bus.terminate();
        m_bus.waitForFinished(5000);
    }
    InventedLogind(const InventedLogind &) = delete;
    InventedLogind &operator=(const InventedLogind &) = delete;

    void prepareForSleep(bool sleeping)
    {
        QDBusMessage signal = QDBusMessage::createSignal(QStringLiteral("/org/freedesktop/login1"),
                                                         QStringLiteral("org.freedesktop.login1.Manager"),
                                                         QStringLiteral("PrepareForSleep"));
        signal << sleeping;
        QDBusConnection(QStringLiteral("invented-logind")).send(signal);
    }

    InventedLogindObject manager;
    QString address;
    bool works = false;

private:
    QThread m_thread;
    QProcess m_bus;
};

} // namespace PlasmaVm::TestSupport
