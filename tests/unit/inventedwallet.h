// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QDBusConnection>
#include <QMap>
#include <QMutex>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QThread>

namespace PlasmaVm::TestSupport
{

/// Answers for KWallet, with one wallet that holds one kind of folder.
class InventedWalletObject : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.KWallet")

public:
    QMutex mutex;
    bool enabled = true;
    /// Whether the user opens the wallet when asked.
    bool opens = true;
    int openings = 0;
    bool folder = false;
    QMap<QString, QString> passwords;

public Q_SLOTS:
    bool isEnabled()
    {
        const QMutexLocker lock(&mutex);
        return enabled;
    }

    QString networkWallet()
    {
        return QStringLiteral("example");
    }

    int open(const QString &wallet, qlonglong, const QString &)
    {
        const QMutexLocker lock(&mutex);
        ++openings;
        return opens && wallet == QStringLiteral("example") ? Handle : -1;
    }

    bool keyDoesNotExist(const QString &, const QString &, const QString &key)
    {
        const QMutexLocker lock(&mutex);
        return !passwords.contains(key);
    }

    bool hasFolder(int handle, const QString &, const QString &)
    {
        const QMutexLocker lock(&mutex);
        return handle == Handle && folder;
    }

    bool createFolder(int handle, const QString &, const QString &)
    {
        const QMutexLocker lock(&mutex);
        folder = handle == Handle;
        return folder;
    }

    QString readPassword(int handle, const QString &, const QString &key, const QString &)
    {
        const QMutexLocker lock(&mutex);
        return handle == Handle ? passwords.value(key) : QString();
    }

    int writePassword(int handle, const QString &, const QString &key, const QString &value, const QString &)
    {
        const QMutexLocker lock(&mutex);
        if (handle != Handle || !folder) {
            return -1;
        }
        passwords.insert(key, value);
        return 0;
    }

    int removeEntry(int handle, const QString &, const QString &key, const QString &)
    {
        const QMutexLocker lock(&mutex);
        return handle == Handle && passwords.remove(key) > 0 ? 0 : -1;
    }

private:
    static constexpr int Handle = 7;
};

/// A bus of its own with a replacement for KWallet on it. PLASMA_VM_WALLET_BUS names the bus.
class InventedWallet
{
public:
    InventedWallet()
    {
        m_bus.start(QStringLiteral("dbus-daemon"), {QStringLiteral("--session"), QStringLiteral("--nofork"), QStringLiteral("--print-address=1")});
        if (!m_bus.waitForReadyRead(10000)) {
            return;
        }
        address = QString::fromUtf8(m_bus.readLine()).trimmed();
        // The calls of the test block its own thread, so the answers come from another one.
        wallet.moveToThread(&m_thread);
        m_thread.start();
        QDBusConnection connection = QDBusConnection::connectToBus(address, QStringLiteral("invented-wallet"));
        works = connection.registerObject(QStringLiteral("/modules/kwalletd6"), &wallet, QDBusConnection::ExportAllSlots)
            && connection.registerService(QStringLiteral("org.kde.kwalletd6"));
        m_before = qgetenv("PLASMA_VM_WALLET_BUS");
        QDBusConnection::disconnectFromBus(QStringLiteral("plasma-vm-wallet"));
        qputenv("PLASMA_VM_WALLET_BUS", address.toUtf8());
    }

    ~InventedWallet()
    {
        qputenv("PLASMA_VM_WALLET_BUS", m_before);
        QDBusConnection::disconnectFromBus(QStringLiteral("plasma-vm-wallet"));
        QDBusConnection::disconnectFromBus(QStringLiteral("invented-wallet"));
        m_thread.quit();
        m_thread.wait();
        m_bus.terminate();
        m_bus.waitForFinished(5000);
    }
    InventedWallet(const InventedWallet &) = delete;
    InventedWallet &operator=(const InventedWallet &) = delete;

    QMap<QString, QString> passwords()
    {
        const QMutexLocker lock(&wallet.mutex);
        return wallet.passwords;
    }

    void put(const QString &key, const QString &password)
    {
        const QMutexLocker lock(&wallet.mutex);
        wallet.passwords.insert(key, password);
    }

    InventedWalletObject wallet;
    QString address;
    bool works = false;

private:
    QByteArray m_before;
    QThread m_thread;
    QProcess m_bus;
};

} // namespace PlasmaVm::TestSupport
