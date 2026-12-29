// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "qmp/qmpprotocol.h"
#include "util/result.h"
#include "util/unixsocket.h"

#include <QDeadlineTimer>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QLockFile>
#include <QString>
#include <QStringList>
#include <QVersionNumber>

#include <memory>
#include <span>

namespace PlasmaVm
{

/// Byte transport under a QMP connection: a unix socket to a running VM, or the
/// standard input and output of a QEMU started for probing.
class QmpTransport
{
public:
    QmpTransport() = default;
    virtual ~QmpTransport();

    QmpTransport(const QmpTransport &) = delete;
    QmpTransport &operator=(const QmpTransport &) = delete;

    [[nodiscard]] virtual Status send(QByteArrayView data, std::span<const int> descriptors, int timeoutMs) = 0;
    [[nodiscard]] virtual Result<ReadResult> receive(int timeoutMs) = 0;
};

struct QmpEvent {
    QString name;
    QJsonObject data;
};

/// Blocking QMP client for short exchanges: the command line tool, the stop command
/// inside the unit, and the probe.
class QmpClient
{
public:
    /// Connects to a monitor socket and completes the handshake.
    [[nodiscard]] static Result<QmpClient> connectTo(const QString &socketPath, int timeoutMs = 5000);

    /// As connectTo(), but first takes a lock next to the socket so that concurrent
    /// short-lived clients of one monitor queue up instead of timing out. QMP serves
    /// one client per monitor.
    [[nodiscard]] static Result<QmpClient> connectLocked(const QString &socketPath, int timeoutMs = 5000);

    /// Completes the handshake on an already connected socket.
    [[nodiscard]] static Result<QmpClient> overSocket(UnixSocket socket, int timeoutMs = 5000);

    /// Completes the handshake on an existing transport.
    [[nodiscard]] static Result<QmpClient> overTransport(std::unique_ptr<QmpTransport> transport, int timeoutMs = 5000);

    QmpClient(QmpClient &&) noexcept = default;
    QmpClient &operator=(QmpClient &&) noexcept = default;
    ~QmpClient() = default;

    /// Runs one command and returns its result. A QMP error reply becomes an Error whose
    /// details carry QEMU's error class (QMP-2).
    [[nodiscard]] Result<QJsonValue>
    execute(const QString &command, const QJsonObject &arguments = {}, int timeoutMs = 10000, std::span<const int> descriptors = {});

    /// Events received so far, oldest first. The list is cleared.
    [[nodiscard]] QList<QmpEvent> takeEvents();

    /// Waits until the peer closes the connection, which is how the end of QEMU shows.
    /// Returns true when it closed and false on timeout.
    [[nodiscard]] Result<bool> waitForClose(int timeoutMs);

    [[nodiscard]] QVersionNumber qemuVersion() const
    {
        return m_qemuVersion;
    }

private:
    explicit QmpClient(std::unique_ptr<QmpTransport> transport);

    [[nodiscard]] Result<QmpMessage> readMessage(const QDeadlineTimer &deadline);
    [[nodiscard]] Status handshake(int timeoutMs);

    std::unique_ptr<QmpTransport> m_transport;
    std::unique_ptr<QLockFile> m_lock;
    QmpFramer m_framer;
    QList<QmpEvent> m_events;
    QVersionNumber m_qemuVersion;
    qint64 m_nextId = 1;
};

} // namespace PlasmaVm
