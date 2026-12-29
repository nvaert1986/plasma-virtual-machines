// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// A KWin without a monitor, for tests that need real input and real windows (TST-21). The desktop of the user does
// not notice. Keys and movements come from the fake input protocol of KWin, so they take the way of real ones.

#include "qwayland-fake-input.h"

#include <QFile>
#include <QFileInfo>
#include <QPointF>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QWaylandClientExtensionTemplate>

#include <csignal>
#include <linux/input-event-codes.h>
#include <sys/prctl.h>
#include <unistd.h>

namespace PlasmaVm::ITest
{

using namespace Qt::StringLiterals;

class FakeInput : public QWaylandClientExtensionTemplate<FakeInput>, public QtWayland::org_kde_kwin_fake_input
{
public:
    FakeInput()
        : QWaylandClientExtensionTemplate<FakeInput>(4)
    {
        initialize();
    }

    ~FakeInput() override
    {
        org_kde_kwin_fake_input_destroy(object());
    }
    Q_DISABLE_COPY_MOVE(FakeInput)

    void key(uint32_t code, bool down)
    {
        keyboard_key(code, down ? 1 : 0);
        settle();
    }
    void combination(const QList<uint32_t> &codes)
    {
        for (const uint32_t code : codes) {
            key(code, true);
        }
        for (auto code = codes.crbegin(); code != codes.crend(); ++code) {
            key(*code, false);
        }
    }
    void moveTo(const QPointF &position)
    {
        pointer_motion_absolute(wl_fixed_from_double(position.x()), wl_fixed_from_double(position.y()));
        settle();
    }
    void move(const QPointF &distance)
    {
        pointer_motion(wl_fixed_from_double(distance.x()), wl_fixed_from_double(distance.y()));
        settle();
    }
    void click()
    {
        button(BTN_LEFT, 1);
        settle();
        button(BTN_LEFT, 0);
        settle();
    }

private:
    static void settle()
    {
        QTest::qWait(60);
    }
};

/// The KWin of this test, with a home folder and a D-Bus bus of its own.
class Compositor
{
public:
    static Compositor &instance()
    {
        static Compositor compositor;
        return compositor;
    }

    bool start()
    {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        // Those of the desktop, and those of the sanitizer, which are for this program.
        for (const QString &name : {u"WAYLAND_DISPLAY"_s, u"DISPLAY"_s, u"QT_QPA_PLATFORM"_s, u"LSAN_OPTIONS"_s, u"ASAN_OPTIONS"_s}) {
            environment.remove(name);
        }
        for (const QString &name : {u"HOME"_s, u"XDG_CONFIG_HOME"_s, u"XDG_CACHE_HOME"_s, u"XDG_DATA_HOME"_s, u"XDG_STATE_HOME"_s}) {
            environment.insert(name, m_home.path());
        }
        environment.insert(u"KWIN_WAYLAND_NO_PERMISSION_CHECKS"_s, u"1"_s);
        environment.insert(u"QT_FORCE_STDERR_LOGGING"_s, u"1"_s);
        // Both are children of this program itself, so that nothing outlives it.
        if (m_bus.state() == QProcess::NotRunning) {
            endWithUs(m_bus);
            m_bus.setProcessEnvironment(environment);
            m_bus.setStandardErrorFile(QProcess::nullDevice());
            m_bus.start(u"dbus-daemon"_s, {u"--session"_s, u"--nofork"_s, u"--print-address"_s});
            if (!m_bus.waitForReadyRead(5000)) {
                return false;
            }
            m_address = QString::fromLocal8Bit(m_bus.readLine()).trimmed();
        }
        environment.insert(u"DBUS_SESSION_BUS_ADDRESS"_s, m_address);
        endWithUs(m_process);
        m_process.setProcessEnvironment(environment);
        m_process.setStandardOutputFile(QProcess::nullDevice());
        m_process.setStandardErrorFile(m_logFile);
        m_process.start(
            u"kwin_wayland"_s,
            {u"--virtual"_s, u"--no-lockscreen"_s, u"--no-kactivities"_s, u"--width"_s, u"1280"_s, u"--height"_s, u"800"_s, u"--socket"_s, m_socket});
        const QString path = qEnvironmentVariable("XDG_RUNTIME_DIR") + u'/' + m_socket;
        for (int i = 0; i < 100; ++i) {
            if (QFileInfo::exists(path)) {
                return true;
            }
            QThread::msleep(100);
        }
        return false;
    }
    /// The compositor only; the bus stays for the next one.
    void stop()
    {
        end(m_process);
    }
    void stopAll()
    {
        end(m_process);
        end(m_bus);
    }
    /// The address of its bus.
    [[nodiscard]] QString bus() const
    {
        return m_address;
    }
    [[nodiscard]] QString socket() const
    {
        return m_socket;
    }
    [[nodiscard]] QByteArray log() const
    {
        QFile file(m_logFile);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

private:
    static void endWithUs(QProcess &process)
    {
        process.setChildProcessModifier([] {
            ::prctl(PR_SET_PDEATHSIG, SIGTERM);
        });
    }
    static void end(QProcess &process)
    {
        process.terminate();
        if (!process.waitForFinished(5000)) {
            process.kill();
            process.waitForFinished();
        }
    }

    QTemporaryDir m_home;
    QString m_logFile = qEnvironmentVariable("PVM_TEST_KWIN_LOG", m_home.filePath(u"kwin.log"_s));
    QString m_socket = u"plasma-vm-itest-"_s + QString::number(::getpid());
    QString m_address;
    QProcess m_bus;
    QProcess m_process;
};

} // namespace PlasmaVm::ITest
