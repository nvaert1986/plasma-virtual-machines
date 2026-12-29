// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "console.h"

#include "util/unixsocket.h"

#include <KLocalizedString>

#include <QLockFile>

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

/// Ctrl+], the customary escape of serial consoles.
constexpr char EscapeByte = 0x1d;

volatile std::sig_atomic_t stopRequested = 0;

void onSignal(int)
{
    stopRequested = 1;
}

/// Whether poll() reported data, a closed peer or an error; all three need a read().
bool isReadable(const pollfd &entry)
{
    constexpr auto Mask = static_cast<unsigned int>(POLLIN | POLLHUP | POLLERR);
    return (static_cast<unsigned int>(entry.revents) & Mask) != 0;
}

/// Puts the terminal into raw mode for its lifetime.
class RawTerminal
{
public:
    RawTerminal()
    {
        if (::isatty(STDIN_FILENO) == 0 || ::tcgetattr(STDIN_FILENO, &m_saved) != 0) {
            return;
        }
        termios raw = m_saved;
        ::cfmakeraw(&raw);
        m_active = ::tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
    }

    ~RawTerminal()
    {
        if (m_active) {
            ::tcsetattr(STDIN_FILENO, TCSANOW, &m_saved);
        }
    }

    RawTerminal(const RawTerminal &) = delete;
    RawTerminal &operator=(const RawTerminal &) = delete;

private:
    termios m_saved{};
    bool m_active = false;
};

/// Installs handlers that make the main loop end, and restores the old ones afterwards.
class SignalGuard
{
public:
    SignalGuard()
    {
        struct sigaction action {};
        action.sa_handler = onSignal;
        ::sigemptyset(&action.sa_mask);
        for (std::size_t i = 0; i < Signals.size(); ++i) {
            ::sigaction(Signals.at(i), &action, &m_previous.at(i));
        }
    }

    ~SignalGuard()
    {
        for (std::size_t i = 0; i < Signals.size(); ++i) {
            ::sigaction(Signals.at(i), &m_previous.at(i), nullptr);
        }
    }

    SignalGuard(const SignalGuard &) = delete;
    SignalGuard &operator=(const SignalGuard &) = delete;

private:
    // SIGPIPE is included: its default action would end the process with the terminal
    // still in raw mode when the VM stops while something is being typed.
    static constexpr std::array<int, 5> Signals{SIGTERM, SIGHUP, SIGINT, SIGQUIT, SIGPIPE};
    std::array<struct sigaction, 5> m_previous{};
};

/// Writes everything, waiting while the receiver is busy. A receiver that takes nothing
/// for a second (a halted guest) loses the rest, so that the console stays usable and
/// can still be left. Returns false when the receiver is gone.
bool writeAll(int descriptor, const char *data, ssize_t size)
{
    ssize_t written = 0;
    while (written < size) {
        pollfd entry{};
        entry.fd = descriptor;
        entry.events = POLLOUT;
        const int ready = ::poll(&entry, 1, 1000);
        if (stopRequested != 0) {
            return false;
        }
        if (ready == 0) {
            return true;
        }
        const ssize_t count = ::write(descriptor, data + written, static_cast<std::size_t>(size - written));
        if (count > 0) {
            written += count;
        } else if (count < 0 && errno != EINTR && errno != EAGAIN) {
            return false;
        }
    }
    return true;
}

} // namespace

Status runConsole(const QString &socketPath)
{
    // QEMU serves one client per serial port and gives no sign to a second one, so the
    // tool's own clients are kept apart with a lock (SER-4).
    QLockFile lock(socketPath + u".lock"_s);
    lock.setStaleLockTime(std::chrono::milliseconds(0));
    if (!lock.tryLock(std::chrono::milliseconds(0))) {
        return fail(ErrorCode::WrongState, i18n("This serial port is already in use by another console."));
    }

    Result<UnixSocket> socket = UnixSocket::connectTo(socketPath, 3000);
    if (!socket) {
        return fail(socket.error());
    }

    const bool interactive = ::isatty(STDIN_FILENO) != 0;
    if (interactive) {
        const QByteArray hint = i18n("Connected. Press Ctrl+] to leave; the virtual machine keeps running.").toLocal8Bit() + "\r\n";
        writeAll(STDERR_FILENO, hint.constData(), hint.size());
    }

    stopRequested = 0;
    const SignalGuard signalGuard;
    const RawTerminal rawTerminal;

    std::array<char, 4096> buffer{};
    bool inputOpen = true;
    Status outcome;
    while (stopRequested == 0) {
        std::array<pollfd, 2> entries{};
        entries.at(0).fd = socket->descriptor();
        entries.at(0).events = POLLIN;
        // A negative descriptor makes poll ignore the entry once input has ended.
        entries.at(1).fd = inputOpen ? STDIN_FILENO : -1;
        entries.at(1).events = POLLIN;
        const int ready = ::poll(entries.data(), entries.size(), -1);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            outcome = fail(ErrorCode::Io, i18n("The console connection failed."));
            break;
        }

        if (isReadable(entries.at(0))) {
            const ssize_t count = ::read(socket->descriptor(), buffer.data(), buffer.size());
            if (count == 0 || (count < 0 && errno != EINTR && errno != EAGAIN)) {
                // The VM closed the port, which is what happens when it stops.
                break;
            }
            if (count > 0 && !writeAll(STDOUT_FILENO, buffer.data(), count)) {
                break;
            }
        }
        if (inputOpen && isReadable(entries.at(1))) {
            const ssize_t count = ::read(STDIN_FILENO, buffer.data(), buffer.size());
            if (count == 0) {
                // End of piped input: keep showing output until the port closes.
                inputOpen = false;
                continue;
            }
            if (count < 0) {
                if (errno == EINTR || errno == EAGAIN) {
                    continue;
                }
                break;
            }
            ssize_t usable = count;
            bool escape = false;
            if (interactive) {
                for (ssize_t i = 0; i < count; ++i) {
                    if (buffer.at(static_cast<std::size_t>(i)) == EscapeByte) {
                        usable = i;
                        escape = true;
                        break;
                    }
                }
            }
            if (usable > 0 && !writeAll(socket->descriptor(), buffer.data(), usable)) {
                break;
            }
            if (escape) {
                break;
            }
        }
    }
    return outcome;
}

} // namespace PlasmaVm::Cli
