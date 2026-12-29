// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config/forwardspec.h"

#include <KLocalizedString>

#include <QHostAddress>
#include <QRegularExpression>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

Result<PortForward> parsePortForward(const QString &text)
{
    // protocol : [address :] hostPort : guestPort, with an IPv6 address in brackets.
    static const QRegularExpression expression(u"^(tcp|udp):(?:(\\[[0-9A-Fa-f:.]{2,45}\\]|[0-9.]{7,15}):)?([0-9]{1,5}):([0-9]{1,5})\\z"_s);
    const QRegularExpressionMatch match = expression.match(text);
    const auto usage = [&text] {
        return fail(ErrorCode::Usage, i18n("\"%1\" is not a port forward. Examples: tcp:2222:22, udp:127.0.0.1:5353:53, tcp:[::1]:8080:80", text));
    };
    if (!match.hasMatch()) {
        return usage();
    }
    PortForward forward;
    forward.protocol = match.captured(1) == u"tcp"_s ? ForwardProtocol::Tcp : ForwardProtocol::Udp;
    QString address = match.captured(2);
    if (address.isEmpty()) {
        address = u"127.0.0.1"_s;
    } else if (address.startsWith(u'[')) {
        address = address.mid(1, address.size() - 2);
    }
    const QHostAddress parsed(address);
    if (parsed.isNull()) {
        return usage();
    }
    forward.hostAddress = parsed.toString();
    forward.hostPort = match.captured(3).toInt();
    forward.guestPort = match.captured(4).toInt();
    if (forward.hostPort < 1 || forward.hostPort > 65535 || forward.guestPort < 1 || forward.guestPort > 65535) {
        return usage();
    }
    return forward;
}

QString formatPortForward(const PortForward &forward)
{
    const QString address = forward.hostAddress.contains(u':') ? QString(u'[' + forward.hostAddress + u']') : forward.hostAddress;
    return toString(forward.protocol) + u':' + address + u':' + QString::number(forward.hostPort) + u':' + QString::number(forward.guestPort);
}

} // namespace PlasmaVm
