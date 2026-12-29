// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "display/agentprotocol.h"
#include "util/unixsocket.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSize>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

class QJsonObject;
class QSocketNotifier;

namespace PlasmaVm
{

class QmpSession;

/// The connection to the agent of SPICE in a running guest (AGT-3 to AGT-5).
///
/// It never waits for the guest: what cannot be sent yet is kept, up to a limit. An agent that sends
/// nonsense loses the connection until the VM or its agent starts again.
class GuestAgent : public QObject
{
    Q_OBJECT

public:
    /// @p session must be the session monitor of the VM. It tells when the agent comes and goes.
    GuestAgent(QmpSession *session, QString socketPath, QObject *parent = nullptr);
    ~GuestAgent() override;

    /// The agent of a VM, which is made when nobody uses it yet: QEMU serves one connection.
    [[nodiscard]] static std::shared_ptr<GuestAgent> shared(QmpSession *session, const QString &runtimeDir);

    /// The agent runs in the session of a user and has said what it can do.
    [[nodiscard]] bool isReady() const
    {
        return m_capabilities.has_value();
    }
    [[nodiscard]] bool hasClipboard() const;
    [[nodiscard]] bool hasMonitors() const;
    /// It takes files. Whoever set up the guest can switch that off.
    [[nodiscard]] bool hasFiles() const;
    /// Windows, with its own rules for lines and names.
    [[nodiscard]] bool isWindows() const;

    /// Gives a PNG file of at most AgentProtocol::MaxPicture, or nothing.
    using PictureSource = std::function<QByteArray()>;
    /// Offers @p text, @p picture or both to the guest; they are only sent when a program there wants
    /// them, and only then @p picture is called. False when the text is too large; it is left out then.
    [[nodiscard]] bool offer(const QString &text, PictureSource picture = {});
    /// Takes the offer back.
    void withdraw();
    /// Asks for what the guest offered. textReceived(), pictureReceived() or failed() follows.
    void requestText();
    void requestPicture();

    /// Announces a file and gives its number. fileStatus() says when its data can come.
    [[nodiscard]] quint32 startFile(const QString &name, qint64 size);
    void sendFileData(quint32 id, QByteArrayView data);
    void cancelFile(quint32 id);
    /// How much still waits for the guest to read it.
    [[nodiscard]] qsizetype waiting() const
    {
        return m_output.size();
    }

    /// The size that screen @p console should have; an empty one for no monitor.
    void setMonitor(int console, const QSize &size);

Q_SIGNALS:
    void readyChanged(bool ready);
    /// Something was copied in the guest; with neither it was something else.
    void offered(bool hasText, bool hasPicture);
    void textReceived(const QString &text);
    /// A file of the type PNG that nobody has read yet.
    void pictureReceived(const QByteArray &png);
    /// What was asked for is too large, or cannot be read.
    void failed();
    void fileStatus(quint32 id, PlasmaVm::AgentProtocol::FileResult result);
    /// All that waited was sent.
    void drained();

private:
    void tryConnect();
    void disconnectNow();
    void setCapabilities(std::optional<quint64> capabilities);
    void onReadable();
    /// Handles some of the messages that came, and the others in the next round of the event loop.
    void handleSome();
    /// Counts an answer about the clipboard, and tells whether no other one is to come.
    [[nodiscard]] bool isLastAnswer();
    void onWritable();
    void handle(const AgentProtocol::Message &message);
    void handleClipboard(const AgentProtocol::Message &message);
    void answerRequest(quint32 type);
    void request(quint32 type);
    void send(const QByteArray &data);
    void onEvent(const QString &name, const QJsonObject &data);
    [[nodiscard]] bool usesSelection() const;

    QPointer<QmpSession> m_session;
    QString m_socketPath;
    UnixSocket m_socket;
    std::unique_ptr<QSocketNotifier> m_readNotifier;
    std::unique_ptr<QSocketNotifier> m_writeNotifier;
    QTimer m_reconnectTimer;
    AgentProtocol::Reader m_reader;
    QByteArray m_output;
    std::optional<quint64> m_capabilities;
    /// What the guest can ask for now.
    struct Offer {
        std::optional<QByteArray> text;
        PictureSource picture;
        /// What it gave, for a guest that asks again. Null before the first time.
        QByteArray png = {};
    };
    std::optional<Offer> m_offer;
    QHash<int, QSize> m_monitors;
    /// The type of what the guest was asked for.
    std::optional<quint32> m_requested;
    /// Questions about the clipboard without an answer. Only the last answer belongs to m_requested.
    int m_openRequests = 0;
    QElapsedTimer m_requestTimer;
    quint32 m_lastFile = 0;
    /// How often an agent began anew since the timer started.
    QElapsedTimer m_beginTimer;
    int m_begins = 0;
    /// It sent nonsense.
    bool m_refused = false;
};

} // namespace PlasmaVm
