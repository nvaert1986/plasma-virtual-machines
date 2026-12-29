// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QString>

#include <optional>

class QUrl;

namespace PlasmaVm
{

/// What an address like `vmfiles:/<disk>/<partition>/<path>` means.
struct FilesAddress {
    /// Empty for the top of everything.
    QString disk;
    /// Below 0 for the list of partitions.
    int part = -1;
    QByteArray path;

    [[nodiscard]] static std::optional<FilesAddress> from(const QUrl &url);
};

} // namespace PlasmaVm
