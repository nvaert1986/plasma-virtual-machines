// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/lastexit.h"

#include "config/vmstore.h"
#include "util/fileio.h"

#include <KLocalizedString>

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 MaxBytes = 64LL * 1024;

bool shortText(const QString &text)
{
    return text.size() <= 64 && !containsControlCharacters(text);
}

} // namespace

QString toString(LastExit::Reason reason)
{
    switch (reason) {
    case LastExit::Reason::Unrequested:
        return u"unrequested"_s;
    case LastExit::Reason::Requested:
        return u"requested"_s;
    case LastExit::Reason::Timeout:
        return u"timeout"_s;
    case LastExit::Reason::Forced:
        return u"forced"_s;
    }
    return {};
}

bool LastExit::clean() const
{
    return serviceResult == u"success"_s && (reason == Reason::Unrequested || reason == Reason::Requested);
}

QString LastExit::summary() const
{
    // A forced stop may end QEMU by signal; that is what was asked for, not a failure.
    if (serviceResult != u"success"_s && reason != Reason::Forced) {
        if (exitCode == u"exited"_s) {
            return i18n("QEMU ended with an error (exit status %1).", exitStatus);
        }
        return i18n("QEMU was ended by signal %1.", exitStatus);
    }
    switch (reason) {
    case Reason::Unrequested:
        return i18n("The guest powered itself off.");
    case Reason::Requested:
        return i18n("The guest shut down when asked to.");
    case Reason::Timeout:
        return i18n("The guest did not shut down in time and was powered off.");
    case Reason::Forced:
        return i18n("The virtual machine was powered off without shutting down the guest.");
    }
    return {};
}

QByteArray LastExit::toJson() const
{
    const QJsonObject root{
        {u"time"_s, time.toUTC().toString(Qt::ISODate)},
        {u"reason"_s, toString(reason)},
        {u"serviceResult"_s, serviceResult},
        {u"exitCode"_s, exitCode},
        {u"exitStatus"_s, exitStatus},
    };
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

Result<LastExit> LastExit::fromJson(const QByteArray &data)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (data.size() > MaxBytes || parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(ErrorCode::InvalidConfig, i18n("The record of the last run is damaged."));
    }
    const QJsonObject root = document.object();
    LastExit exit;
    exit.time = QDateTime::fromString(root.value("time"_L1).toString(), Qt::ISODate);
    exit.serviceResult = root.value("serviceResult"_L1).toString();
    exit.exitCode = root.value("exitCode"_L1).toString();
    exit.exitStatus = root.value("exitStatus"_L1).toString();
    const QString reason = root.value("reason"_L1).toString();
    bool reasonKnown = false;
    for (const Reason candidate : {Reason::Unrequested, Reason::Requested, Reason::Timeout, Reason::Forced}) {
        if (toString(candidate) == reason) {
            exit.reason = candidate;
            reasonKnown = true;
        }
    }
    if (!exit.time.isValid() || !reasonKnown || !shortText(exit.serviceResult) || !shortText(exit.exitCode) || !shortText(exit.exitStatus)) {
        return fail(ErrorCode::InvalidConfig, i18n("The record of the last run is damaged."));
    }
    return exit;
}

QString LastExit::filePath(const QString &vmFolder)
{
    return QDir(QDir(vmFolder).filePath(QString(VmStore::LogsDirName))).filePath(u"last-exit.json"_s);
}

Result<LastExit> LastExit::load(const QString &vmFolder)
{
    const Result<QByteArray> data = readFileLimited(filePath(vmFolder), MaxBytes);
    if (!data) {
        return fail(data.error());
    }
    return fromJson(*data);
}

} // namespace PlasmaVm
