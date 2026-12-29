// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QString>
#include <QStringList>

#include <expected>
#include <utility>

namespace PlasmaVm
{

/// Broad error classes. The command line tool maps them to exit codes.
enum class ErrorCode {
    Failure,
    Usage,
    NotFound,
    WrongState,
    Preflight,
    InvalidConfig,
    ConfigTooNew,
    Timeout,
    Io,
    Protocol,
    Cancelled,
    /// The guest holds something, such as the tray of a CD drive.
    Busy,
    /// The password of the encrypted disks is missing or wrong.
    Password,
    /// Somebody looks at the files of a disk that is wanted (BRW-4).
    FilesOpen,
};

/// An error value: a class, a translated one-line message, and optional detail lines.
struct Error {
    ErrorCode code = ErrorCode::Failure;
    QString message;
    QStringList details;

    /// The message followed by the detail lines, one per line, indented.
    [[nodiscard]] QString fullText() const;

    /// The meta types of Qt 6.8 compare a Status when it is part of a signal.
    friend bool operator==(const Error &, const Error &) = default;
};

template<typename T>
using Result = std::expected<T, Error>;

using Status = std::expected<void, Error>;

[[nodiscard]] inline std::unexpected<Error> fail(ErrorCode code, const QString &message, const QStringList &details = {})
{
    return std::unexpected(Error{code, message, details});
}

[[nodiscard]] inline std::unexpected<Error> fail(Error error)
{
    return std::unexpected(std::move(error));
}

} // namespace PlasmaVm
