// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/displayclient.h"

#include "host/hostcards.h"
#include "host/hostuse.h"
#include "keyboard/keycodes.h"
#include "lifecycle/runningconfig.h"
#include "qmp/qmpsession.h"

#include <KLocalizedString>

#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QUuid>

#include <algorithm>
#include <array>
#include <cstring>
#include <ranges>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr QLatin1StringView ListenerPath("/org/qemu/Display1/Listener");
constexpr QLatin1StringView ConsoleInterface("org.qemu.Display1.Console");
constexpr QLatin1StringView KeyboardInterface("org.qemu.Display1.Keyboard");
constexpr QLatin1StringView MouseInterface("org.qemu.Display1.Mouse");
constexpr QLatin1StringView PropertiesInterface("org.freedesktop.DBus.Properties");
/// Pause before the listener is registered again after messages that did not fit.
constexpr int RestartDelayMs = 100;
constexpr int CallTimeoutMs = 10000;

/// A file descriptor that closes itself.
class Descriptor
{
public:
    explicit Descriptor(int descriptor)
        : m_descriptor(descriptor)
    {
    }
    ~Descriptor()
    {
        if (m_descriptor >= 0) {
            ::close(m_descriptor);
        }
    }
    Descriptor(Descriptor &&other) noexcept
        : m_descriptor(std::exchange(other.m_descriptor, -1))
    {
    }
    Descriptor(const Descriptor &) = delete;
    Descriptor &operator=(const Descriptor &) = delete;
    Descriptor &operator=(Descriptor &&) = delete;

    [[nodiscard]] int get() const
    {
        return m_descriptor;
    }
    [[nodiscard]] bool valid() const
    {
        return m_descriptor >= 0;
    }

private:
    int m_descriptor;
};

/// Opens a D-Bus connection named @p name and returns the other end of its socket, for QEMU.
/// QtDBus can only connect to an address, hence the short-lived socket file. Connecting does
/// not wait for the D-Bus handshake, which QEMU answers once it has its end.
Result<Descriptor> openPeer(const QString &runtimeDir, const QString &name)
{
    const auto systemError = [] {
        return fail(ErrorCode::Io, i18n("Cannot open a connection to the screen: %1", QString::fromLocal8Bit(std::strerror(errno))));
    };
    const QString path = QDir(runtimeDir).filePath(u"d-"_s + QUuid::createUuid().toString(QUuid::Id128).left(8));
    const QByteArray encoded = QFile::encodeName(path);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (static_cast<std::size_t>(encoded.size()) >= sizeof(address.sun_path)) {
        return fail(ErrorCode::Io, i18n("The path of the runtime directory is too long."));
    }
    std::memcpy(address.sun_path, encoded.constData(), static_cast<std::size_t>(encoded.size()));

    const Descriptor listener(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
    if (!listener.valid() || ::bind(listener.get(), reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0) {
        return systemError();
    }
    if (::listen(listener.get(), 1) != 0) {
        const auto error = systemError();
        ::unlink(encoded.constData());
        return error;
    }
    const QString busAddress = u"unix:path="_s + QString::fromLatin1(encoded.toPercentEncoding("/"));
    const QDBusConnection connection = QDBusConnection::connectToPeer(busAddress, name);
    pollfd waiting{};
    waiting.fd = listener.get();
    waiting.events = POLLIN;
    const bool arrived = ::poll(&waiting, 1, 2000) == 1;
    Descriptor accepted(arrived ? ::accept4(listener.get(), nullptr, nullptr, SOCK_CLOEXEC) : -1);
    ::unlink(encoded.constData());
    if (!accepted.valid()) {
        const QString reason = connection.lastError().message();
        QDBusConnection::disconnectFromPeer(name);
        return fail(ErrorCode::Io, i18n("Cannot open a connection to the screen: %1", reason.isEmpty() ? i18n("no answer") : reason));
    }
    return accepted;
}

QString uniqueName(const QString &purpose)
{
    return u"plasma-vm-"_s + purpose + u'-' + QUuid::createUuid().toString(QUuid::Id128);
}

} // namespace

DisplayClient::DisplayClient(QmpSession *session, QString runtimeDir, QObject *parent)
    : QObject(parent)
    , m_session(session)
    , m_runtimeDir(std::move(runtimeDir))
{
    m_restartTimer.setSingleShot(true);
    m_restartTimer.setInterval(RestartDelayMs);
    connect(&m_restartTimer, &QTimer::timeout, this, [this] {
        stopListener();
        startListener();
    });
    connect(session, &QmpSession::ready, this, &DisplayClient::connectMain);
    connect(session, &QmpSession::disconnected, this, &DisplayClient::disconnectAll);
    if (session->isReady()) {
        connectMain();
    }
}

DisplayClient::DisplayClient(std::shared_ptr<DisplayClient> first, int console, QObject *parent)
    : QObject(parent)
    , m_first(std::move(first))
    , m_console(console)
    , m_session(m_first->m_session)
    , m_runtimeDir(m_first->m_runtimeDir)
    , m_allowSharedMemory(m_first->m_allowSharedMemory)
{
    m_restartTimer.setSingleShot(true);
    m_restartTimer.setInterval(RestartDelayMs);
    connect(&m_restartTimer, &QTimer::timeout, this, [this] {
        stopListener();
        startListener();
    });
    m_first->m_others.append(this);
    connect(m_first.get(), &DisplayClient::connectedChanged, this, [this](bool connected) {
        if (connected) {
            attach();
        } else {
            disconnectAll();
        }
    });
    connect(m_first.get(), &DisplayClient::failed, this, &DisplayClient::failed);
    if (m_first->isConnected()) {
        attach();
    }
}

DisplayClient::~DisplayClient()
{
    if (m_first) {
        m_first->m_others.removeOne(this);
    }
    disconnectAll();
}

std::shared_ptr<DisplayClient> DisplayClient::shared(QmpSession *session, const QString &runtimeDir, int console)
{
    using Key = std::pair<const QmpSession *, int>;
    static QHash<Key, std::weak_ptr<DisplayClient>> clients;
    clients.removeIf([](const auto &entry) {
        return entry.value().expired();
    });
    const Key key(session, console);
    // The session is compared as well: another one can have the address of one that is gone.
    if (std::shared_ptr<DisplayClient> known = clients.value(key).lock(); known && known->m_session == session) {
        return known;
    }
    const auto made =
        console == 0 ? std::make_shared<DisplayClient>(session, runtimeDir) : std::make_shared<DisplayClient>(shared(session, runtimeDir, 0), console);
    clients.insert(key, made);
    return made;
}

void DisplayClient::attach()
{
    disconnectAll();
    m_mainName = m_first->m_mainName;
    finishConnecting();
}

QString DisplayClient::consolePath() const
{
    return u"/org/qemu/Display1/Console_%1"_s.arg(m_console);
}

DisplayClient *DisplayClient::first()
{
    return m_first ? m_first.get() : this;
}

void DisplayClient::plugIn(const QSize &size)
{
    m_monitor = size;
    sendMonitor();
}

void DisplayClient::unplug()
{
    if (isPluggedIn()) {
        m_monitor = {};
        sendMonitor();
    }
}

void DisplayClient::sendMonitor()
{
    if (m_console == 0 && m_monitor.isEmpty()) {
        // The first one always exists. It keeps the size that the guest chose (SCR-27).
        return;
    }
    // At about 96 dots for each inch. The guest puts the screens next to each other by itself.
    const auto millimetres = [](int pixels) {
        return QVariant::fromValue(static_cast<ushort>(pixels * 254 / 960));
    };
    const QSize size = m_monitor.isEmpty() ? QSize(0, 0) : m_monitor;
    send(QString(ConsoleInterface),
         u"SetUIInfo"_s,
         {millimetres(size.width()), millimetres(size.height()), 0, 0, static_cast<uint>(size.width()), static_cast<uint>(size.height())});
}

QList<DisplayClient *> DisplayClient::activeScreens() const
{
    QList<DisplayClient *> active;
    for (DisplayClient *other : m_others) {
        if (other->isPluggedIn() && !other->m_size.isEmpty()) {
            active.append(other);
        }
    }
    std::ranges::sort(active, {}, &DisplayClient::m_console);
    return active;
}

bool DisplayClient::hasSeveralScreens()
{
    return m_pointerAbsolute && !first()->activeScreens().isEmpty();
}

void DisplayClient::sendInput(const QJsonArray &events)
{
    if (m_session) {
        m_session->execute(u"input-send-event"_s, QJsonObject{{u"events"_s, events}}, [](const Result<QJsonValue> &) { });
    }
}

QImage DisplayClient::image() const
{
    return m_listener ? m_listener->frames().image() : QImage();
}

bool DisplayClient::usesSharedMemory() const
{
    return m_listener && m_listener->frames().isShared();
}

void DisplayClient::setSharedMemoryAllowed(bool allowed)
{
    m_allowSharedMemory = allowed;
}

void DisplayClient::setListening(bool listening)
{
    if (m_wanted == listening) {
        return;
    }
    m_wanted = listening;
    if (listening) {
        startListener();
    } else {
        stopListener();
        Q_EMIT frameReplaced();
    }
}

void DisplayClient::connectMain()
{
    disconnectAll();
    if (!m_session) {
        return;
    }
    const QString name = uniqueName(u"main"_s);
    const Result<Descriptor> peer = openPeer(m_runtimeDir, name);
    if (!peer) {
        Q_EMIT failed(peer.error().message);
        return;
    }
    m_mainName = name;
    const std::array<int, 1> descriptors{peer->get()};
    // Both commands are sent in one go; QEMU handles them in order. The name check drops
    // answers that belong to an earlier connection.
    const QPointer<DisplayClient> guard(this);
    const auto finish = [guard, name](const Result<QJsonValue> &reply) {
        if (!guard || guard->m_mainName != name || reply) {
            return;
        }
        guard->disconnectAll();
        Q_EMIT guard->failed(i18n("QEMU does not offer its screen: %1", reply.error().message));
    };
    m_session->execute(u"getfd"_s, QJsonObject{{u"fdname"_s, u"plasma-vm-display"_s}}, finish, CallTimeoutMs, descriptors);
    // A command that cannot be sent is answered at once, which ends this attempt.
    if (!guard || m_mainName != name) {
        return;
    }
    m_session->execute(
        u"add_client"_s,
        QJsonObject{{u"protocol"_s, u"@dbus-display"_s}, {u"fdname"_s, u"plasma-vm-display"_s}},
        [guard, name, finish](const Result<QJsonValue> &reply) {
            finish(reply);
            if (!guard || !reply || guard->m_mainName != name) {
                return;
            }
            guard->finishConnecting();
        },
        CallTimeoutMs);
}

void DisplayClient::disconnectAll()
{
    m_restartTimer.stop();
    const bool hadPicture = !image().isNull();
    stopListener();
    m_keysDown.clear();
    m_buttonsDown.clear();
    if (!m_mainName.isEmpty()) {
        if (m_first) {
            // clang-format off
            QDBusConnection(m_mainName).disconnect(QString(),
                                                   consolePath(),
                                                   QString(PropertiesInterface),
                                                   u"PropertiesChanged"_s,
                                                   this,
                                                   SLOT(onPropertiesChanged(QString,QVariantMap,QStringList)));
            // clang-format on
        } else {
            QDBusConnection::disconnectFromPeer(m_mainName);
        }
        m_mainName.clear();
    }
    if (hadPicture) {
        Q_EMIT frameReplaced();
    }
    if (std::exchange(m_connected, false)) {
        Q_EMIT connectedChanged(false);
    }
}

void DisplayClient::startListener()
{
    if (!m_wanted || !m_connected || m_listener) {
        return;
    }
    const QString name = uniqueName(u"listener"_s);
    const Result<Descriptor> peer = openPeer(m_runtimeDir, name);
    if (!peer) {
        Q_EMIT failed(peer.error().message);
        return;
    }
    m_listenerName = name;
    // The configuration with which it was started, because the present one can say something else already.
    const Result<RunningConfig> running = RunningConfig::load(m_runtimeDir);
    const bool accelerated = running && running->config.video.acceleration;
    m_listener = std::make_unique<DisplayListener>(m_allowSharedMemory,
                                                   accelerated ? HostCards::renderNode(running->config.video, HostCards::renderers(HostUse::thisComputer()))
                                                               : QString());
    connect(m_listener.get(), &DisplayListener::frameReplaced, this, &DisplayClient::frameReplaced);
    connect(m_listener.get(), &DisplayListener::frameUpdated, this, &DisplayClient::frameUpdated);
    connect(m_listener.get(), &DisplayListener::cursorChanged, this, &DisplayClient::cursorChanged);
    connect(m_listener.get(), &DisplayListener::cardUnusable, this, [this] {
        Q_EMIT failed(
            i18n("The picture of the graphics card cannot be used here. The virtual machine goes on. Switch 3D acceleration off in its settings, or choose "
                 "another graphics card."));
    });
    connect(m_listener.get(), &DisplayListener::frameRejected, this, [this] {
        // Without shared memory QEMU does not announce a new resolution; its updates just
        // stop fitting. A new listener gets the complete picture again (SCR-2).
        if (!m_restartTimer.isActive()) {
            m_restartTimer.start();
        }
    });
    // The object must be in place before QEMU has its end and makes its first call.
    QDBusConnection(name).registerObject(QString(ListenerPath), m_listener.get(), QDBusConnection::ExportAdaptors);

    QDBusMessage call = QDBusMessage::createMethodCall(QString(), consolePath(), QString(ConsoleInterface), u"RegisterListener"_s);
    call.setArguments({QVariant::fromValue(QDBusUnixFileDescriptor(peer->get()))});
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection(m_mainName).asyncCall(call, CallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, name](QDBusPendingCallWatcher *finished) {
        finished->deleteLater();
        if (finished->isError() && m_listenerName == name) {
            const QString reason = finished->error().message();
            stopListener();
            Q_EMIT failed(i18n("QEMU does not send its screen: %1", reason));
        }
    });
} // NOLINT(clang-analyzer-cplusplus.NewDeleteLeaks): this object is the watcher's parent

void DisplayClient::stopListener()
{
    if (!m_listener) {
        return;
    }
    QDBusConnection(m_listenerName).unregisterObject(QString(ListenerPath));
    QDBusConnection::disconnectFromPeer(m_listenerName);
    m_listenerName.clear();
    // This may run while the listener handles a message.
    m_listener->disconnect(this);
    m_listener.release()->deleteLater();
}

void DisplayClient::finishConnecting()
{
    // clang-format off
    QDBusConnection(m_mainName).connect(QString(),
                                        consolePath(),
                                        QString(PropertiesInterface),
                                        u"PropertiesChanged"_s,
                                        this,
                                        SLOT(onPropertiesChanged(QString,QVariantMap,QStringList)));
    // clang-format on
    // QEMU accepted the connection, but the D-Bus handshake may still be going on, and only
    // its end tells whether file descriptors can be sent, which RegisterListener needs. The
    // answer to this first question can only arrive after it.
    QDBusMessage call = QDBusMessage::createMethodCall(QString(), consolePath(), QString(PropertiesInterface), u"Get"_s);
    call.setArguments({QString(MouseInterface), u"IsAbsolute"_s});
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection(m_mainName).asyncCall(call, CallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, name = m_mainName](QDBusPendingCallWatcher *finished) {
        finished->deleteLater();
        if (m_mainName != name) {
            return;
        }
        const QDBusPendingReply<QDBusVariant> reply = *finished;
        if (reply.isError()) {
            const QString reason = reply.error().message();
            disconnectAll();
            if (m_first) {
                Q_EMIT failed(i18n("The virtual machine gets this screen at its next start."));
                return;
            }
            Q_EMIT failed(i18n("QEMU does not offer its screen: %1", reason));
            return;
        }
        m_connected = true;
        QDBusMessage size = QDBusMessage::createMethodCall(QString(), consolePath(), QString(PropertiesInterface), u"GetAll"_s);
        size.setArguments({QString(ConsoleInterface)});
        auto *sizeWatcher = new QDBusPendingCallWatcher(QDBusConnection(m_mainName).asyncCall(size, CallTimeoutMs), this);
        connect(sizeWatcher, &QDBusPendingCallWatcher::finished, this, [this, name](QDBusPendingCallWatcher *answered) {
            answered->deleteLater();
            const QDBusPendingReply<QVariantMap> properties = *answered;
            if (m_mainName == name && !properties.isError()) {
                onPropertiesChanged(QString(ConsoleInterface), properties.value(), {});
            }
        });
        sendMonitor();
        onPropertiesChanged(QString(MouseInterface), {{u"IsAbsolute"_s, reply.value().variant()}}, {});
        const QPointer<DisplayClient> guard(this);
        Q_EMIT connectedChanged(true);
        if (guard) {
            startListener();
        }
    });
} // NOLINT(clang-analyzer-cplusplus.NewDeleteLeaks): this object is the watcher's parent

void DisplayClient::onPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated)
{
    Q_UNUSED(invalidated)
    if (interface == ConsoleInterface) {
        m_size = {changed.value(u"Width"_s, m_size.width()).toInt(), changed.value(u"Height"_s, m_size.height()).toInt()};
        return;
    }
    const auto value = changed.constFind(u"IsAbsolute"_s);
    if (interface != MouseInterface || value == changed.cend() || value->toBool() == m_pointerAbsolute) {
        return;
    }
    m_pointerAbsolute = value->toBool();
    Q_EMIT pointerModeChanged(m_pointerAbsolute);
}

void DisplayClient::send(const QString &interface, const QString &method, const QVariantList &arguments)
{
    if (!m_connected) {
        return;
    }
    QDBusMessage call = QDBusMessage::createMethodCall(QString(), consolePath(), interface, method);
    call.setArguments(arguments);
    QDBusConnection(m_mainName).send(call);
}

void DisplayClient::pressKey(uint linuxCode)
{
    if (const std::optional<uint> code = KeyCodes::qemuFromLinux(linuxCode); code && m_connected) {
        m_keysDown.insert(linuxCode);
        send(QString(KeyboardInterface), u"Press"_s, {*code});
    }
}

void DisplayClient::releaseKey(uint linuxCode)
{
    if (const std::optional<uint> code = KeyCodes::qemuFromLinux(linuxCode); code && m_keysDown.remove(linuxCode)) {
        send(QString(KeyboardInterface), u"Release"_s, {*code});
    }
}

void DisplayClient::releaseAll()
{
    const QSet<uint> keys = m_keysDown;
    for (const uint key : keys) {
        releaseKey(key);
    }
    const QSet<uint> buttons = m_buttonsDown;
    for (const uint button : buttons) {
        releaseButton(static_cast<MouseButton>(button));
    }
}

void DisplayClient::sendCombination(const QList<uint> &linuxCodes)
{
    // Keys the user happens to hold would become part of the combination.
    releaseAll();
    for (const uint code : linuxCodes) {
        pressKey(code);
    }
    for (const uint code : linuxCodes | std::views::reverse) {
        releaseKey(code);
    }
}

void DisplayClient::movePointer(const QPoint &position)
{
    if (!m_pointerAbsolute || position.x() < 0 || position.y() < 0) {
        return;
    }
    if (hasSeveralScreens()) {
        // The tablet covers the whole desktop of the guest, and QEMU only knows positions on one screen.
        // Every guest puts its screens from left to right unless the user arranges them otherwise.
        QList<DisplayClient *> screens = first()->activeScreens();
        screens.prepend(first());
        QSize desktop(0, 0);
        int left = 0;
        for (const DisplayClient *screen : std::as_const(screens)) {
            if (screen == this) {
                left = desktop.width();
            }
            // The picture is what the user points at; the size on the bus can arrive a moment later.
            const QSize picture = screen->image().size();
            const QSize size = picture.isEmpty() ? screen->m_size : picture;
            desktop = {desktop.width() + size.width(), std::max(desktop.height(), size.height())};
        }
        static constexpr int AxisMaximum = 0x7fff;
        const auto axis = [](const QString &name, int value, int size) {
            const int scaled = static_cast<int>(static_cast<qint64>(value) * AxisMaximum / std::max(1, size - 1));
            return QJsonObject{{u"type"_s, u"abs"_s}, {u"data"_s, QJsonObject{{u"axis"_s, name}, {u"value"_s, std::min(scaled, AxisMaximum)}}}};
        };
        sendInput({axis(u"x"_s, left + position.x(), desktop.width()), axis(u"y"_s, position.y(), desktop.height())});
    } else {
        send(QString(MouseInterface), u"SetAbsPosition"_s, {static_cast<uint>(position.x()), static_cast<uint>(position.y())});
    }
}

void DisplayClient::moveRelative(const QPoint &distance)
{
    if (!m_pointerAbsolute && !distance.isNull()) {
        send(QString(MouseInterface), u"RelMotion"_s, {distance.x(), distance.y()});
    }
}

void DisplayClient::pressButton(MouseButton button)
{
    m_buttonsDown.insert(static_cast<uint>(button));
    sendButton(button, true);
}

void DisplayClient::releaseButton(MouseButton button)
{
    if (m_buttonsDown.remove(static_cast<uint>(button))) {
        sendButton(button, false);
    }
}

void DisplayClient::sendButton(MouseButton button, bool down)
{
    if (!hasSeveralScreens()) {
        send(QString(MouseInterface), down ? u"Press"_s : u"Release"_s, {static_cast<uint>(button)});
        return;
    }
    // The same way as the positions, so that a click cannot overtake the movement before it.
    static constexpr std::array<QLatin1StringView, 9>
        names{"left"_L1, "middle"_L1, "right"_L1, "wheel-up"_L1, "wheel-down"_L1, "side"_L1, "extra"_L1, "wheel-left"_L1, "wheel-right"_L1};
    const QLatin1StringView name = names.at(static_cast<std::size_t>(button));
    sendInput({QJsonObject{{u"type"_s, u"btn"_s}, {u"data"_s, QJsonObject{{u"button"_s, QString(name)}, {u"down"_s, down}}}}});
}

} // namespace PlasmaVm
