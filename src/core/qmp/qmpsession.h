// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "qmp/qmpprotocol.h"
#include "util/result.h"
#include "util/unixsocket.h"

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVersionNumber>

#include <functional>
#include <memory>
#include <span>

class QSocketNotifier;

namespace PlasmaVm
{

/// Asynchronous QMP client for the session monitor of one VM.
///
/// It stays connected for as long as the VM runs, reports events as signals, and
/// connects again by itself when the monitor becomes available again (QMP-4). It needs
/// a running event loop and belongs to one thread.
class QmpSession : public QObject
{
    Q_OBJECT

public:
    using Callback = std::function<void(const Result<QJsonValue> &)>;

    explicit QmpSession(QString socketPath, QObject *parent = nullptr);
    ~QmpSession() override;

    /// Starts connecting, and keeps trying until stop().
    void start();

    /// Closes the connection and stops reconnecting.
    void stop();

    /// True between ready() and disconnected().
    [[nodiscard]] bool isReady() const
    {
        return m_ready;
    }

    [[nodiscard]] QVersionNumber qemuVersion() const
    {
        return m_qemuVersion;
    }

    /// Time between two attempts to connect.
    void setReconnectInterval(int milliseconds);

    /// Sends a command. @p callback is called exactly once: with the result, or with an
    /// error when the command is refused, times out, or the connection is lost. When the
    /// session is not ready it is called before this function returns.
    void execute(const QString &command, const QJsonObject &arguments, Callback callback, int timeoutMs = 10000, std::span<const int> descriptors = {});

Q_SIGNALS:
    void ready();
    void disconnected();
    void eventReceived(const QString &name, const QJsonObject &data);

private:
    void tryConnect();
    void onReadable();
    void handleMessage(const QmpMessage &message);
    void finishCommand(qint64 id, const Result<QJsonValue> &result);
    void send(const QString &command, const QJsonObject &arguments, Callback callback, int timeoutMs, std::span<const int> descriptors);
    void dropConnection(const Error &reason);

    QString m_socketPath;
    UnixSocket m_socket;
    std::unique_ptr<QSocketNotifier> m_notifier;
    QTimer m_reconnectTimer;
    QmpFramer m_framer;
    QHash<qint64, Callback> m_pending;
    QVersionNumber m_qemuVersion;
    qint64 m_nextId = 1;
    /// Counts connections, so code that ran a callback can tell whether the connection
    /// it was working on still exists.
    quint64 m_generation = 0;
    bool m_active = false;
    bool m_greeted = false;
    bool m_ready = false;
};

} // namespace PlasmaVm
