// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qemu/qemuoption.h"

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

QString escapeQemuValue(const QString &value)
{
    QString escaped = value;
    escaped.replace(u","_s, u",,"_s);
    return escaped;
}

QemuOptions::QemuOptions(const QString &head)
    : m_text(escapeQemuValue(head))
{
}

QemuOptions &QemuOptions::add(QLatin1StringView key, const QString &value)
{
    if (!m_text.isEmpty()) {
        m_text += u',';
    }
    m_text += QString(key) + u'=' + escapeQemuValue(value);
    return *this;
}

QemuOptions &QemuOptions::add(QLatin1StringView key, qint64 value)
{
    return add(key, QString::number(value));
}

QemuOptions &QemuOptions::addOnOff(QLatin1StringView key, bool value)
{
    return add(key, value ? u"on"_s : u"off"_s);
}

QString QemuOptions::text() const
{
    return m_text;
}

} // namespace PlasmaVm
