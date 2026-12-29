// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/guestagent.h"

#include "qemu/commandline.h"
#include "qmp/qmpsession.h"

#include <QJsonObject>
#include <QSocketNotifier>

#include <algorithm>
#include <cerrno>
#include <ranges>
#include <sys/socket.h>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int ReconnectMs = 1000;
/// A picture and a text of the largest size and some messages, with the headers of their chunks.
constexpr qsizetype MaxOutput = AgentProtocol::MaxPicture + (2 * AgentProtocol::MaxText);
/// Messages in one round of the event loop, so that a guest that sends without end does not stop the window.
constexpr int MaxAtOnce = 16;
/// An agent that begins anew more often than this in ten seconds is not one.
constexpr int MaxBegins = 10;
constexpr int BeginPeriodMs = 10'000;
/// An agent that did not answer in this time does not answer that question any more.
constexpr int ForgetRequestMs = 10'000;
constexpr QLatin1StringView PortId("spice-agent-port");

/// A notifier may be the one that is calling right now.
void retire(std::unique_ptr<QSocketNotifier> &notifier)
{
    if (notifier) {
        notifier->setEnabled(false);
        notifier.release()->deleteLater();
    }
}

} // namespace

GuestAgent::GuestAgent(QmpSession *session, QString socketPath, QObject *parent)
    : QObject(parent)
    , m_session(session)
    , m_socketPath(std::move(socketPath))
{
    m_reconnectTimer.setSingleShot(true);
    m_reconnectTimer.setInterval(ReconnectMs);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &GuestAgent::tryConnect);
    connect(session, &QmpSession::eventReceived, this, &GuestAgent::onEvent);
    // Not in the constructor itself, so that nobody misses a signal.
    m_reconnectTimer.start(0);
}

GuestAgent::~GuestAgent()
{
    if (m_socket.isOpen() && m_capabilities) {
        // The guest forgets the offer. Only what fits at once: there is no time to wait.
        send(AgentProtocol::encode(AgentProtocol::Type::ClientDisconnected));
    }
    retire(m_readNotifier);
    retire(m_writeNotifier);
}

std::shared_ptr<GuestAgent> GuestAgent::shared(QmpSession *session, const QString &runtimeDir)
{
    static QHash<QmpSession *, std::weak_ptr<GuestAgent>> all;
    all.removeIf([](const auto &entry) {
        return entry.value().expired();
    });
    std::shared_ptr<GuestAgent> agent = all.value(session).lock();
    if (!agent || agent->m_session != session) {
        agent = std::make_shared<GuestAgent>(session, CommandLine::spiceAgentSocket(runtimeDir));
        all.insert(session, agent);
    }
    return agent;
}

void GuestAgent::tryConnect()
{
    if (m_socket.isOpen() || m_refused) {
        return;
    }
    Result<UnixSocket> socket = UnixSocket::connectTo(m_socketPath, 0);
    if (!socket) {
        m_reconnectTimer.start(ReconnectMs);
        return;
    }
    m_socket = std::move(*socket);
    m_reader = {};
    m_output.clear();
    m_requested.reset();
    m_openRequests = 0;
    m_readNotifier = std::make_unique<QSocketNotifier>(m_socket.descriptor(), QSocketNotifier::Read);
    connect(m_readNotifier.get(), &QSocketNotifier::activated, this, &GuestAgent::onReadable);
    m_writeNotifier = std::make_unique<QSocketNotifier>(m_socket.descriptor(), QSocketNotifier::Write);
    m_writeNotifier->setEnabled(false);
    connect(m_writeNotifier.get(), &QSocketNotifier::activated, this, &GuestAgent::onWritable);
    // An agent that is there answers. One that comes later begins by itself.
    send(AgentProtocol::capabilities(true));
}

void GuestAgent::disconnectNow()
{
    retire(m_readNotifier);
    retire(m_writeNotifier);
    m_socket.close();
    m_output.clear();
    m_offer.reset();
    setCapabilities(std::nullopt);
}

void GuestAgent::setCapabilities(std::optional<quint64> capabilities)
{
    const bool before = isReady();
    m_capabilities = capabilities;
    if (isReady() != before) {
        Q_EMIT readyChanged(!before);
    }
}

bool GuestAgent::hasClipboard() const
{
    return m_capabilities && AgentProtocol::has(*m_capabilities, AgentProtocol::Capability::ClipboardByDemand);
}

bool GuestAgent::hasMonitors() const
{
    return m_capabilities && AgentProtocol::has(*m_capabilities, AgentProtocol::Capability::MonitorsConfig);
}

bool GuestAgent::usesSelection() const
{
    return m_capabilities && AgentProtocol::has(*m_capabilities, AgentProtocol::Capability::ClipboardSelection);
}

void GuestAgent::onEvent(const QString &name, const QJsonObject &data)
{
    if (name != u"VSERPORT_CHANGE"_s || data.value("id"_L1).toString() != PortId) {
        return;
    }
    if (!data.value("open"_L1).toBool()) {
        // The agent ended, perhaps in the middle of a message. With a new connection nothing of it
        // is left for the next one.
        m_refused = false;
        disconnectNow();
        tryConnect();
    }
}

void GuestAgent::onReadable()
{
    const Result<ReadResult> received = m_socket.receive(0);
    if (received && received->state == ReadState::Timeout) {
        return;
    }
    if (!received || received->state == ReadState::Closed) {
        disconnectNow();
        m_reconnectTimer.start(ReconnectMs);
        return;
    }
    m_reader.feed(received->data);
    handleSome();
}

void GuestAgent::handleSome()
{
    if (!m_socket.isOpen()) {
        return;
    }
    const QPointer<GuestAgent> self(this);
    int handled = 0;
    while (const std::optional<AgentProtocol::Message> message = m_reader.next()) {
        handle(*message);
        if (!self || !m_socket.isOpen()) {
            return;
        }
        ++handled;
        if (handled == MaxAtOnce) {
            // Nothing more is read until these are done.
            m_readNotifier->setEnabled(false);
            QMetaObject::invokeMethod(this, &GuestAgent::handleSome, Qt::QueuedConnection);
            return;
        }
    }
    m_readNotifier->setEnabled(true);
    if (m_reader.failed()) {
        m_refused = true;
        disconnectNow();
    }
}

void GuestAgent::handle(const AgentProtocol::Message &message)
{
    using AgentProtocol::Type;
    switch (static_cast<Type>(message.type)) {
    case Type::Capabilities: {
        const std::optional<quint64> capabilities = AgentProtocol::parseCapabilities(message.data);
        if (message.skipped || !capabilities) {
            return;
        }
        const bool asked = !message.data.startsWith(QByteArray(4, '\0'));
        if (asked) {
            if (!m_beginTimer.isValid() || m_beginTimer.hasExpired(BeginPeriodMs)) {
                m_beginTimer.start();
                m_begins = 0;
            }
            ++m_begins;
            if (m_begins > MaxBegins) {
                m_refused = true;
                disconnectNow();
                return;
            }
            // It has just started and knows nothing of what was offered or asked before.
            m_offer.reset();
            m_requested.reset();
            m_openRequests = 0;
            setCapabilities(std::nullopt);
            send(AgentProtocol::capabilities(false));
        }
        if (!m_capabilities) {
            if (AgentProtocol::has(*capabilities, AgentProtocol::Capability::MaxClipboard)) {
                send(AgentProtocol::maxClipboard());
            }
            setCapabilities(capabilities);
        }
        return;
    }
    case Type::Clipboard:
    case Type::ClipboardGrab:
    case Type::ClipboardRequest:
    case Type::ClipboardRelease:
        if (hasClipboard()) {
            handleClipboard(message);
        }
        return;
    case Type::FileStatus:
        if (const std::optional<AgentProtocol::FileStatus> status = AgentProtocol::parseFileStatus(message.data); status && !message.skipped) {
            Q_EMIT fileStatus(status->id, status->result);
        }
        return;
    default:
        return;
    }
}

void GuestAgent::handleClipboard(const AgentProtocol::Message &message)
{
    using AgentProtocol::Type;
    const auto type = static_cast<Type>(message.type);
    if (message.skipped) {
        if (type == Type::Clipboard && isLastAnswer() && std::exchange(m_requested, std::nullopt)) {
            Q_EMIT failed();
        }
        return;
    }
    const std::optional<QByteArrayView> part = AgentProtocol::clipboardPart(message.data, usesSelection());
    if (!part) {
        return;
    }
    switch (type) {
    case Type::ClipboardGrab:
        m_offer.reset();
        m_requested.reset();
        Q_EMIT offered(AgentProtocol::offers(*part, AgentProtocol::Utf8Text), AgentProtocol::offers(*part, AgentProtocol::PngPicture));
        return;
    case Type::ClipboardRequest:
        answerRequest(AgentProtocol::requestedType(*part).value_or(AgentProtocol::NoData));
        return;
    case Type::Clipboard: {
        if (!isLastAnswer()) {
            // To an earlier question, from before the guest copied something else.
            return;
        }
        const std::optional<quint32> asked = std::exchange(m_requested, std::nullopt);
        if (asked == AgentProtocol::Utf8Text) {
            if (const std::optional<QString> text = AgentProtocol::receivedText(*part)) {
                Q_EMIT textReceived(*text);
                return;
            }
        } else if (asked == AgentProtocol::PngPicture) {
            if (const std::optional<QByteArray> picture = AgentProtocol::receivedPicture(*part)) {
                Q_EMIT pictureReceived(*picture);
                return;
            }
        }
        if (asked) {
            Q_EMIT failed();
        }
        return;
    }
    default:
        return;
    }
}

void GuestAgent::answerRequest(quint32 type)
{
    std::optional<QByteArray> data;
    if (m_offer && type == AgentProtocol::Utf8Text) {
        data = m_offer->text;
    } else if (m_offer && type == AgentProtocol::PngPicture && m_offer->picture) {
        if (m_offer->png.isNull()) {
            // Reading the clipboard can change what is offered.
            const PictureSource source = m_offer->picture;
            const QByteArray picture = source();
            if (m_offer) {
                m_offer->png = picture.isEmpty() || picture.size() > AgentProtocol::MaxPicture ? QByteArray("") : picture;
            }
        }
        // A second large one beside the first would be too much. The program in the guest can ask again.
        if (m_offer && !m_offer->png.isEmpty() && m_output.size() + m_offer->png.size() <= MaxOutput - AgentProtocol::MaxText) {
            data = m_offer->png;
        }
    }
    send(AgentProtocol::clipboardData(usesSelection(), type, data));
}

bool GuestAgent::offer(const QString &text, PictureSource picture)
{
    if (!hasClipboard()) {
        return true;
    }
    Offer offer{std::nullopt, std::move(picture)};
    bool fits = true;
    QList<quint32> types;
    if (!text.isEmpty()) {
        offer.text = AgentProtocol::textForGuest(text, isWindows());
        fits = offer.text.has_value();
        if (fits) {
            types.append(AgentProtocol::Utf8Text);
        }
    }
    if (offer.picture) {
        types.append(AgentProtocol::PngPicture);
    }
    if (types.isEmpty()) {
        withdraw();
        return fits;
    }
    m_requested.reset();
    m_offer = std::move(offer);
    send(AgentProtocol::grab(usesSelection(), types));
    return fits;
}

void GuestAgent::withdraw()
{
    if (m_offer) {
        m_offer.reset();
        send(AgentProtocol::release(usesSelection()));
    }
}

void GuestAgent::request(quint32 type)
{
    if (hasClipboard()) {
        if (!m_requestTimer.isValid() || m_requestTimer.hasExpired(ForgetRequestMs)) {
            m_openRequests = 0;
        }
        m_requestTimer.start();
        ++m_openRequests;
        m_requested = type;
        send(AgentProtocol::request(usesSelection(), type));
    }
}

bool GuestAgent::isLastAnswer()
{
    m_openRequests = std::max(0, m_openRequests - 1);
    return m_openRequests == 0;
}

void GuestAgent::requestText()
{
    request(AgentProtocol::Utf8Text);
}

void GuestAgent::requestPicture()
{
    request(AgentProtocol::PngPicture);
}

bool GuestAgent::hasFiles() const
{
    return m_capabilities && !AgentProtocol::has(*m_capabilities, AgentProtocol::Capability::FilesDisabled);
}

bool GuestAgent::isWindows() const
{
    return AgentProtocol::has(m_capabilities.value_or(0), AgentProtocol::Capability::LineEndCrLf);
}

quint32 GuestAgent::startFile(const QString &name, qint64 size)
{
    ++m_lastFile;
    send(AgentProtocol::fileStart(m_lastFile, AgentProtocol::fileNameForGuest(name, isWindows()), size));
    return m_lastFile;
}

void GuestAgent::sendFileData(quint32 id, QByteArrayView data)
{
    send(AgentProtocol::fileData(id, data));
}

void GuestAgent::cancelFile(quint32 id)
{
    send(AgentProtocol::cancelFile(id));
}

void GuestAgent::setMonitor(int console, const QSize &size)
{
    m_monitors.insert(console, size);
    if (!hasMonitors()) {
        return;
    }
    // Next to each other, as the guest places them.
    QList<QRect> monitors;
    int left = 0;
    const int last = std::ranges::max(m_monitors.keys());
    for (int i = 0; i <= last; ++i) {
        const QSize one = m_monitors.value(i);
        monitors.append(QRect(QPoint(left, 0), one));
        left += one.isEmpty() ? 0 : one.width();
    }
    send(AgentProtocol::monitors(monitors));
}

void GuestAgent::send(const QByteArray &data)
{
    if (!m_socket.isOpen()) {
        return;
    }
    if (m_output.size() + data.size() > MaxOutput) {
        // A guest that asks and asks, and never reads.
        m_refused = true;
        disconnectNow();
        return;
    }
    m_output.append(data);
    onWritable();
}

void GuestAgent::onWritable()
{
    const bool waited = !m_output.isEmpty();
    while (!m_output.isEmpty()) {
        const ssize_t sent = ::send(m_socket.descriptor(), m_output.constData(), static_cast<std::size_t>(m_output.size()), MSG_DONTWAIT | MSG_NOSIGNAL);
        if (sent <= 0) {
            if (sent < 0 && errno == EINTR) {
                continue;
            }
            // Anything but a full buffer shows up when reading.
            break;
        }
        m_output.remove(0, sent);
    }
    if (m_writeNotifier) {
        m_writeNotifier->setEnabled(!m_output.isEmpty());
    }
    if (waited && m_output.isEmpty()) {
        Q_EMIT drained();
    }
}

} // namespace PlasmaVm
