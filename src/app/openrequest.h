// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QStringList>
#include <QUuid>

class QCommandLineParser;

namespace PlasmaVm
{

/// What somebody asks of the application from outside, such as the file manager (WIN-26).
struct OpenRequest {
    enum class Action {
        /// Only the window itself.
        Present,
        Import,
        NewVm,
        InsertMedium,
        AttachDisk,
        ShareFolder,
        SendFiles,
        BrowseImage,
        ShowVm,
        StartVm
    };

    /// More at a time are refused: nobody opens so many on purpose.
    static constexpr qsizetype MaxFiles = 100;

    Action action = Action::Present;
    /// The VM it is about, except for the first three.
    QUuid vm = {};
    /// Full paths. They do not have to exist.
    QStringList files = {};

    static void addOptions(QCommandLineParser &parser);
    /// Reads what @p parser has parsed. Names of files start from @p folder.
    [[nodiscard]] static Result<OpenRequest> read(const QCommandLineParser &parser, const QString &folder);
    /// For a second start: @p arguments begin with the name of the program.
    [[nodiscard]] static Result<OpenRequest> read(const QStringList &arguments, const QString &folder);

    friend bool operator==(const OpenRequest &, const OpenRequest &) = default;
};

} // namespace PlasmaVm
