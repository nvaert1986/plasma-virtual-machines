// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "launcher/agentrelay.h"

#include "launcher/agentstream.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <poll.h>
#include <span>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace PlasmaVm
{

namespace
{

using Clock = std::chrono::steady_clock;

/// More than this does not wait for a side that does not read; the other side then waits too.
constexpr std::size_t MaxWaiting = std::size_t{64} * 1024;
/// A guest that said nothing for so long is not in the middle of a message: its agent was ended.
constexpr std::chrono::seconds Silence{1};

/// A connection with what still has to be sent to it.
class Connection
{
public:
    Connection() = default;
    explicit Connection(int file)
        : m_file(file)
    {
    }
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;
    Connection(Connection &&) = delete;
    Connection &operator=(Connection &&) = delete;
    ~Connection()
    {
        close();
    }

    [[nodiscard]] int file() const
    {
        return m_file;
    }
    [[nodiscard]] bool isOpen() const
    {
        return m_file >= 0;
    }
    [[nodiscard]] bool hasRoom() const
    {
        return m_waiting.size() < MaxWaiting;
    }
    void open(int file)
    {
        close();
        m_file = file;
    }
    void close()
    {
        if (m_file >= 0) {
            ::close(std::exchange(m_file, -1));
        }
        m_waiting.clear();
    }
    void send(std::span<const std::uint8_t> data)
    {
        m_waiting.insert(m_waiting.end(), data.begin(), data.end());
    }
    /// What to wait for; @p wanted tells whether there is room for what it says.
    [[nodiscard]] pollfd events(bool wanted) const
    {
        const unsigned events = (wanted ? unsigned{POLLIN} : 0U) | (m_waiting.empty() ? 0U : unsigned{POLLOUT});
        return {m_file, static_cast<short>(events), 0};
    }
    /// Sends what the other side takes. False when it is gone.
    [[nodiscard]] bool flush()
    {
        if (m_file < 0 || m_waiting.empty()) {
            return true;
        }
        const ssize_t sent = ::send(m_file, m_waiting.data(), m_waiting.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
        if (sent < 0) {
            return errno == EAGAIN || errno == EINTR;
        }
        m_waiting.erase(m_waiting.begin(), m_waiting.begin() + sent);
        return true;
    }
    /// Reads into @p buffer. False when the other side is gone.
    [[nodiscard]] bool read(std::span<std::uint8_t> buffer, std::span<const std::uint8_t> &data) const
    {
        const ssize_t count = ::recv(m_file, buffer.data(), buffer.size(), MSG_DONTWAIT);
        data = buffer.first(count > 0 ? static_cast<std::size_t>(count) : 0);
        return count > 0 || (count < 0 && (errno == EAGAIN || errno == EINTR));
    }

private:
    int m_file = -1;
    std::vector<std::uint8_t> m_waiting;
};

int listenOn(const char *path)
{
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const std::span<char> room(address.sun_path);
    const std::size_t length = std::strlen(path);
    if (length == 0 || length >= room.size()) {
        errno = ENAMETOOLONG;
        return -1;
    }
    std::ranges::copy(std::span(path, length), room.begin());
    const int file = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (file < 0) {
        return -1;
    }
    // One of an earlier run that did not end well.
    ::unlink(path);
    if (::bind(file, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0 || ::listen(file, 4) != 0) {
        ::close(file);
        return -1;
    }
    return file;
}

int acceptFrom(int listener)
{
    return ::accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
}

class Relay
{
public:
    Relay(int vm, int listener)
        : m_vm(vm)
        , m_listener(listener)
    {
    }

    void run()
    {
        while (step()) { }
    }

private:
    /// Waits for something to happen and handles it. False when QEMU has ended.
    [[nodiscard]] bool step()
    {
        if (!m_application.isOpen()) {
            finishMessage();
        }
        const bool wantsApplication = !m_application.isOpen() && m_toVm.isBetweenMessages();
        std::array<pollfd, 3> files{m_vm.events(m_application.hasRoom()),
                                    m_application.events(m_vm.hasRoom()),
                                    pollfd{wantsApplication ? m_listener.file() : -1, POLLIN, 0}};
        if (::poll(files.data(), files.size(), -1) < 0) {
            return errno == EINTR;
        }
        if (files[2].revents != 0) {
            welcome();
        }
        if (isGone(files[1]) || !handleApplication(files[1])) {
            m_application.close();
        }
        return !isGone(files[0]) && handleVm(files[0]);
    }

    /// The other side has hung up, and there is nothing left to read or no room to read it to.
    [[nodiscard]] static bool isGone(const pollfd &file)
    {
        const auto events = static_cast<unsigned>(file.revents);
        return (events & unsigned{POLLHUP | POLLERR | POLLNVAL}) != 0 && (events & unsigned{POLLIN}) == 0;
    }

    void welcome()
    {
        const int file = acceptFrom(m_listener.file());
        if (file < 0) {
            return;
        }
        m_application.open(file);
        if (Clock::now() - m_lastWord > Silence) {
            m_fromVm.reset();
        }
        m_forwards = m_fromVm.isBetweenMessages();
    }

    /// Ends the message that the application was sending when it went away. The agent would otherwise
    /// take the beginning of the next one for the rest of it.
    void finishMessage()
    {
        while (m_vm.hasRoom() && !m_toVm.isBetweenMessages()) {
            const std::vector<std::uint8_t> rest = m_toVm.completion();
            m_toVm.receive(rest);
            m_vm.send(rest);
        }
    }

    [[nodiscard]] bool handleApplication(const pollfd &file)
    {
        const auto events = static_cast<unsigned>(file.revents);
        if ((events & unsigned{POLLOUT}) != 0 && !m_application.flush()) {
            return false;
        }
        if ((events & unsigned{POLLIN}) == 0) {
            return true;
        }
        std::span<const std::uint8_t> data;
        const bool there = m_application.read(m_buffer, data);
        m_toVm.receive(data);
        m_vm.send(data);
        return there;
    }

    [[nodiscard]] bool handleVm(const pollfd &file)
    {
        const auto events = static_cast<unsigned>(file.revents);
        if ((events & unsigned{POLLOUT}) != 0 && !m_vm.flush()) {
            return false;
        }
        if ((events & unsigned{POLLIN}) == 0) {
            return true;
        }
        std::span<const std::uint8_t> data;
        const bool there = m_vm.read(m_buffer, data);
        const Clock::time_point now = Clock::now();
        if (now - m_lastWord > Silence) {
            m_fromVm.reset();
        }
        m_lastWord = now;
        // The application came in the middle of a message: it gets the next one.
        while (m_application.isOpen() && !m_forwards && !data.empty()) {
            m_fromVm.receive(data.first(1));
            data = data.subspan(1);
            m_forwards = m_fromVm.isBetweenMessages();
        }
        m_fromVm.receive(data);
        if (m_application.isOpen()) {
            m_application.send(data);
        }
        return there;
    }

    Connection m_vm;
    Connection m_listener;
    Connection m_application;
    AgentStream m_toVm;
    AgentStream m_fromVm;
    Clock::time_point m_lastWord;
    bool m_forwards = false;
    std::array<std::uint8_t, 16384> m_buffer{};
};

} // namespace

int runAgentRelay(const char *vmSocket, const char *applicationSocket)
{
    ::umask(S_IRWXG | S_IRWXO);
    const Connection vmListener(listenOn(vmSocket));
    // This one comes last: when it is there, everything is ready.
    const int listener = vmListener.isOpen() ? listenOn(applicationSocket) : -1;
    if (listener < 0) {
        return 1;
    }
    int vm = -1;
    while (vm < 0) {
        pollfd waiting{vmListener.file(), POLLIN, 0};
        if (::poll(&waiting, 1, -1) < 0 && errno != EINTR) {
            ::close(listener);
            return 1;
        }
        vm = acceptFrom(vmListener.file());
    }
    Relay(vm, listener).run();
    return 0;
}

} // namespace PlasmaVm
