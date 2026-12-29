// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qmp/qemuguestagent.h"

#include <KLocalizedString>

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qsizetype MaxTextLength = 255;
constexpr qsizetype MaxAddresses = 16;
constexpr qsizetype MaxInterfaces = 256;
/// Not part of any UTF-8 text. The agent drops what it has when it sees one, and puts one before the
/// answer to guest-sync-delimited.
constexpr char Delimiter = '\xff';

QString cleanText(const QJsonValue &value)
{
    QString text = value.toString().left(MaxTextLength);
    text.removeIf([](QChar character) {
        return !character.isPrint();
    });
    return text.trimmed();
}

Error noAnswer()
{
    return Error{ErrorCode::Timeout, i18n("The guest agent does not answer."), {}};
}

QByteArray commandLine(const QString &command, const QJsonObject &arguments)
{
    QJsonObject object{{u"execute"_s, command}};
    if (!arguments.isEmpty()) {
        object.insert(u"arguments"_s, arguments);
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
}

} // namespace

Result<QemuGuestAgent> QemuGuestAgent::connectTo(const QString &socketPath, int timeoutMs)
{
    const QDeadlineTimer deadline(timeoutMs);
    Result<UnixSocket> socket = UnixSocket::connectTo(socketPath, timeoutMs);
    if (!socket) {
        return fail(socket.error());
    }
    QemuGuestAgent agent(std::move(*socket));
    if (const Status ready = agent.synchronise(deadline); !ready) {
        return fail(ready.error());
    }
    return agent;
}

Status QemuGuestAgent::synchronise(const QDeadlineTimer &deadline)
{
    // Answers to a client that went away earlier may still be on their way.
    const auto id = static_cast<qint64>(QRandomGenerator::global()->bounded(1, 1'000'000'000));
    const QByteArray command = Delimiter + commandLine(u"guest-sync-delimited"_s, {{u"id"_s, id}});
    if (const Status sent = m_socket.send(command, {}, static_cast<int>(deadline.remainingTime())); !sent) {
        return sent;
    }
    for (;;) {
        if (const Result<QByteArray> before = readUntil(Delimiter, deadline); !before) {
            return fail(before.error());
        }
        const Result<QByteArray> line = readUntil('\n', deadline);
        if (!line) {
            return fail(line.error());
        }
        if (const Result<QJsonValue> value = parseReply(*line); value && value->toInteger(-1) == id) {
            return {};
        }
    }
}

Result<QByteArray> QemuGuestAgent::readUntil(char end, const QDeadlineTimer &deadline, qsizetype maxBytes)
{
    // What was looked at before is not looked at again, which counts for a large answer.
    qsizetype looked = 0;
    for (;;) {
        if (const qsizetype position = m_input.indexOf(end, looked); position >= 0) {
            QByteArray found = m_input.first(position);
            m_input.remove(0, position + 1);
            return found;
        }
        looked = m_input.size();
        if (m_input.size() > maxBytes) {
            return fail(ErrorCode::Protocol, i18n("The guest agent sent an answer that is too large."));
        }
        if (deadline.hasExpired()) {
            return fail(noAnswer());
        }
        const Result<ReadResult> received = m_socket.receive(static_cast<int>(deadline.remainingTime()));
        if (!received) {
            return fail(received.error());
        }
        if (received->state == ReadState::Closed) {
            return fail(noAnswer());
        }
        m_input.append(received->data);
    }
}

Result<QJsonValue> QemuGuestAgent::execute(const QString &command, const QJsonObject &arguments, int timeoutMs, qsizetype maxBytes)
{
    const QDeadlineTimer deadline(timeoutMs);
    if (const Status sent = m_socket.send(commandLine(command, arguments), {}, timeoutMs); !sent) {
        return fail(sent.error());
    }
    const Result<QByteArray> line = readUntil('\n', deadline, maxBytes);
    return line ? parseReply(*line) : fail(line.error());
}

GuestFacts QemuGuestAgent::facts()
{
    GuestFacts facts;
    // An agent can be told to refuse some commands; the others still say something.
    if (const Result<QJsonValue> name = execute(u"guest-get-host-name"_s)) {
        facts.hostName = parseHostName(*name);
    } else if (name.error().code == ErrorCode::Timeout) {
        return facts;
    }
    if (const Result<QJsonValue> system = execute(u"guest-get-osinfo"_s)) {
        facts.system = parseSystem(*system);
    } else if (system.error().code == ErrorCode::Timeout) {
        return facts;
    }
    if (const Result<QJsonValue> interfaces = execute(u"guest-network-get-interfaces"_s)) {
        facts.addresses = parseAddresses(*interfaces);
    }
    return facts;
}

Status QemuGuestAgent::shutDown()
{
    const Result<QJsonValue> answer = execute(u"guest-shutdown"_s, {{u"mode"_s, u"powerdown"_s}}, 1000);
    if (!answer && answer.error().code != ErrorCode::Timeout) {
        return fail(answer.error());
    }
    return {};
}

Result<QJsonValue> QemuGuestAgent::parseReply(const QByteArray &line)
{
    QJsonParseError error;
    const QJsonObject reply = QJsonDocument::fromJson(line, &error).object();
    if (error.error != QJsonParseError::NoError) {
        return fail(ErrorCode::Protocol, i18n("The guest agent sent something that is no answer."));
    }
    if (reply.contains("error"_L1)) {
        return fail(ErrorCode::Failure, i18n("The guest agent refused: %1", cleanText(reply.value("error"_L1).toObject().value("desc"_L1))));
    }
    if (!reply.contains("return"_L1)) {
        return fail(ErrorCode::Protocol, i18n("The guest agent sent something that is no answer."));
    }
    return reply.value("return"_L1);
}

QString QemuGuestAgent::parseHostName(const QJsonValue &value)
{
    return cleanText(value.toObject().value("host-name"_L1));
}

QString QemuGuestAgent::parseSystem(const QJsonValue &value)
{
    const QJsonObject system = value.toObject();
    QString pretty = cleanText(system.value("pretty-name"_L1));
    if (cleanText(system.value("version-id"_L1)) == u"11"_s) {
        // Windows 11 still says 10 in the registry, where the agent looks for the name.
        pretty.replace("Windows 10"_L1, "Windows 11"_L1);
    }
    return pretty.isEmpty() ? cleanText(system.value("name"_L1)) : pretty;
}

QStringList QemuGuestAgent::parseAddresses(const QJsonValue &value)
{
    QStringList addresses;
    const QJsonArray interfaces = value.toArray();
    for (qsizetype i = 0; i < std::min(interfaces.size(), MaxInterfaces); ++i) {
        const QJsonArray list = interfaces.at(i).toObject().value("ip-addresses"_L1).toArray();
        for (qsizetype j = 0; j < std::min(list.size(), MaxInterfaces); ++j) {
            const QHostAddress address(list.at(j).toObject().value("ip-address"_L1).toString().left(MaxTextLength));
            if (address.isNull() || address.isLoopback() || address.isLinkLocal()) {
                continue;
            }
            const QString text = address.toString();
            if (!addresses.contains(text)) {
                addresses.append(text);
            }
            if (addresses.size() == MaxAddresses) {
                return addresses;
            }
        }
    }
    return addresses;
}

} // namespace PlasmaVm
