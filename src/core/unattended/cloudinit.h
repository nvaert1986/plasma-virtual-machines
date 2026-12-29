// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace PlasmaVm
{

/// What a guest with cloud-init does at its first start (CIN-1). Everything can be left empty.
struct FirstStartData {
    QString hostName;
    QString userName;
    /// As PasswordHash makes it. The password itself is nowhere.
    QString passwordHash;
    /// Lines such as `ssh-ed25519 AAAA… name`.
    QStringList sshKeys;
    /// Of the first network card, such as `192.0.2.5/24`. Empty: the network gives one.
    QString address;
    QString gateway;
    QStringList dnsServers;
    /// `#cloud-config`, a script, or another kind that cloud-init knows. It is added to what comes from the fields.
    QByteArray ownConfig;

    [[nodiscard]] Status check() const;
    bool operator==(const FirstStartData &) const = default;
};

/// The files of a NoCloud disc, which cloud-init looks for by the name of the disc.
namespace CloudInit
{

inline constexpr QLatin1StringView DiscLabel("CIDATA");
inline constexpr qsizetype MaxOwnBytes = 512LL * 1024;
inline constexpr qsizetype MaxKeys = 20;

/// Whether cloud-init can read this as own configuration, as far as that is to be seen from outside (CIN-3).
[[nodiscard]] Status checkOwn(const QByteArray &text);
/// The usable keys in a `.pub` or `authorized_keys` file. A private key is refused.
[[nodiscard]] Result<QStringList> keysFrom(const QByteArray &text);
/// A name for a computer from the name of a VM.
[[nodiscard]] QString hostNameFor(const QString &vmName);

/// @p instance is another one for each disc, so that cloud-init does the work again.
[[nodiscard]] QByteArray metaData(const FirstStartData &data, const QString &instance);
[[nodiscard]] QByteArray userData(const FirstStartData &data);
/// Empty when the network gives the address.
[[nodiscard]] QByteArray networkConfig(const FirstStartData &data, const QString &mac);

/// The whole disc. @p mac is that of the first network card, or empty.
[[nodiscard]] Result<QByteArray> disc(const FirstStartData &data, const QString &instance, const QString &mac);

} // namespace CloudInit

} // namespace PlasmaVm
