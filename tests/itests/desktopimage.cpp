// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Makes the guest image with a small desktop, for the tests of the clipboard and of the guest that
// follows the window. It starts from the first image of images.txt and takes the packages from
// the archive of Debian. Run it through make-desktop-image.sh.

#include "itestsupport.h"
#include "util/process.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTextStream>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

namespace
{

struct GuestFile {
    QString source;
    QString target;
    QString mode;
};

Status prepare(SerialSession &shell, const QString &sources)
{
    const QList<GuestFile> files{
        {u"desktop@.service"_s, u"/etc/systemd/system/desktop@.service"_s, u"644"_s},
        {u"desktop-x11"_s, u"/usr/local/bin/desktop-x11"_s, u"755"_s},
        {u"desktop-wayland"_s, u"/usr/local/bin/desktop-wayland"_s, u"755"_s},
        {u"desktop-session"_s, u"/usr/local/bin/desktop-session"_s, u"755"_s},
        {u"setup.sh"_s, u"/root/setup.sh"_s, u"755"_s},
    };
    for (const GuestFile &file : files) {
        QFile source(sources + u'/' + file.source);
        if (!source.open(QIODevice::ReadOnly)) {
            return fail(ErrorCode::Io, u"cannot read %1"_s.arg(source.fileName()));
        }
        const QString text = QString::fromLatin1(source.readAll().toBase64());
        const Result<int> written = shell.run(u"echo %1 | base64 -d > %2 && chmod %3 %2"_s.arg(text, file.target, file.mode));
        if (!written || *written != 0) {
            return fail(ErrorCode::Failure, u"cannot write %1 in the guest"_s.arg(file.target));
        }
    }
    QString output;
    const Result<int> done = shell.run(u"/root/setup.sh > /root/setup.log 2>&1; r=$?; tail -n 15 /root/setup.log; (exit $r)"_s, &output, 1200000);
    if (!done) {
        return fail(done.error());
    }
    if (*done != 0) {
        return fail(ErrorCode::Failure, u"the setup in the guest failed"_s, {output});
    }
    return {};
}

Status make(const QString &sources, const QString &target)
{
    Environment &env = Environment::instance();
    const QString name = u"desktop-image"_s;
    if (const Status created = env.createVm(name); !created) {
        return created;
    }
    for (const QStringList &step : {QStringList{u"disk"_s, u"grow"_s, name, u"disk0"_s, u"8G"_s}, QStringList{u"start"_s, name}}) {
        if (const Outcome outcome = env.tool(step); outcome.exitCode != 0) {
            return fail(ErrorCode::Failure, step.join(u' '), {outcome.err});
        }
    }
    if (!env.waitForLog(name, QRegularExpression(u"login: "_s), env.bootTimeoutMs())) {
        return fail(ErrorCode::Timeout, u"the guest did not start"_s);
    }
    Result<SerialSession> shell = SerialSession::open(name);
    if (!shell) {
        return fail(shell.error());
    }
    if (const Status prepared = prepare(*shell, sources); !prepared) {
        return prepared;
    }
    shell->close();
    if (const Outcome stopped = env.tool({u"stop"_s, name}); stopped.exitCode != 0) {
        return fail(ErrorCode::Failure, u"the guest did not shut down"_s, {stopped.err});
    }
    const QString partial = target + u".part"_s;
    const Result<ProcessOutput> converted =
        runProcess(u"qemu-img"_s, {u"convert"_s, u"-c"_s, u"-O"_s, u"qcow2"_s, env.overlayOf(name), partial}, 900000);
    if (!converted || converted->exitCode != 0) {
        QFile::remove(partial);
        return fail(ErrorCode::Failure, u"qemu-img convert failed"_s);
    }
    QFile::setPermissions(partial, QFileDevice::ReadOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther);
    if (!QFile::rename(partial, target)) {
        return fail(ErrorCode::Io, u"cannot rename the new image"_s);
    }
    return {};
}

} // namespace

int main(int argc, char **argv)
{
    const QCoreApplication application(argc, argv);
    QTextStream err(stderr);
    const QStringList arguments = QCoreApplication::arguments();
    if (arguments.size() != 3) {
        err << "usage: itest-desktop-image <folder with the guest files> <new image>\n";
        return 2;
    }
    if (const QString reason = Environment::instance().unavailableReason(); !reason.isEmpty()) {
        err << reason << '\n';
        return 1;
    }
    if (QFileInfo::exists(arguments.at(2))) {
        err << arguments.at(2) << " exists already\n";
        return 1;
    }
    const Status made = make(arguments.at(1), arguments.at(2));
    if (!made) {
        err << made.error().fullText() << '\n';
    }
    Environment::instance().destroyAll();
    return made ? 0 : 1;
}
