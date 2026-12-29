// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/userunits.h"

#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace PlasmaVm::UserUnits
{

QString filePath(const QString &unit)
{
    const QString configHome = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    return QDir(configHome).filePath(u"systemd/user/"_s + unit);
}

QString quoted(const QString &program)
{
    // A path with spaces or quotes is written in double quotes with backslash escapes.
    QString text = program;
    text.replace(u'\\', u"\\\\"_s).replace(u'"', u"\\\""_s).replace(u'%', u"%%"_s).replace(u'$', u"$$"_s);
    return u'"' + text + u'"';
}

Status write(const QString &unit, const QString &content)
{
    const QString path = filePath(unit);
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder for %1.", path));
    }
    return writeFileAtomic(path, content.toUtf8());
}

Status systemctl(const QStringList &arguments)
{
    const Result<ProcessOutput> output = runProcess(Paths::systemctl(), QStringList{u"--user"_s} + arguments, 20000);
    if (!output) {
        return fail(output.error());
    }
    if (output->exitCode != 0) {
        return fail(ErrorCode::Failure, i18n("systemctl failed."), {QString::fromLocal8Bit(output->standardError).trimmed()});
    }
    return {};
}

Status remove(const QString &unit)
{
    const QString path = filePath(unit);
    if (!QFileInfo::exists(path)) {
        return {};
    }
    // This can fail when the unit was never enabled; removing the file is what counts.
    (void)systemctl({u"disable"_s, u"--now"_s, unit});
    if (!QFile::remove(path)) {
        return fail(ErrorCode::Io, i18n("Cannot remove %1.", path));
    }
    return systemctl({u"daemon-reload"_s});
}

} // namespace PlasmaVm::UserUnits
