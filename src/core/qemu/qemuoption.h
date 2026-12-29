// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QString>

namespace PlasmaVm
{

/// Escapes a value for use inside a QEMU option string (GEN-4).
///
/// QEMU splits option strings such as `driver=file,filename=/a/b` at commas; a comma
/// that belongs to a value is written twice. Nothing else is special inside a value.
[[nodiscard]] QString escapeQemuValue(const QString &value);

/// Builds one QEMU option string from a leading word and `key=value` pairs.
class QemuOptions
{
public:
    QemuOptions() = default;

    /// Starts with a value that has no key, such as the backend in `socket,id=...`.
    explicit QemuOptions(const QString &head);

    /// Appends `key=value` with the value escaped.
    QemuOptions &add(QLatin1StringView key, const QString &value);
    QemuOptions &add(QLatin1StringView key, qint64 value);
    QemuOptions &addOnOff(QLatin1StringView key, bool value);

    [[nodiscard]] QString text() const;

private:
    QString m_text;
};

} // namespace PlasmaVm
