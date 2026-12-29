// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/displayclient.h"
#include "qemu/commandline.h"
#include "qmp/qmpsession.h"
#include "screenwidget.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QTest>
#include <cstdio>
#include <sys/resource.h>
using namespace PlasmaVm;
static double cpu() { rusage u{}; getrusage(RUSAGE_SELF, &u); return (u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1000.0 + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1000.0; }
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    const QString dir = QString::fromLocal8Bit(argv[1]);
    QmpSession session(CommandLine::sessionMonitorSocket(dir));
    DisplayClient client(&session, dir);
    QWidget window;
    window.resize(2560, 1440);
    ScreenWidget screen(&window);
    screen.resize(window.size());
#ifdef NEWER
    screen.setScaling(static_cast<Scaling>(atoi(argv[2])));
#endif
    screen.setClient(&client);
    client.setListening(true);
    window.showFullScreen();
    int frames = 0;
    QObject::connect(&client, &DisplayClient::frameUpdated, &client, [&] { ++frames; });
    session.start();
    (void)QTest::qWaitFor([&] { return client.image().width() == 1920; }, 10000);
    QTest::qWait(1000);
    frames = 0;
    const double before = cpu();
    QTest::qWait(5000);
    const double used = cpu() - before;
    std::printf("%s picture %dx%d widget %dx%d updates %d cpu %.0f ms, %.2f ms each\n", argv[3], client.image().width(), client.image().height(), screen.width(), screen.height(), frames, used, used / std::max(1, frames));
}
