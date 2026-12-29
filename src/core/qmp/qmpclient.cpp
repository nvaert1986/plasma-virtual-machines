// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qmp/qmpclient.h"

#include <KLocalizedString>

#include <chrono>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

class SocketTransport final : public QmpTransport
{
public:
    explicit SocketTransport(UnixSocket socket)
        : m_socket(std::move(socket))
    {
    }

    Status send(QByteArrayView data, std::span<const int> descriptors, int timeoutMs) override
    {
        return m_socket.send(data, descriptors, timeoutMs);
    }

    Result<ReadResult> receive(int timeoutMs) override
    {
        return m_socket.receive(timeoutMs);
    }

private:
    UnixSocket m_socket;
};

int remainingMs(const QDeadlineTimer &deadline)
{
    return static_cast<int>(deadline.remainingTime());
}

} // namespace

QmpTransport::~QmpTransport() = default;

QmpClient::QmpClient(std::unique_ptr<QmpTransport> transport)
    : m_transport(std::move(transport))
{
}

Result<QmpClient> QmpClient::connectTo(const QString &socketPath, int timeoutMs)
{
    Result<UnixSocket> socket = UnixSocket::connectTo(socketPath, timeoutMs);
    if (!socket) {
        return fail(socket.error());
    }
    return overSocket(std::move(*socket), timeoutMs);
}

Result<QmpClient> QmpClient::overSocket(UnixSocket socket, int timeoutMs)
{
    return overTransport(std::make_unique<SocketTransport>(std::move(socket)), timeoutMs);
}

Result<QmpClient> QmpClient::connectLocked(const QString &socketPath, int timeoutMs)
{
    auto lock = std::make_unique<QLockFile>(socketPath + u".lock"_s);
    lock->setStaleLockTime(std::chrono::milliseconds(0));
    if (!lock->tryLock(std::chrono::milliseconds(timeoutMs))) {
        return fail(ErrorCode::Timeout, i18n("The virtual machine's control channel is busy. Try again in a moment."));
    }
    Result<QmpClient> client = connectTo(socketPath, timeoutMs);
    if (!client) {
        return client;
    }
    client->m_lock = std::move(lock);
    return client;
}

Result<QmpClient> QmpClient::overTransport(std::unique_ptr<QmpTransport> transport, int timeoutMs)
{
    QmpClient client(std::move(transport));
    if (const Status ready = client.handshake(timeoutMs); !ready) {
        return fail(ready.error());
    }
    return client;
}

Result<QmpMessage> QmpClient::readMessage(const QDeadlineTimer &deadline)
{
    for (;;) {
        if (const std::optional<QByteArray> line = m_framer.next()) {
            QmpMessage message = QmpMessage::parse(*line);
            if (message.kind == QmpMessage::Kind::Invalid) {
                return fail(ErrorCode::Protocol, i18n("QEMU sent a message that could not be understood."));
            }
            return message;
        }
        if (m_framer.failed()) {
            return fail(ErrorCode::Protocol, i18n("QEMU sent a message that is too large."));
        }
        const Result<ReadResult> received = m_transport->receive(remainingMs(deadline));
        if (!received) {
            return fail(received.error());
        }
        switch (received->state) {
        case ReadState::Timeout:
            return fail(ErrorCode::Timeout, i18n("QEMU did not answer in time."));
        case ReadState::Closed:
            return fail(ErrorCode::Io, i18n("QEMU closed the connection."));
        case ReadState::Data:
            if (!m_framer.feed(received->data)) {
                return fail(ErrorCode::Protocol, i18n("QEMU sent a message that is too large."));
            }
            break;
        }
    }
}

Status QmpClient::handshake(int timeoutMs)
{
    const QDeadlineTimer deadline(timeoutMs);
    const Result<QmpMessage> greeting = readMessage(deadline);
    if (!greeting) {
        return fail(greeting.error());
    }
    if (greeting->kind != QmpMessage::Kind::Greeting) {
        return fail(ErrorCode::Protocol, i18n("QEMU did not start the conversation as expected."));
    }
    m_qemuVersion = greeting->qemuVersion;
    const Result<QJsonValue> negotiated = execute(u"qmp_capabilities"_s, {}, remainingMs(deadline));
    if (!negotiated) {
        return fail(negotiated.error());
    }
    return {};
}

Result<QJsonValue> QmpClient::execute(const QString &command, const QJsonObject &arguments, int timeoutMs, std::span<const int> descriptors)
{
    const QDeadlineTimer deadline(timeoutMs);
    const qint64 id = m_nextId++;
    if (const Status sent = m_transport->send(encodeQmpCommand(command, arguments, id), descriptors, timeoutMs); !sent) {
        return fail(sent.error());
    }
    for (;;) {
        const Result<QmpMessage> message = readMessage(deadline);
        if (!message) {
            return fail(message.error());
        }
        switch (message->kind) {
        case QmpMessage::Kind::Event:
            m_events.append(QmpEvent{message->eventName, message->eventData});
            break;
        case QmpMessage::Kind::Return:
            if (message->id == id) {
                return message->returnValue;
            }
            break;
        case QmpMessage::Kind::Error:
            // An error without an identifier answers a command QEMU could not parse,
            // which can only be the one just sent.
            if (!message->id || message->id == id) {
                return fail(ErrorCode::Failure, i18n("QEMU refused the command \"%1\": %2", command, message->errorDescription), {message->errorClass});
            }
            break;
        case QmpMessage::Kind::Greeting:
        case QmpMessage::Kind::Invalid:
            return fail(ErrorCode::Protocol, i18n("QEMU sent an unexpected message."));
        }
    }
}

QList<QmpEvent> QmpClient::takeEvents()
{
    return std::exchange(m_events, {});
}

Result<bool> QmpClient::waitForClose(int timeoutMs)
{
    const QDeadlineTimer deadline(timeoutMs);
    for (;;) {
        // Drain complete messages first; events are kept, anything else is ignored.
        while (const std::optional<QByteArray> line = m_framer.next()) {
            const QmpMessage message = QmpMessage::parse(*line);
            if (message.kind == QmpMessage::Kind::Event) {
                m_events.append(QmpEvent{message.eventName, message.eventData});
            }
        }
        if (m_framer.failed()) {
            return fail(ErrorCode::Protocol, i18n("QEMU sent a message that is too large."));
        }
        const Result<ReadResult> received = m_transport->receive(remainingMs(deadline));
        if (!received) {
            return fail(received.error());
        }
        if (received->state == ReadState::Closed) {
            return true;
        }
        if (received->state == ReadState::Timeout) {
            return false;
        }
        m_framer.feed(received->data);
    }
}

} // namespace PlasmaVm
