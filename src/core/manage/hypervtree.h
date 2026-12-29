// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>

namespace PlasmaVm
{

/// The settings of a virtual machine of Hyper-V, which are a tree. Windows Server 2012 R2 and older keep it as XML, later
/// versions in a binary file (`.vmcx`) with the same names in it (COPY-12). Everything in it is untrusted.
class HyperVTree
{
public:
    static constexpr int MaxDepth = 32;
    static constexpr qsizetype MaxEntries = 50000;
    /// Longer texts are not needed for anything.
    static constexpr qsizetype MaxTextLength = 4000;

    /// Whether @p data begins like a binary file of settings.
    [[nodiscard]] static bool isBinary(const QByteArray &data);
    [[nodiscard]] static Result<HyperVTree> fromVmcx(const QByteArray &data);
    [[nodiscard]] static Result<HyperVTree> fromXml(const QByteArray &data);

    /// The value at a place such as `properties/name`, without the name of the root. Capitals do not matter. Numbers are
    /// decimal, and yes and no are `true` and `false`.
    [[nodiscard]] QString value(const QString &path) const;
    [[nodiscard]] bool isTrue(const QString &path) const;
    /// The names directly below a place, in lower case.
    [[nodiscard]] QStringList children(const QString &path) const;

private:
    /// By the whole path in lower case. Nodes are only here through what is below them.
    QMap<QString, QString> m_values;
};

} // namespace PlasmaVm
