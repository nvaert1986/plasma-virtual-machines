// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "itestsupport.h"

#include "display/displayclient.h"
#include "keyboard/keycodes.h"
#include "qemu/commandline.h"
#include "qmp/qmpsession.h"

#include <QImage>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include <memory>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

const QRegularExpression LoginPrompt(u"login: "_s);

/// The application's side of one running VM: the session monitor and the screen.
struct Viewer {
    explicit Viewer(const QString &vmName, bool sharedMemory = true)
        : session(CommandLine::sessionMonitorSocket(Environment::instance().runtimeDir(vmName)))
        , client(&session, Environment::instance().runtimeDir(vmName))
    {
        QObject::connect(&client, &DisplayClient::frameReplaced, &client, [this] {
            const QSize size = client.image().size();
            if (!size.isEmpty() && (sizes.isEmpty() || sizes.constLast() != size)) {
                sizes.append(size);
            }
        });
        QObject::connect(&client, &DisplayClient::failed, &client, [this](const QString &reason) {
            failures.append(reason);
        });
        client.setSharedMemoryAllowed(sharedMemory);
        client.setListening(true);
        session.start();
    }

    QmpSession session;
    DisplayClient client;
    QList<QSize> sizes;
    QStringList failures;
};

} // namespace

/// The application's screen code against real guests (TST-12).
class DisplayITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();
    QString m_error;

    bool boot(const QString &name, const QString &video)
    {
        if (const Status created = env.createVm(name, {u"--video"_s, video}); !created) {
            m_error = created.error().fullText();
            return false;
        }
        const Outcome started = env.tool({u"start"_s, name});
        m_error = started.err;
        return started.exitCode == 0;
    }

    /// True when the picture is the same as the one QEMU itself saves.
    bool sameAsScreenshot(const QString &name, DisplayClient &client)
    {
        const QString file = env.workDir() + u"/compare.png"_s;
        QImage expected;
        QImage actual;
        // The guest may still be drawing, hence more than one attempt.
        for (int attempt = 0; attempt < 10; ++attempt) {
            QTest::qWait(500);
            if (env.tool({u"screenshot"_s, name, file}).exitCode != 0) {
                continue;
            }
            QTest::qWait(100);
            expected = QImage(file).convertToFormat(QImage::Format_RGB32);
            actual = client.image().convertToFormat(QImage::Format_RGB32);
            if (!expected.isNull() && expected == actual) {
                return true;
            }
        }
        m_error = u"screenshot %1x%2, received %3x%4"_s.arg(expected.width()).arg(expected.height()).arg(actual.width()).arg(actual.height());
        return false;
    }

    /// Input events of a guest device recorded while @p act runs: type, code, value.
    static QList<QList<int>> record(SerialSession &shell, const QString &device, const std::function<void()> &act)
    {
        (void)shell.run(u"(timeout 60 cat "_s + device + u" > /tmp/events &) && sleep 0.5"_s);
        act();
        QTest::qWait(700);
        QString text;
        (void)shell.run(u"pkill cat; od -An -v -td2 -w24 /tmp/events | awk '{print \"EV\", $9, $10, $11}'"_s, &text);
        QList<QList<int>> events;
        static const QRegularExpression line(u"EV (-?\\d+) (-?\\d+) (-?\\d+)"_s);
        for (auto matches = line.globalMatch(text); matches.hasNext();) {
            const QRegularExpressionMatch match = matches.next();
            events.append({match.captured(1).toInt(), match.captured(2).toInt(), match.captured(3).toInt()});
        }
        return events;
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
    }

    void cleanup()
    {
        env.stopAll();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // SCR-1, SCR-2: the picture is right from the firmware to the login prompt, across the
    // changes of resolution in between, and for a client that connects later.
    void picture_data()
    {
        QTest::addColumn<QString>("video");
        QTest::addColumn<bool>("sharedMemory");
        QTest::newRow("vga, shared memory") << u"vga"_s << true;
        QTest::newRow("virtio, messages") << u"virtio"_s << false;
    }

    void picture()
    {
        QFETCH(QString, video);
        QFETCH(bool, sharedMemory);
        const QString name = u"pic-"_s + video;
        QVERIFY2(boot(name, video), qPrintable(m_error));
        Viewer first(name, sharedMemory);
        QTRY_VERIFY_WITH_TIMEOUT(!first.client.image().isNull(), 20000);
        QCOMPARE(first.client.usesSharedMemory(), sharedMemory);
        // The event loop must run while waiting, unlike in waitForLog().
        QTRY_VERIFY_WITH_TIMEOUT(env.waitForLog(name, LoginPrompt, 1), env.bootTimeoutMs());
        QVERIFY2(first.sizes.size() >= 2, "the resolution never changed");
        QVERIFY2(first.failures.isEmpty(), qPrintable(first.failures.join(u'\n')));

        // A blinking text cursor would make two pictures differ.
        Result<SerialSession> shell = SerialSession::open(name);
        QVERIFY(shell.has_value());
        QCOMPARE(shell->run(u"echo 0 > /sys/class/graphics/fbcon/cursor_blink; printf 'screen test\\033[?25l' > /dev/tty1"_s).value_or(-1), 0);
        QVERIFY2(sameAsScreenshot(name, first.client), qPrintable(m_error));

        // Not listening costs nothing and brings the picture back afterwards.
        first.client.setListening(false);
        QVERIFY(first.client.image().isNull());
        QCOMPARE(shell->run(u"printf 'changed meanwhile' > /dev/tty1"_s).value_or(-1), 0);
        first.client.setListening(true);
        QTRY_VERIFY(!first.client.image().isNull());
        QVERIFY2(sameAsScreenshot(name, first.client), qPrintable(m_error));
    }

    // SCR-4, SCR-5, SCR-7: every key arrives as the key it is, and the pointer where it was put.
    void input()
    {
        QVERIFY2(boot(u"input"_s, u"vga"_s), qPrintable(m_error));
        QVERIFY(env.waitForLog(u"input"_s, LoginPrompt, env.bootTimeoutMs()));
        Viewer viewer(u"input"_s);
        QTRY_VERIFY(viewer.client.isConnected());
        QTRY_VERIFY(!viewer.client.image().isNull());
        QTRY_VERIFY(viewer.client.isPointerAbsolute());
        Result<SerialSession> shell = SerialSession::open(u"input"_s);
        QVERIFY(shell.has_value());
        // Nothing the keys mean to the login prompt or to systemd may disturb the test.
        QCOMPARE(shell->run(u"systemctl mask --now getty@tty1.service ctrl-alt-del.target > /dev/null 2>&1; echo 0 > /proc/sys/kernel/sysrq"_s).value_or(-1),
                 0);

        // QEMU knows the Korean keys Hangul and Hanja, but its PS/2 keyboard has no scan code
        // for them (qemu_input_map_qcode_to_atset2), so no guest can receive them this way.
        const QList<uint> droppedByQemu{122, 123};
        QList<uint> codes = KeyCodes::supported();
        const QList<QList<int>> keyEvents = record(*shell, u"/dev/input/by-path/platform-i8042-serio-0-event-kbd"_s, [&] {
            for (const uint code : codes) {
                viewer.client.pressKey(code);
                QTest::qWait(10);
                viewer.client.releaseKey(code);
                QTest::qWait(10);
            }
        });
        QList<uint> pressed;
        for (const QList<int> &event : keyEvents) {
            if (event.at(0) == 1 && event.at(2) == 1) {
                pressed.append(static_cast<uint>(event.at(1)));
            }
        }
        for (const uint code : droppedByQemu) {
            QVERIFY(codes.removeOne(code));
            QVERIFY2(!pressed.contains(code), "QEMU sends the Korean keys now: remove the exception");
        }
        QStringList wrong;
        for (const uint code : codes) {
            if (!pressed.contains(code)) {
                wrong.append(QString::number(code));
            }
        }
        QVERIFY2(wrong.isEmpty(), qPrintable(u"not received as themselves: "_s + wrong.join(u' ')));
        QCOMPARE(pressed, codes);

        // Keys held when the screen loses the focus are released.
        const QList<QList<int>> held = record(*shell, u"/dev/input/by-path/platform-i8042-serio-0-event-kbd"_s, [&] {
            viewer.client.pressKey(42);
            viewer.client.pressKey(30);
            viewer.client.releaseAll();
        });
        QVERIFY(held.contains(QList<int>{1, 42, 0}));
        QVERIFY(held.contains(QList<int>{1, 30, 0}));

        const QSize screen = viewer.client.image().size();
        const QList<QList<int>> mouse = record(*shell, u"/dev/input/by-id/*Tablet*event-mouse"_s, [&] {
            viewer.client.movePointer(QPoint(screen.width() / 4, screen.height() / 2));
            viewer.client.pressButton(MouseButton::Left);
            viewer.client.releaseButton(MouseButton::Left);
            viewer.client.pressButton(MouseButton::Right);
            viewer.client.releaseButton(MouseButton::Right);
            viewer.client.pressButton(MouseButton::WheelUp);
            viewer.client.releaseButton(MouseButton::WheelUp);
        });
        const auto absolute = [&mouse](int axis) {
            for (const QList<int> &event : mouse) {
                if (event.at(0) == 3 && event.at(1) == axis) {
                    return event.at(2);
                }
            }
            return -1;
        };
        QVERIFY2(qAbs(absolute(0) - 32767 / 4) < 100, qPrintable(QString::number(absolute(0))));
        QVERIFY2(qAbs(absolute(1) - 32767 / 2) < 100, qPrintable(QString::number(absolute(1))));
        QVERIFY(mouse.contains(QList<int>{1, 272, 1}));
        QVERIFY(mouse.contains(QList<int>{1, 272, 0}));
        QVERIFY(mouse.contains(QList<int>{1, 273, 1}));
        QVERIFY(mouse.contains(QList<int>{2, 8, 1}));
    }

    // WIN-5: an application that comes back finds the screen again; a guest that ends is noticed.
    void reconnects()
    {
        QVERIFY2(boot(u"again"_s, u"vga"_s), qPrintable(m_error));
        // Many times in a row, because the D-Bus handshake runs at its own pace: a request that
        // is sent before it ended loses its file descriptor.
        for (int round = 0; round < 40; ++round) {
            Viewer viewer(u"again"_s);
            QTRY_VERIFY2_WITH_TIMEOUT(!viewer.client.image().isNull(), qPrintable(u"round %1: %2"_s.arg(round).arg(viewer.failures.join(u' '))), 5000);
            QVERIFY2(viewer.failures.isEmpty(), qPrintable(viewer.failures.join(u'\n')));
        }
        Viewer viewer(u"again"_s);
        QTRY_VERIFY(!viewer.client.image().isNull());
        QCOMPARE(env.tool({u"stop"_s, u"again"_s, u"--force"_s}).exitCode, 0);
        QTRY_VERIFY(!viewer.client.isConnected());
        QVERIFY(viewer.client.image().isNull());
    }

    // SCR-24, SCR-25: other screens are plugged in and out while the guest runs, and the mouse points at
    // the right place on each.
    void severalScreens()
    {
        QVERIFY2(env.createVm(u"heads"_s, {u"--video"_s, u"virtio"_s}).has_value(), "create");
        QCOMPARE(env.tool({u"set"_s, u"heads"_s, u"screens"_s, u"3"_s}).exitCode, 0);
        const Outcome started = env.tool({u"start"_s, u"heads"_s});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(env.waitForLog(u"heads"_s, LoginPrompt, env.bootTimeoutMs()));
        const QString runtimeDir = env.runtimeDir(u"heads"_s);
        QmpSession session(CommandLine::sessionMonitorSocket(runtimeDir));
        session.start();
        QStringList failures;
        QList<std::shared_ptr<DisplayClient>> screens;
        // The other ones come first on purpose: they bring the connection with them.
        for (const int console : {2, 1, 0}) {
            screens.prepend(DisplayClient::shared(&session, runtimeDir, console));
            connect(screens.constFirst().get(), &DisplayClient::failed, this, [&failures](const QString &reason) {
                failures.append(reason);
            });
            screens.constFirst()->setListening(true);
        }
        QCOMPARE(DisplayClient::shared(&session, runtimeDir, 1), screens.at(1));
        // All of them: QEMU waits for an answer of a new listener, and the shell below blocks this thread.
        for (const auto &screen : std::as_const(screens)) {
            QTRY_VERIFY(!screen->image().isNull());
        }
        QTRY_VERIFY(screens.at(0)->isPointerAbsolute());
        Result<SerialSession> shell = SerialSession::open(u"heads"_s);
        QVERIFY(shell.has_value());
        const auto outputs = [&shell] {
            QString text;
            (void)shell->run(u"for s in /sys/class/drm/card*-Virtual-*; do echo OUT-$(cat $s/status)-$(head -n 1 $s/modes); done"_s, &text);
            QStringList found;
            static const QRegularExpression line(u"OUT-(connected|disconnected)-([0-9x]*)"_s);
            for (const QRegularExpressionMatch &match : line.globalMatch(text)) {
                found.append(match.captured(1) + match.captured(2));
            }
            return found.join(u' ');
        };
        QCOMPARE(outputs(), u"connected1280x800 disconnected disconnected"_s);
        screens.at(1)->plugIn({1024, 768});
        QVERIFY2(QTest::qWaitFor(
                     [&screens] {
                         return screens.at(1)->image().size() == QSize(1024, 768);
                     },
                     10000),
                 qPrintable(u"%1x%2, connected %3, shared %4, in the guest: %5; %6"_s.arg(screens.at(1)->image().width())
                                .arg(screens.at(1)->image().height())
                                .arg(screens.at(1)->isConnected())
                                .arg(screens.at(1)->usesSharedMemory())
                                .arg(outputs(), failures.join(u'|'))));
        QCOMPARE(outputs(), u"connected1280x800 connected1024x768 disconnected"_s);
        QCOMPARE(screens.at(0)->image().size(), QSize(1280, 800));

        // The tablet covers both screens, the second one to the right of the first.
        const auto positions = [&shell](const std::function<void()> &act) {
            QList<int> horizontal;
            const QList<QList<int>> events = record(*shell, u"$(ls /dev/input/by-id/*Tablet*event-mouse | head -n 1)"_s, act);
            for (const QList<int> &event : events) {
                if (event.at(0) == 3 && event.at(1) == 0) {
                    horizontal.append(event.at(2));
                } else if (event.at(0) == 1 && event.at(2) == 1) {
                    horizontal.append(-event.at(1));
                }
            }
            return horizontal;
        };
        constexpr int LeftButton = 272;
        const auto near = [](int actual, int expected) {
            return std::abs(actual - expected) < 20;
        };
        QList<int> seen = positions([&screens] {
            for (const auto &[screen, position] : {std::pair{0, 639}, {0, 1279}, {1, 0}, {1, 512}, {1, 1023}, {0, 0}}) {
                screens.at(screen)->movePointer({position, 100});
                QTest::qWait(60);
            }
            screens.at(1)->movePointer({512, 100});
            screens.at(1)->pressButton(MouseButton::Left);
            screens.at(1)->releaseButton(MouseButton::Left);
        });
        QString text;
        for (const int value : std::as_const(seen)) {
            text += QString::number(value) + u' ';
        }
        const auto expected = [](int position) {
            return position * 0x7fff / (1280 + 1024 - 1);
        };
        QVERIFY2(seen.size() == 8 && near(seen.at(0), expected(639)) && near(seen.at(1), expected(1279)) && near(seen.at(2), expected(1280))
                     && near(seen.at(3), expected(1792)) && near(seen.at(4), 0x7fff) && near(seen.at(5), 0) && near(seen.at(6), expected(1792))
                     && seen.at(7) == -LeftButton,
                 qPrintable(text));

        screens.at(1)->unplug();
        QTRY_COMPARE_WITH_TIMEOUT(outputs(), u"connected1280x800 disconnected disconnected"_s, 10000);
        seen = positions([&screens] {
            screens.at(0)->movePointer({640, 100});
            QTest::qWait(60);
        });
        QVERIFY(!seen.isEmpty() && near(seen.constLast(), 0x7fff / 2));
        QVERIFY2(failures.isEmpty(), qPrintable(failures.join(u'\n')));
    }
};

QTEST_GUILESS_MAIN(DisplayITest)

#include "displayitest.moc"
