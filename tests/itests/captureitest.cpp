// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Full screen, keyboard and mouse on a real Wayland compositor (TST-21).
//
// The test starts a KWin of its own, without a monitor and with its own D-Bus bus and settings, and
// opens the window of the application there. The desktop of the user does not notice. Keys and
// movements come from the fake input protocol of KWin, so they take the way of real ones.

#include "itestsupport.h"

#include "config/vmstore.h"
#include "inputcapture.h"
#include "lifecycle/vmmonitor.h"
#include "mainwindow.h"
#include "privatedesktop.h"
#include "screentab.h"
#include "screenwindow.h"

#include <KActionCollection>

#include <QApplication>
#include <QFileInfo>
#include <QKeyEvent>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTest>

#include <linux/input-event-codes.h>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

const QRegularExpression LoginPrompt(u"login: "_s);

/// Remembers the keys that reach a widget.
class KeyRecorder : public QObject
{
public:
    explicit KeyRecorder(QWidget *widget)
    {
        widget->installEventFilter(this);
    }
    QList<quint32> keys;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::KeyPress) {
            // The Linux key code plus 8.
            keys.append(dynamic_cast<const QKeyEvent *>(event)->nativeScanCode() - 8);
        }
        return QObject::eventFilter(watched, event);
    }
};

struct Application {
    Application()
        : window(&monitor)
    {
        monitor.start();
        window.show();
    }
    VmMonitor monitor;
    MainWindow window;
};

} // namespace

class CaptureITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
        QCOMPARE(QGuiApplication::platformName(), u"wayland"_s);
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // SCR-11, SCR-18 to SCR-21.
    void keyboardAndMouse()
    {
        FakeInput input;
        QTRY_VERIFY(input.isActive());
        input.authenticate(u"test"_s, u"test"_s);
        QVERIFY(InputCapture::canCaptureKeyboard());
        QVERIFY(InputCapture::canCaptureMouse());

        const Status made = env.createVm(u"capture"_s, {});
        QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error().fullText()));
        const QString folder = env.folderOf(u"capture"_s);
        Result<VmConfig> config = VmStore::load(folder);
        QVERIFY(config.has_value());
        config->input.tablet = false;
        QVERIFY(VmStore::save(folder, *config).has_value());

        Application app;
        QTRY_VERIFY(app.window.selectedFolder().endsWith(u"/capture"_s));
        auto *tab = app.window.findChild<ScreenTab *>();
        app.window.findChild<QTabWidget *>()->setCurrentWidget(tab);
        const auto action = [&app](const QString &name) {
            return app.window.actionCollection()->action(name);
        };
        action(u"vm_start"_s)->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(env.waitForLog(u"capture"_s, LoginPrompt, 1), env.bootTimeoutMs());
        QTRY_VERIFY(!tab->picture().isNull());

        // In the main window the desktop keeps Alt+Tab, unless the user wants it otherwise.
        QWidget *screen = tab->screenWidget();
        QTRY_VERIFY(app.window.isActiveWindow());
        tab->focusScreen();
        {
            KeyRecorder recorder(screen);
            input.combination({KEY_LEFTALT, KEY_TAB});
            QTRY_VERIFY(recorder.keys.contains(KEY_LEFTALT));
            QVERIFY(!recorder.keys.contains(KEY_TAB));
            QTRY_VERIFY(app.window.isActiveWindow());
            tab->focusScreen();
            action(u"screen_shortcuts"_s)->trigger();
            QTest::qWait(300);
            recorder.keys.clear();
            input.combination({KEY_LEFTALT, KEY_TAB});
            QTRY_VERIFY(recorder.keys.contains(KEY_TAB));
            action(u"screen_shortcuts"_s)->trigger();
            QTest::qWait(300);
            recorder.keys.clear();
            input.combination({KEY_LEFTALT, KEY_TAB});
            QTRY_VERIFY(recorder.keys.contains(KEY_LEFTALT));
            QVERIFY(!recorder.keys.contains(KEY_TAB));
        }

        // Full screen by the keys, with all shortcuts.
        tab->focusScreen();
        QTRY_VERIFY(screen->hasFocus());
        input.combination({KEY_LEFTCTRL, KEY_LEFTALT, KEY_F});
        QPointer<ScreenWindow> window;
        QTRY_VERIFY([&window] {
            const QList<QWidget *> widgets = QApplication::topLevelWidgets();
            for (QWidget *widget : widgets) {
                if (auto *found = qobject_cast<ScreenWindow *>(widget)) {
                    window = found;
                }
            }
            return !window.isNull();
        }());
        QTRY_VERIFY(window->isFullScreen() && window->isActiveWindow());
        QTRY_COMPARE(window->size(), window->screen()->size());
        QTRY_VERIFY(!window->tab()->picture().isNull());
        window->tab()->focusScreen();
        screen = window->tab()->screenWidget();
        QTRY_VERIFY(screen->hasFocus());
        QTest::qWait(300);
        {
            KeyRecorder recorder(screen);
            input.combination({KEY_LEFTALT, KEY_TAB});
            input.combination({KEY_LEFTMETA});
            QTRY_VERIFY(recorder.keys.contains(KEY_TAB) && recorder.keys.contains(KEY_LEFTMETA));
            QVERIFY(window->isActiveWindow());
        }

        // The mouse: the first click captures it, then the movements arrive in the guest.
        Result<SerialSession> shell = SerialSession::open(u"capture"_s);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        // Linux finds the mouse of VMware that QEMU has as well, which is absolute like a tablet. Old
        // systems do not.
        QCOMPARE(shell->run(u"modprobe -r psmouse && modprobe psmouse proto=imps && sleep 2"_s).value_or(-1), 0);
        const QPointF middle = QRectF(window->rect()).center();
        input.moveTo(middle);
        QVERIFY(!window->tab()->isCaptured());
        input.click();
        QTRY_VERIFY(window->tab()->isCaptured());
        QCOMPARE(shell->run(u"(timeout 6 cat /dev/input/mice > /tmp/mouse; true) & sleep 1"_s).value_or(-1), 0);
        // Much further than the monitor is wide.
        for (int i = 0; i < 40; ++i) {
            input.move({50, -10});
        }
        input.click();
        QCOMPARE(shell->run(u"sleep 5; true"_s).value_or(-1), 0);
        QString text;
        QCOMPARE(shell->run(u"od -An -v -w3 -tx1 /tmp/mouse"_s, &text).value_or(-1), 0);
        int right = 0;
        int up = 0;
        bool pressed = false;
        static const QRegularExpression packet(u"^ ([0-9a-f]{2}) ([0-9a-f]{2}) ([0-9a-f]{2})\\s*$"_s, QRegularExpression::MultilineOption);
        for (const QRegularExpressionMatch &match : packet.globalMatch(text)) {
            right += static_cast<qint8>(match.captured(2).toInt(nullptr, 16));
            up += static_cast<qint8>(match.captured(3).toInt(nullptr, 16));
            pressed = pressed || match.captured(1).toInt(nullptr, 16) % 2 == 1;
        }
        QVERIFY2(right > 1500 && right <= 2000 && up > 300 && up <= 400 && pressed,
                 qPrintable(u"%1 %2 %3 "_s.arg(right).arg(up).arg(pressed) + text.left(300)));

        // Ctrl+Alt+G gives it back; the pointer is where it was.
        input.combination({KEY_LEFTCTRL, KEY_LEFTALT, KEY_G});
        QTRY_VERIFY(!window->tab()->isCaptured());
        window->tab()->focusScreen();
        input.combination({KEY_LEFTCTRL, KEY_LEFTALT, KEY_F});
        QTRY_VERIFY(window.isNull());
        QTRY_VERIFY(!tab->picture().isNull());

        // A window that loses the focus lets go of the mouse as well.
        QTRY_VERIFY(app.window.isActiveWindow());
        screen = tab->screenWidget();
        input.moveTo(screen->mapTo(&app.window, screen->rect().center()) + app.window.frameGeometry().topLeft());
        input.click();
        QTRY_VERIFY(tab->isCaptured());
        QVERIFY(app.window.windowTitle().contains(u"Ctrl+Alt+G"_s));
        QWidget other;
        other.show();
        other.activateWindow();
        QTRY_VERIFY_WITH_TIMEOUT(!tab->isCaptured(), 10000);
        other.hide();

        // KWin ends while it holds the mouse and the keyboard for us. Plasma starts it again, and the
        // application lives on.
        action(u"screen_shortcuts"_s)->trigger();
        app.window.activateWindow();
        QTRY_VERIFY(app.window.isActiveWindow());
        input.moveTo(screen->mapTo(&app.window, screen->rect().center()) + app.window.frameGeometry().topLeft());
        input.click();
        QTRY_VERIFY(tab->isCaptured());
        Compositor::instance().stop();
        QVERIFY(Compositor::instance().start());
        QTRY_VERIFY_WITH_TIMEOUT(!tab->isCaptured(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(input.isActive() && InputCapture::canCaptureMouse() && app.window.isActiveWindow(), 10000);
        input.authenticate(u"test"_s, u"test"_s);
        input.moveTo(screen->mapTo(&app.window, screen->rect().center()) + app.window.frameGeometry().topLeft());
        input.click();
        QTRY_VERIFY(tab->isCaptured());
        input.combination({KEY_LEFTCTRL, KEY_LEFTALT, KEY_G});
        QTRY_VERIFY(!tab->isCaptured());
    }
};

int main(int argc, char **argv)
{
    // Message boxes play a sound; nobody wants to hear the tests.
    qputenv("CANBERRA_DRIVER", "null");
    qputenv("PULSE_SERVER", "unix:/nonexistent");
    qputenv("PIPEWIRE_REMOTE", "nonexistent");
    // Must happen before Qt looks at the environment.
    const QProcessEnvironment environment = Environment::instance().toolEnvironment();
    const QStringList names = environment.keys();
    for (const QString &name : names) {
        qputenv(name.toLocal8Bit().constData(), environment.value(name).toLocal8Bit());
    }
    Compositor &compositor = Compositor::instance();
    const bool started = compositor.start();
    int result = 1;
    if (started) {
        qputenv("WAYLAND_DISPLAY", compositor.socket().toLocal8Bit());
        // As Plasma sets it for all its applications.
        qputenv("QT_WAYLAND_RECONNECT", "1");
        qputenv("QT_QPA_PLATFORM", "wayland");
        qputenv("QT_QPA_PLATFORMTHEME", "");
        qputenv("LANGUAGE", "en");
        qputenv("OSINFO_SYSTEM_DIR", PVM_TEST_OSINFO_DIR);
        const QApplication application(argc, argv);
        CaptureITest test;
        result = QTest::qExec(&test, argc, argv);
    } else {
        qWarning().noquote() << "The compositor did not start:" << compositor.log();
    }
    compositor.stopAll();
    return result;
}

#include "captureitest.moc"
