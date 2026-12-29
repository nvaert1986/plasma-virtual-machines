// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/copytools.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

Error cancelledError()
{
    return Error{ErrorCode::Cancelled, i18n("The copy was cancelled."), {}};
}

Status copyFile(const QString &from, const QString &to, const TaskControl &control)
{
    if (!QDir().mkpath(QFileInfo(to).path())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", QFileInfo(to).path()));
    }
    QFile source(from);
    QFile target(to);
    if (!source.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", from, source.errorString()));
    }
    if (!target.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot create %1: %2", to, target.errorString()));
    }
    constexpr qint64 Part = 4LL * 1024 * 1024;
    while (!source.atEnd()) {
        if (control.isCancelled()) {
            return fail(cancelledError());
        }
        const QByteArray data = source.read(Part);
        if (data.isEmpty() || target.write(data) != data.size()) {
            return fail(ErrorCode::Io, i18n("Cannot copy %1 to %2.", from, to));
        }
    }
    if (!target.flush()) {
        return fail(ErrorCode::Io, i18n("Cannot copy %1 to %2.", from, to));
    }
    return {};
}

} // namespace PlasmaVm
