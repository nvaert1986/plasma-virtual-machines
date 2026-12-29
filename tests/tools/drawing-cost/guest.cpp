// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "itestsupport.h"
#include "config/vmstore.h"
#include <QGuiApplication>
#include <QProcess>
#include <QRegularExpression>
#include <cstdio>
using namespace PlasmaVm; using namespace PlasmaVm::ITest; using namespace Qt::StringLiterals;
int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    Environment &env = Environment::instance();
    if (!env.createVm(u"bench"_s, {u"--video"_s, u"virtio"_s})) return 1;
    Result<VmConfig> config = VmStore::load(env.folderOf(u"bench"_s));
    config->extraArgs << u"-global"_s << u"virtio-vga.xres=1920"_s << u"-global"_s << u"virtio-vga.yres=1080"_s;
    if (!VmStore::save(env.folderOf(u"bench"_s), *config)) return 2;
    if (env.tool({u"start"_s, u"bench"_s}).exitCode != 0) return 3;
    if (!env.waitForLog(u"bench"_s, QRegularExpression(u"login: "_s), 120000)) return 4;
    {
        Result<SerialSession> shell = SerialSession::open(u"bench"_s);
        if (!shell) return 5;
        (void)shell->run(u"systemctl stop getty@tty1; head -c 8294400 /dev/urandom > /tmp/a; head -c 8294400 /dev/urandom > /tmp/b; cat /sys/class/graphics/fb0/virtual_size; (while :; do cat /tmp/a > /dev/fb0; sleep 0.03; cat /tmp/b > /dev/fb0; sleep 0.03; done > /dev/null 2>&1 &) ; sleep 1"_s);
    }
    QProcess process;
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    process.start(QString::fromLocal8Bit(argv[1]), {env.runtimeDir(u"bench"_s)});
    process.waitForFinished(100000);
    env.stopAll();
    env.destroyAll();
    return 0;
}
