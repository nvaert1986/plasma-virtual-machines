// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// The icon on a bus with an invented system tray (TRAY-2, TRAY-3): whether it is noticed that the tray comes
// and goes, and whether the icon can be taken away again. Never on the bus of the desktop (TST-40).

#include "trayicon.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QMenu>
#include <QPointer>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include <atomic>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;

/// Answers as the service of Plasma that brings icons and trays together.
class InventedTray : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierWatcher")
    Q_PROPERTY(bool IsStatusNotifierHostRegistered READ hasHost)
    Q_PROPERTY(int ProtocolVersion READ protocolVersion)

public:
    std::atomic<bool> host = false;
    std::atomic<int> items = 0;

    [[nodiscard]] bool hasHost() const
    {
        return host;
    }
    [[nodiscard]] int protocolVersion() const
    {
        return 0;
    }

public Q_SLOTS:
    void RegisterStatusNotifierItem(const QString &)
    {
        ++items;
    }
};

class TrayTest : public QObject
{
    Q_OBJECT

    static constexpr auto Service = "org.kde.StatusNotifierWatcher"_L1;
    static constexpr auto Path = "/StatusNotifierWatcher"_L1;
    static constexpr auto Name = "invented-tray"_L1;

    QThread m_thread;
    InventedTray m_tray;

    void change(bool host)
    {
        m_tray.host = host;
        const QString signal = host ? u"StatusNotifierHostRegistered"_s : u"StatusNotifierHostUnregistered"_s;
        QVERIFY(QDBusConnection(Name).send(QDBusMessage::createSignal(Path, Service, signal)));
    }

private Q_SLOTS:
    void initTestCase()
    {
        if (qEnvironmentVariable("PVM_PRIVATE_BUS") != u"1"_s) {
            QSKIP("needs a bus of its own: run it with ctest");
        }
        // Calls that wait for their answer block this thread.
        m_tray.moveToThread(&m_thread);
        m_thread.start();
        QDBusConnection bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, Name);
        QVERIFY(bus.registerObject(Path, &m_tray, QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllProperties));
        QVERIFY(bus.registerService(Service));
    }

    void cleanupTestCase()
    {
        QDBusConnection::disconnectFromBus(Name);
        m_thread.quit();
        m_thread.wait();
    }

    // The application can be there before the panel, and the panel can go away while the service stays.
    void followsTheTray()
    {
        TrayIcon icon;
        QSignalSpy changes(&icon, &TrayIcon::availableChanged);
        icon.attach();
        QTRY_VERIFY(m_tray.items > 0);
        QTest::qWait(300);
        QVERIFY(!icon.isAvailable());

        change(true);
        QTRY_VERIFY(icon.isAvailable());

        // A panel that starts again is not worth a window.
        change(false);
        QTest::qWait(500);
        change(true);
        QTest::qWait(500);
        QVERIFY(icon.isAvailable());
        QCOMPARE(changes.size(), 1);

        change(false);
        QTRY_VERIFY_WITH_TIMEOUT(!icon.isAvailable(), 20000);
    }

    // The menu belongs to the icon after attach(), and is deleted once.
    void goesAway()
    {
        m_tray.host = true;
        QPointer<QMenu> menu;
        {
            TrayIcon icon;
            menu = icon.menu();
            icon.attach();
            QTRY_VERIFY(icon.isAvailable());
        }
        QVERIFY(menu.isNull());
    }
};

QTEST_MAIN(TrayTest)
#include "traytest.moc"
