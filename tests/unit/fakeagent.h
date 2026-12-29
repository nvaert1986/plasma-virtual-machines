// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "display/agentprotocol.h"
#include "display/guestagent.h"
#include "qmp/qmpsession.h"

#include <QLocalServer>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <memory>
#include <optional>

/// An agent of SPICE without a guest.
namespace PlasmaVm::FakeAgent
{

using AgentProtocol::Capability;
using AgentProtocol::Message;
using AgentProtocol::Reader;
using AgentProtocol::Type;

inline QByteArray word(quint32 value)
{
    value = qToLittleEndian(value);
    return QByteArray(reinterpret_cast<const char *>(&value), sizeof(value));
}

/// These take a QByteArray, so that it can be put together in the call.
inline QByteArray message(Type type, const QByteArray &data)
{
    return AgentProtocol::encode(type, data);
}

inline std::optional<QString> receivedText(const QByteArray &data)
{
    return AgentProtocol::receivedText(data);
}

constexpr quint32 bit(Capability capability)
{
    return 1U << static_cast<int>(capability);
}

inline constexpr quint32 Linux = bit(Capability::MonitorsConfig) | bit(Capability::ClipboardByDemand) | bit(Capability::ClipboardSelection) | bit(Capability::MaxClipboard);
inline constexpr quint32 Windows = bit(Capability::MonitorsConfig) | bit(Capability::ClipboardByDemand) | bit(Capability::LineEndCrLf);

inline QByteArray announcement(quint32 capabilities, bool request)
{
    return message(Type::Capabilities, word(request ? 1 : 0) + word(capabilities));
}

inline QList<Message> readAll(const QByteArray &data)
{
    Reader reader;
    reader.feed(data);
    QList<Message> messages;
    while (const std::optional<Message> next = reader.next()) {
        messages.append(*next);
    }
    return messages;
}

/// Plays the agent in the guest.
struct Guest {
    QTemporaryDir folder;
    QLocalServer server;
    QLocalSocket *socket = nullptr;
    QmpSession session{QStringLiteral("/nonexistent")};
    std::shared_ptr<GuestAgent> agent;
    Reader reader;

    Guest()
    {
        server.setSocketOptions(QLocalServer::UserAccessOption);
        server.listen(folder.filePath(QStringLiteral("agent")));
        agent = std::make_shared<GuestAgent>(&session, server.fullServerName());
        accept();
    }

    void accept()
    {
        QTRY_VERIFY(server.hasPendingConnections());
        socket = server.nextPendingConnection();
        reader = {};
    }

    void send(const QByteArray &data) const
    {
        socket->write(data);
        socket->flush();
    }

    std::optional<Message> receive()
    {
        std::optional<Message> found;
        (void)QTest::qWaitFor(
            [&] {
                reader.feed(socket->readAll());
                found = reader.next();
                return found.has_value();
            },
            2000);
        return found;
    }

    /// Nothing comes for a moment.
    bool isSilent()
    {
        QTest::qWait(60);
        reader.feed(socket->readAll());
        return !reader.next();
    }

    /// The text that a program in a guest with a selection gets now.
    QByteArray paste()
    {
        send(AgentProtocol::request(true, AgentProtocol::Utf8Text));
        const std::optional<Message> answer = receive();
        return answer && answer->type == 4 ? answer->data.sliced(8) : QByteArray("no answer");
    }

    /// Everything up to the agent being ready.
    void start(quint32 capabilities)
    {
        const std::optional<Message> hello = receive();
        QVERIFY(hello && hello->type == static_cast<quint32>(Type::Capabilities) && hello->data.startsWith(word(1)));
        send(announcement(capabilities, false));
        QTRY_VERIFY(agent->isReady());
        if ((capabilities & bit(Capability::MaxClipboard)) != 0) {
            const std::optional<Message> limit = receive();
            QVERIFY(limit && limit->type == static_cast<quint32>(Type::MaxClipboard) && limit->data == word(AgentProtocol::MaxPicture));
        }
    }
};

} // namespace PlasmaVm::FakeAgent
