// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QDateTime>
#include <QString>

namespace PlasmaVm
{

/// How the last run of a VM ended (LIFE-6). Stored as `logs/last-exit.json`.
struct LastExit {
    /// Why the run ended, as far as the application knows.
    enum class Reason {
        /// The guest powered itself off, or QEMU ended without a stop request.
        Unrequested,
        /// A stop was requested and the guest shut down in time.
        Requested,
        /// A stop was requested but the guest did not shut down within the timeout.
        Timeout,
        /// A forced stop.
        Forced,
    };

    QDateTime time;
    Reason reason = Reason::Unrequested;
    /// As systemd reports them: `success`, `exit-code`, `signal`, `core-dump`, ...
    QString serviceResult;
    /// `exited`, `killed` or `dumped`.
    QString exitCode;
    /// Exit status number or signal name.
    QString exitStatus;

    friend bool operator==(const LastExit &, const LastExit &) = default;

    /// True when QEMU ended normally and the guest was not cut off.
    [[nodiscard]] bool clean() const;

    /// One translated sentence describing the outcome.
    [[nodiscard]] QString summary() const;

    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] static Result<LastExit> fromJson(const QByteArray &data);

    [[nodiscard]] static QString filePath(const QString &vmFolder);
    [[nodiscard]] static Result<LastExit> load(const QString &vmFolder);
};

[[nodiscard]] QString toString(LastExit::Reason reason);

} // namespace PlasmaVm
