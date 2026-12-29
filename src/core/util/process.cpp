// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "util/process.h"

#include <KLocalizedString>

#include <QProcess>
#include <QRegularExpression>

#include <fcntl.h>
#include <limits>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

void passDescriptors(QProcess &process, const QList<int> &descriptors)
{
    if (descriptors.isEmpty()) {
        return;
    }
    // Runs between fork and exec, where only a plain system call is allowed.
    process.setChildProcessModifier([descriptors] {
        for (const int descriptor : descriptors) {
            (void)::fcntl(descriptor, F_SETFD, 0);
        }
    });
}

Result<ProcessOutput> runProcess(const QString &program, const QStringList &arguments, int timeoutMs, qint64 maxOutputBytes, const QList<int> &descriptors)
{
    QProcess process;
    passDescriptors(process, descriptors);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(u"LC_ALL"_s, u"C"_s);
    process.setProcessEnvironment(environment);
    process.setProgram(program);
    process.setArguments(arguments);
    process.setStandardInputFile(QProcess::nullDevice());
    process.start();
    if (!process.waitForStarted(timeoutMs)) {
        return fail(ErrorCode::Io, i18n("Cannot run %1: %2", program, process.errorString()));
    }
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(2000);
        return fail(ErrorCode::Timeout, i18n("%1 did not finish within %2 seconds.", program, timeoutMs / 1000));
    }
    if (process.exitStatus() != QProcess::NormalExit) {
        return fail(ErrorCode::Failure, i18n("%1 ended abnormally.", program));
    }
    ProcessOutput output;
    output.exitCode = process.exitCode();
    output.standardOutput = process.readAllStandardOutput().left(maxOutputBytes);
    output.standardError = process.readAllStandardError().left(maxOutputBytes);
    return output;
}

Result<qint64> parseSize(const QString &text, QChar defaultUnit)
{
    static const QRegularExpression expression(u"^([0-9]{1,18})([KMGT]?)\\z"_s);
    const QRegularExpressionMatch match = expression.match(text.trimmed().toUpper());
    if (!match.hasMatch()) {
        return fail(ErrorCode::Usage, i18n("\"%1\" is not a size. Use a number with K, M, G or T, such as 20G.", text));
    }
    const qint64 number = match.captured(1).toLongLong();
    QString unit = match.captured(2);
    if (unit.isEmpty() && !defaultUnit.isNull()) {
        unit = QString(defaultUnit.toUpper());
    }
    qint64 factor = 1;
    if (unit == u"K"_s) {
        factor = 1024LL;
    } else if (unit == u"M"_s) {
        factor = 1024LL * 1024;
    } else if (unit == u"G"_s) {
        factor = 1024LL * 1024 * 1024;
    } else if (unit == u"T"_s) {
        factor = 1024LL * 1024 * 1024 * 1024;
    }
    if (number > std::numeric_limits<qint64>::max() / factor) {
        return fail(ErrorCode::Usage, i18n("\"%1\" is too large.", text));
    }
    return number * factor;
}

QString shellQuote(const QStringList &arguments)
{
    static const QRegularExpression safe(u"^[A-Za-z0-9_@%+=:,./-]+\\z"_s);
    QStringList quoted;
    quoted.reserve(arguments.size());
    for (const QString &argument : arguments) {
        if (safe.match(argument).hasMatch()) {
            quoted.append(argument);
        } else {
            QString escaped = argument;
            escaped.replace(u'\'', u"'\\''"_s);
            quoted.append(u'\'' + escaped + u'\'');
        }
    }
    return quoted.join(u' ');
}

} // namespace PlasmaVm
