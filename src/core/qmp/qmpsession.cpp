// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qmp/qmpsession.h"

#include <KLocalizedString>

#include <QPointer>
#include <QSocketNotifier>

#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int DefaultReconnectMs = 1000;
constexpr int SendTimeoutMs = 1000;

} // namespace

QmpSession::QmpSession(QString socketPath, QObject *parent)
    : QObject(parent)
    , m_socketPath(std::move(socketPath))
{
    m_reconnectTimer.setSingleShot(true);
    m_reconnectTimer.setInterval(DefaultReconnectMs);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &QmpSession::tryConnect);
}

QmpSession::~QmpSession()
{
    // A callback may delete the session from inside the notifier's own signal.
    if (m_notifier) {
        m_notifier->setEnabled(false);
        m_notifier.release()->deleteLater();
    }
}

void QmpSession::setReconnectInterval(int milliseconds)
{
    m_reconnectTimer.setInterval(milliseconds);
}

void QmpSession::start()
{
    if (!m_active) {
        m_active = true;
        tryConnect();
    }
}

void QmpSession::stop()
{
    m_active = false;
    m_reconnectTimer.stop();
    dropConnection(Error{ErrorCode::Io, i18n("The connection was closed."), {}});
}

void QmpSession::tryConnect()
{
    if (!m_active || m_socket.isOpen()) {
        return;
    }
    Result<UnixSocket> socket = UnixSocket::connectTo(m_socketPath, 0);
    if (!socket) {
        m_reconnectTimer.start();
        return;
    }
    ++m_generation;
    m_socket = std::move(*socket);
    m_framer = QmpFramer();
    m_greeted = false;
    // QEMU greets once it serves this client, which can take as long as another client
    // holds the monitor. There is nothing to do but wait for that.
    m_notifier = std::make_unique<QSocketNotifier>(m_socket.descriptor(), QSocketNotifier::Read);
    connect(m_notifier.get(), &QSocketNotifier::activated, this, &QmpSession::onReadable);
}

void QmpSession::onReadable()
{
    const Result<ReadResult> received = m_socket.receive(0);
    if (!received) {
        dropConnection(received.error());
        return;
    }
    if (received->state == ReadState::Timeout) {
        return;
    }
    if (received->state == ReadState::Closed) {
        dropConnection(Error{ErrorCode::Io, i18n("QEMU closed the connection."), {}});
        return;
    }
    m_framer.feed(received->data);

    // A callback or signal handler may stop or delete this session.
    const QPointer<QmpSession> self(this);
    const quint64 generation = m_generation;
    while (const std::optional<QByteArray> line = m_framer.next()) {
        handleMessage(QmpMessage::parse(*line));
        if (!self || !m_socket.isOpen() || m_generation != generation) {
            return;
        }
    }
    if (m_framer.failed()) {
        dropConnection(Error{ErrorCode::Protocol, i18n("QEMU sent a message that is too large."), {}});
    }
}

void QmpSession::handleMessage(const QmpMessage &message)
{
    switch (message.kind) {
    case QmpMessage::Kind::Greeting:
        if (m_greeted) {
            break;
        }
        m_greeted = true;
        m_qemuVersion = message.qemuVersion;
        send(
            u"qmp_capabilities"_s,
            {},
            [this](const Result<QJsonValue> &result) {
                if (result) {
                    m_ready = true;
                    Q_EMIT ready();
                } else if (m_socket.isOpen()) {
                    dropConnection(result.error());
                }
            },
            10000,
            {});
        return;
    case QmpMessage::Kind::Event:
        if (m_ready) {
            Q_EMIT eventReceived(message.eventName, message.eventData);
        }
        return;
    case QmpMessage::Kind::Return:
        if (message.id) {
            finishCommand(*message.id, message.returnValue);
        }
        return;
    case QmpMessage::Kind::Error:
        if (message.id) {
            finishCommand(*message.id, fail(ErrorCode::Failure, i18n("QEMU refused the command: %1", message.errorDescription), {message.errorClass}));
        }
        return;
    case QmpMessage::Kind::Invalid:
        break;
    }
    dropConnection(Error{ErrorCode::Protocol, i18n("QEMU sent a message that could not be understood."), {}});
}

void QmpSession::finishCommand(qint64 id, const Result<QJsonValue> &result)
{
    // Unknown identifiers belong to commands that timed out earlier.
    if (const Callback callback = m_pending.take(id)) {
        callback(result);
    }
}

void QmpSession::execute(const QString &command, const QJsonObject &arguments, Callback callback, int timeoutMs, std::span<const int> descriptors)
{
    if (!m_ready) {
        if (callback) {
            callback(fail(ErrorCode::WrongState, i18n("There is no connection to QEMU.")));
        }
        return;
    }
    send(command, arguments, std::move(callback), timeoutMs, descriptors);
}

void QmpSession::send(const QString &command, const QJsonObject &arguments, Callback callback, int timeoutMs, std::span<const int> descriptors)
{
    const qint64 id = m_nextId++;
    if (callback) {
        m_pending.insert(id, std::move(callback));
    }
    if (const Status sent = m_socket.send(encodeQmpCommand(command, arguments, id), descriptors, SendTimeoutMs); !sent) {
        // Part of the command may be out, so the stream cannot be used any more. This
        // also reports the error to the command just added.
        dropConnection(sent.error());
        return;
    }
    QTimer::singleShot(timeoutMs, this, [this, id] {
        finishCommand(id, fail(ErrorCode::Timeout, i18n("QEMU did not answer in time.")));
    });
}

void QmpSession::dropConnection(const Error &reason)
{
    // The reason may live in an object that a callback below destroys.
    const Error error = reason; // NOLINT(performance-unnecessary-copy-initialization)
    const bool wasReady = std::exchange(m_ready, false);
    if (m_notifier) {
        // This can run inside the notifier's own signal, so it is not deleted here.
        m_notifier->setEnabled(false);
        m_notifier.release()->deleteLater();
    }
    m_socket.close();
    if (m_active) {
        m_reconnectTimer.start();
    }

    const QPointer<QmpSession> self(this);
    const QHash<qint64, Callback> pending = std::exchange(m_pending, {});
    for (const Callback &callback : pending) {
        callback(fail(error));
        if (!self) {
            return;
        }
    }
    if (wasReady) {
        Q_EMIT disconnected();
    }
}

} // namespace PlasmaVm
