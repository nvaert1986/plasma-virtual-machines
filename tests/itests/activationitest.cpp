// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// The window of the application comes to the front when Dolphin asks for it (WIN-26), on a KWin of its own. This
// program takes the place of Dolphin (TST-44). No virtual machine runs.

#include "privatedesktop.h"
#include "vmquery.h"

#include <QApplication>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

class ActivationITest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QCOMPARE(QGuiApplication::platformName(), u"wayland"_s);
    }

    void comesToTheFront()
    {
        FakeInput input;
        QTRY_VERIFY(input.isActive());
        input.authenticate(u"test"_s, u"test"_s);

        QPushButton button(u"Show"_s);
        connect(&button, &QPushButton::clicked, &button, [&button] {
            Query::openApplication(&button, {u"--show"_s, u"--vm"_s, QUuid::createUuid().toString(QUuid::WithoutBraces)});
        });
        button.resize(300, 200);
        button.show();
        QTRY_VERIFY_WITH_TIMEOUT(button.isActiveWindow(), 10000);

        // It starts.
        input.combination({KEY_SPACE});
        QTRY_VERIFY_WITH_TIMEOUT(!button.isActiveWindow(), 30000);
        QTest::qWait(1000);
        QVERIFY(!button.isActiveWindow());

        // It runs already, behind this window. Its message that there is no such VM belongs to its window.
        input.combination({KEY_ESC});
        QTest::qWait(500);
        input.combination({KEY_LEFTALT, KEY_TAB});
        QTRY_VERIFY_WITH_TIMEOUT(button.isActiveWindow(), 10000);
        QTest::qWait(500);
        input.combination({KEY_SPACE});
        QTRY_VERIFY_WITH_TIMEOUT(!button.isActiveWindow(), 10000);
        QTest::qWait(1000);
        QVERIFY(!button.isActiveWindow());
        input.combination({KEY_ESC});
        QTest::qWait(300);
        // Ends the application, which has the keyboard now.
        input.combination({KEY_LEFTCTRL, KEY_Q});
        QTRY_VERIFY_WITH_TIMEOUT(button.isActiveWindow(), 10000);
    }
};

int main(int argc, char **argv)
{
    const QTemporaryDir home;
    const QByteArray path = home.path().toLocal8Bit();
    for (const char *name : {"HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME", "PLASMA_VM_HOST_ROOT"}) {
        qputenv(name, path);
    }
    qputenv("CANBERRA_DRIVER", "null");
    qputenv("PULSE_SERVER", "unix:/nonexistent");
    qputenv("PIPEWIRE_REMOTE", "nonexistent");
    qputenv("PLASMA_VM_NO_KVM_PROBE", "1");
    qputenv("PLASMA_VM_WALLET_BUS", "unix:path=/nonexistent");
    qputenv("PLASMA_VM_UNIT_PREFIX", "plasma-vm-activationitest-");
    qputenv("PLASMA_VM_APPLICATION", PVM_APPLICATION_BINARY);
    qputenv("PLASMA_VM_LAUNCHER", PVM_LAUNCHER_BINARY);
    qputenv("PLASMA_VM_CLI", PVM_CLI_BINARY);
    Compositor &compositor = Compositor::instance();
    int result = 1;
    if (compositor.start()) {
        qputenv("DBUS_SESSION_BUS_ADDRESS", compositor.bus().toLocal8Bit());
        qputenv("WAYLAND_DISPLAY", compositor.socket().toLocal8Bit());
        qputenv("QT_QPA_PLATFORM", "wayland");
        qputenv("QT_QPA_PLATFORMTHEME", "");
        qputenv("LANGUAGE", "en");
        qputenv("OSINFO_SYSTEM_DIR", PVM_TEST_OSINFO_DIR);
        const QApplication application(argc, argv);
        ActivationITest test;
        result = QTest::qExec(&test, argc, argv);
    } else {
        qWarning().noquote() << "The compositor did not start:" << compositor.log();
    }
    compositor.stopAll();
    return result;
}

#include "activationitest.moc"
