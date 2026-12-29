// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

class QProcess;

namespace PlasmaVm
{

struct ProcessOutput {
    int exitCode = 0;
    QByteArray standardOutput;
    QByteArray standardError;
};

/// Runs a program without a shell and waits for it. Output beyond @p maxOutputBytes
/// per stream is discarded. The program runs with the C locale so its messages can be
/// shown or parsed reliably. It keeps the open files @p descriptors. A non-zero exit code is not an error at this level.
[[nodiscard]] Result<ProcessOutput> runProcess(const QString &program,
                                               const QStringList &arguments,
                                               int timeoutMs = 30000,
                                               qint64 maxOutputBytes = 1024LL * 1024,
                                               const QList<int> &descriptors = {});

/// Lets a program that is not started yet keep these open files, under the same numbers.
void passDescriptors(QProcess &process, const QList<int> &descriptors);

/// Parses a size such as `20G`, `512M` or `1048576` into bytes. Units are binary
/// (K, M, G, T); a plain number is bytes unless @p defaultUnit says otherwise.
[[nodiscard]] Result<qint64> parseSize(const QString &text, QChar defaultUnit = QChar());

/// Quotes arguments so the line can be pasted into a POSIX shell.
[[nodiscard]] QString shellQuote(const QStringList &arguments);

} // namespace PlasmaVm
