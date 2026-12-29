// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// plasma-vm-switch: the switch of one internal network.
//
// Virtual machines connect to its socket with QEMU's stream backend. With --tap a TAP interface
// of this computer, which has to exist already, takes part too (host-only network). systemd starts
// it with the first virtual machine of the network and ends it after the last one.

#include "switch/frameswitch.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <linux/if_tun.h>
#include <map>
#include <net/if.h>
#include <optional>
#include <poll.h>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace PlasmaVm;

namespace
{

constexpr int ExitUsage = 64;
constexpr int ExitCannotStart = 70;

void say(const std::string &text)
{
    const std::string line = "plasma-vm-switch: " + text + '\n';
    (void)std::fputs(line.c_str(), stderr);
}

std::string reason()
{
    return std::strerror(errno); // NOLINT(concurrency-mt-unsafe): the program has one thread
}

/// Owns a file descriptor.
class Descriptor
{
public:
    explicit Descriptor(int fd = -1)
        : m_fd(fd)
    {
    }
    Descriptor(Descriptor &&other) noexcept
        : m_fd(std::exchange(other.m_fd, -1))
    {
    }
    Descriptor &operator=(Descriptor &&other) noexcept
    {
        std::swap(m_fd, other.m_fd);
        return *this;
    }
    Descriptor(const Descriptor &) = delete;
    Descriptor &operator=(const Descriptor &) = delete;
    ~Descriptor()
    {
        if (m_fd >= 0) {
            ::close(m_fd);
        }
    }
    [[nodiscard]] int get() const
    {
        return m_fd;
    }
    [[nodiscard]] bool isValid() const
    {
        return m_fd >= 0;
    }

private:
    int m_fd;
};

bool fillAddress(sockaddr_un *address, std::string_view path)
{
    address->sun_family = AF_UNIX;
    const std::span<char> room(address->sun_path);
    if (path.empty() || path.size() >= room.size()) {
        return false;
    }
    std::ranges::copy(path, room.begin());
    return true;
}

Descriptor listenOn(const std::string &path)
{
    sockaddr_un address{};
    if (!fillAddress(&address, path)) {
        say("the socket path is empty or too long");
        return Descriptor();
    }
    Descriptor listener(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
    if (!listener.isValid()) {
        say("cannot make a socket: " + reason());
        return Descriptor();
    }
    // Left behind by a switch that ended unexpectedly. systemd sees to it that there is only one.
    struct stat existing{};
    if (::lstat(path.c_str(), &existing) == 0 && S_ISSOCK(existing.st_mode)) {
        ::unlink(path.c_str());
    }
    ::umask(077);
    if (::bind(listener.get(), reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0 || ::listen(listener.get(), 16) != 0) {
        say("cannot listen on " + path + ": " + reason());
        return Descriptor();
    }
    return listener;
}

Descriptor openTap(const std::string &name)
{
    // Opening one that does not exist would create it when the user has the right to do so.
    if (name.empty() || name.size() >= IFNAMSIZ || ::if_nametoindex(name.c_str()) == 0) {
        say("there is no interface " + name);
        return Descriptor();
    }
    Descriptor tap(::open("/dev/net/tun", O_RDWR | O_CLOEXEC | O_NONBLOCK));
    if (!tap.isValid()) {
        say("cannot open /dev/net/tun: " + reason());
        return Descriptor();
    }
    ifreq request{};
    std::ranges::copy(name, std::span<char>(request.ifr_name).begin());
    request.ifr_flags = IFF_TAP | IFF_NO_PI;
    if (::ioctl(tap.get(), TUNSETIFF, &request) != 0) {
        say("cannot use the interface " + name + ": " + reason());
        return Descriptor();
    }
    return tap;
}

/// Tells systemd that the socket is there (Type=notify), so that QEMU starts after that.
void notifyReady()
{
    const char *path = std::getenv("NOTIFY_SOCKET"); // NOLINT(concurrency-mt-unsafe): one thread
    if (path == nullptr) {
        return;
    }
    sockaddr_un address{};
    if (!fillAddress(&address, path)) {
        return;
    }
    const std::size_t length = offsetof(sockaddr_un, sun_path) + std::string_view(path).size();
    if (address.sun_path[0] == '@') {
        address.sun_path[0] = '\0';
    }
    const Descriptor socket(::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0));
    if (socket.get() < 0) {
        return;
    }
    constexpr std::string_view Message = "READY=1";
    (void)::sendto(socket.get(), Message.data(), Message.size(), MSG_NOSIGNAL, reinterpret_cast<const sockaddr *>(&address), static_cast<socklen_t>(length));
}

FrameSwitch::Time now()
{
    return std::chrono::duration_cast<FrameSwitch::Time>(std::chrono::steady_clock::now().time_since_epoch());
}

bool wouldBlock()
{
    return errno == EAGAIN || errno == EINTR;
}

/// What VMs ask for with files next to the socket "lab.sock": an empty file "lab.v30" for a card in
/// VLAN 30, and "lab.c" with the number of a card, whose text has the settings of its port. Each gets
/// a socket with ".sock" after that name. A switch that starts again finds the files and knows them.
class PortRequests
{
public:
    struct Request {
        PortSettings settings;
        /// 0 for a VLAN.
        std::uint64_t card = 0;
    };

    explicit PortRequests(const std::string &socketPath)
        : m_base(socketPath.ends_with(".sock") ? socketPath.substr(0, socketPath.size() - 5) : socketPath)
        , m_watch(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK))
    {
        const std::filesystem::path base(m_base);
        m_folder = base.has_parent_path() ? base.parent_path() : std::filesystem::path(".");
        m_prefix = base.filename().string() + '.';
        if (!m_watch.isValid() || ::inotify_add_watch(m_watch.get(), m_folder.c_str(), IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_MOVED_TO) < 0) {
            say("cannot watch " + m_folder.string() + ": " + reason());
        }
    }

    [[nodiscard]] int descriptor() const
    {
        return m_watch.get();
    }

    [[nodiscard]] std::string socketPath(const std::string &name) const
    {
        return m_base + '.' + name + ".sock";
    }

    /// All that is asked for now, by the part of the name after that of the network.
    [[nodiscard]] std::map<std::string, Request> read()
    {
        // What the messages say does not matter, only that something changed.
        std::array<std::byte, 4096> messages{};
        while (::read(m_watch.get(), messages.data(), messages.size()) > 0) {
        }
        std::map<std::string, Request> requests;
        std::error_code error;
        for (std::filesystem::directory_iterator entry(m_folder, error); !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
            const std::string file = entry->path().filename().string();
            if (!file.starts_with(m_prefix)) {
                continue;
            }
            const std::string name = file.substr(m_prefix.size());
            const std::string_view number = std::string_view(name).substr(std::min<std::size_t>(1, name.size()));
            if (name.starts_with('v')) {
                // "v030" is not a name that the application makes, and would be a second one for VLAN 30.
                if (const auto vlans = parseVlans(number); vlans && vlans->count() == 1 && vlansText(*vlans) == number) {
                    Request request;
                    request.settings.kind = PortSettings::Kind::Access;
                    unsigned vlan = 1;
                    while (!vlans->test(vlan)) {
                        ++vlan;
                    }
                    request.settings.vlan = vlan;
                    requests.emplace(name, request);
                }
            } else if (name.starts_with('c')) {
                if (const std::optional<std::uint64_t> card = parseCard(number)) {
                    requests.emplace(name, Request{readSettings(entry->path()), *card});
                }
            }
        }
        return requests;
    }

private:
    static PortSettings readSettings(const std::filesystem::path &path)
    {
        // Longer than a list of all VLANs.
        std::string text(64UL * 1024, '\0');
        std::ifstream file(path, std::ios::binary);
        file.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(file.gcount()));
        if (const std::optional<PortSettings> settings = PortSettings::parse(text)) {
            return *settings;
        }
        PortSettings silent;
        silent.kind = PortSettings::Kind::Silent;
        return silent;
    }

    std::string m_base;
    std::filesystem::path m_folder;
    std::string m_prefix;
    Descriptor m_watch;
};

class Program
{
public:
    Program(Descriptor listener, PortRequests requests, Descriptor signals)
        : m_requests(std::move(requests))
        , m_counters(listenOn(m_requests.socketPath(CountersName)))
        , m_signals(std::move(signals))
        , m_switch(std::random_device{}())
        , m_buffer(256UL * 1024)
    {
        // The socket for cards that get everything has no name of its own.
        m_listeners.emplace(std::string(), Listener{std::move(listener), {}});
        updateListeners();
    }

    void setTap(Descriptor tap)
    {
        if (const std::optional<int> port = m_switch.addPort(FrameSwitch::PortKind::Frames)) {
            m_tapPort = *port;
            m_connections.emplace(*port, std::move(tap));
        }
    }

    int run()
    {
        while (true) {
            std::vector<pollfd> wanted{{m_signals.get(), POLLIN, 0}, {m_requests.descriptor(), POLLIN, 0}, {m_counters.get(), POLLIN, 0}};
            const std::size_t firstListener = wanted.size();
            std::vector<std::string> listeners;
            for (const auto &[name, listener] : m_listeners) {
                wanted.push_back({listener.socket.get(), POLLIN, 0});
                listeners.push_back(name);
            }
            const std::size_t firstPort = wanted.size();
            std::vector<int> ports;
            for (const auto &[port, connection] : m_connections) {
                const bool waiting = !m_switch.pending(port).empty();
                wanted.push_back({connection.get(), static_cast<short>(waiting ? POLLIN + POLLOUT : POLLIN), 0});
                ports.push_back(port);
            }
            if (!wait(wanted)) {
                if (errno == EINTR) {
                    continue;
                }
                say("cannot wait for the network: " + reason());
                return ExitCannotStart;
            }
            if (wanted.at(0).revents != 0) {
                return 0;
            }
            for (std::size_t i = 0; i < ports.size(); ++i) {
                const pollfd &connection = wanted.at(firstPort + i);
                if (connection.revents != 0 && !readFrom(ports.at(i), connection.fd)) {
                    close(ports.at(i));
                }
            }
            m_switch.advance(now());
            // Sending right away saves a round for most frames.
            for (const int port : ports) {
                if (const auto found = m_connections.find(port); found != m_connections.end() && !writeTo(port, found->second.get())) {
                    close(port);
                }
            }
            for (std::size_t i = 0; i < listeners.size(); ++i) {
                if (wanted.at(firstListener + i).revents != 0) {
                    accept(listeners.at(i));
                }
            }
            if (wanted.at(1).revents != 0) {
                updateListeners();
            }
            if (wanted.at(2).revents != 0) {
                tellCounters();
            }
        }
    }

    /// The sockets that were asked for are of no use without this program.
    void removeSockets() const
    {
        ::unlink(m_requests.socketPath(CountersName).c_str());
        for (const auto &[name, listener] : m_listeners) {
            if (!name.empty()) {
                ::unlink(m_requests.socketPath(name).c_str());
            }
        }
    }

private:
    struct Listener {
        Descriptor socket;
        PortRequests::Request request;
    };

    /// Until something happens, or a frame on a slow cable is due. False with the reason in errno.
    [[nodiscard]] bool wait(std::vector<pollfd> &wanted) const
    {
        timespec limit{};
        const std::optional<FrameSwitch::Time> due = m_switch.nextDue();
        if (due) {
            const FrameSwitch::Time left = std::max(*due - now(), FrameSwitch::Time::zero());
            const auto seconds = std::chrono::floor<std::chrono::seconds>(left);
            limit.tv_sec = static_cast<time_t>(seconds.count());
            limit.tv_nsec = static_cast<long>((left - seconds).count());
        }
        return ::ppoll(wanted.data(), wanted.size(), due ? &limit : nullptr, nullptr) >= 0;
    }

    void updateListeners()
    {
        const std::map<std::string, PortRequests::Request> requests = m_requests.read();
        std::erase_if(m_listeners, [this, &requests](const auto &entry) {
            const bool gone = !entry.first.empty() && !requests.contains(entry.first);
            if (gone) {
                ::unlink(m_requests.socketPath(entry.first).c_str());
            }
            return gone;
        });
        for (const auto &[name, request] : requests) {
            if (const auto known = m_listeners.find(name); known != m_listeners.end()) {
                if (known->second.request.settings != request.settings) {
                    known->second.request = request;
                    if (const auto port = m_cards.find(request.card); port != m_cards.end()) {
                        m_switch.setPortSettings(port->second, request.settings);
                    }
                }
                continue;
            }
            if (m_listeners.size() > MaxRequests) {
                say("too many VLANs and cards");
                return;
            }
            if (Descriptor listener = listenOn(m_requests.socketPath(name)); listener.isValid()) {
                m_listeners.emplace(name, Listener{std::move(listener), request});
            }
        }
    }

    /// Whoever connects gets the bytes of all cards since they were connected, and the connection ends. A
    /// line for each card: its number, bytes from the guest, bytes to the guest.
    void tellCounters()
    {
        const Descriptor connection(::accept4(m_counters.get(), nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK));
        if (!connection.isValid()) {
            return;
        }
        std::string text;
        for (const auto &[card, port] : m_cards) {
            const FrameSwitch::Traffic traffic = m_switch.traffic(port);
            text += std::format("{:012x} {} {}\n", card, traffic.fromGuest, traffic.toGuest);
        }
        // It fits in the buffer of a new connection.
        (void)::send(connection.get(), text.data(), text.size(), MSG_NOSIGNAL);
    }

    void accept(const std::string &name)
    {
        const Listener &listener = m_listeners.at(name);
        Descriptor connection(::accept4(listener.socket.get(), nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK));
        if (!connection.isValid()) {
            return;
        }
        const std::uint64_t card = listener.request.card;
        // A card has one cable. The old connection is of a QEMU that is gone or tries again.
        if (const auto old = m_cards.find(card); card != 0 && old != m_cards.end()) {
            close(old->second);
        }
        const std::optional<int> port = m_switch.addPort(FrameSwitch::PortKind::Stream, listener.request.settings, card);
        if (!port) {
            say("all ports are in use");
            return;
        }
        if (card != 0) {
            m_cards.emplace(card, *port);
        }
        m_connections.emplace(*port, std::move(connection));
    }

    void close(int port)
    {
        if (port == m_tapPort) {
            say("the interface of this computer is gone");
        }
        m_connections.erase(port);
        std::erase_if(m_cards, [port](const auto &entry) {
            return entry.second == port;
        });
        m_switch.removePort(port);
    }

    bool readFrom(int port, int fd)
    {
        // One frame at a time from the interface, so a few of them for each round.
        const int rounds = port == m_tapPort ? 32 : 1;
        for (int i = 0; i < rounds; ++i) {
            const ssize_t count = ::read(fd, m_buffer.data(), m_buffer.size());
            if (count < 0) {
                return wouldBlock();
            }
            if (count == 0) {
                return false;
            }
            const FrameSwitch::Bytes data = FrameSwitch::Bytes(m_buffer).first(static_cast<std::size_t>(count));
            if (port == m_tapPort) {
                m_switch.receiveFrame(port, data, now());
            } else if (!m_switch.receive(port, data, now())) {
                say("a connection sent something else than frames and is closed");
                return false;
            }
        }
        return true;
    }

    bool writeTo(int port, int fd)
    {
        while (true) {
            const FrameSwitch::Bytes data = m_switch.pending(port);
            if (data.empty()) {
                return true;
            }
            if (port == m_tapPort) {
                // A frame the interface does not take, for example because it is down, is lost.
                if (::write(fd, data.data(), data.size()) < 0 && wouldBlock()) {
                    return true;
                }
                m_switch.consume(port, data.size());
                continue;
            }
            const ssize_t count = ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
            if (count < 0) {
                return wouldBlock();
            }
            m_switch.consume(port, static_cast<std::size_t>(count));
        }
    }

    /// Well below the number of files that a program may have open.
    static constexpr std::size_t MaxRequests = 512;

    /// By the name of the request.
    std::map<std::string, Listener> m_listeners;
    /// The ports of the cards that are connected.
    std::map<std::uint64_t, int> m_cards;
    PortRequests m_requests;
    static constexpr const char *CountersName = "counters";
    Descriptor m_counters;
    Descriptor m_signals;
    FrameSwitch m_switch;
    std::map<int, Descriptor> m_connections;
    std::vector<std::uint8_t> m_buffer;
    int m_tapPort = -1;
};

Descriptor endSignals()
{
    sigset_t signals;
    ::sigemptyset(&signals);
    ::sigaddset(&signals, SIGTERM);
    ::sigaddset(&signals, SIGINT);
    ::sigprocmask(SIG_BLOCK, &signals, nullptr); // NOLINT(concurrency-mt-unsafe): one thread
    return Descriptor(::signalfd(-1, &signals, SFD_CLOEXEC | SFD_NONBLOCK));
}

} // namespace

int main(int argc, char **argv)
{
    const std::vector<std::string> arguments(argv, argv + argc);
    const bool withTap = arguments.size() == 4 && arguments.at(2) == "--tap";
    if (arguments.size() != 2 && !withTap) {
        say("usage: plasma-vm-switch <socket> [--tap <interface>]");
        return ExitUsage;
    }
    Descriptor signals = endSignals();
    Descriptor tap;
    if (withTap) {
        tap = openTap(arguments.at(3));
        if (!tap.isValid()) {
            return ExitCannotStart;
        }
    }
    Descriptor listener = listenOn(arguments.at(1));
    if (!listener.isValid() || !signals.isValid()) {
        return ExitCannotStart;
    }
    Program program(std::move(listener), PortRequests(arguments.at(1)), std::move(signals));
    if (withTap) {
        program.setTap(std::move(tap));
    }
    notifyReady();
    const int result = program.run();
    program.removeSockets();
    ::unlink(arguments.at(1).c_str());
    return result;
}
