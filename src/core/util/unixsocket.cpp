// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "util/unixsocket.h"

#include "util/paths.h"

#include <KLocalizedString>

#include <QDeadlineTimer>
#include <QFile>
#include <QThread>

#include <array>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// Most descriptors one message may carry. QMP needs one; the margin is for later use.
constexpr std::size_t MaxDescriptors = 8;

QString errnoText(int error)
{
    return QString::fromLocal8Bit(std::strerror(error));
}

/// Waits until the descriptor is ready for @p events. Returns 1 when ready, 0 on
/// timeout and -1 on error.
int waitFor(int descriptor, short events, const QDeadlineTimer &deadline)
{
    for (;;) {
        pollfd entry{};
        entry.fd = descriptor;
        entry.events = events;
        const qint64 remaining = deadline.isForever() ? -1 : deadline.remainingTime();
        const int ready = ::poll(&entry, 1, static_cast<int>(remaining));
        if (ready < 0 && errno == EINTR) {
            continue;
        }
        return ready > 0 ? 1 : ready;
    }
}

} // namespace

UnixSocket::~UnixSocket()
{
    close();
}

UnixSocket::UnixSocket(UnixSocket &&other) noexcept
    : m_descriptor(std::exchange(other.m_descriptor, -1))
{
}

UnixSocket &UnixSocket::operator=(UnixSocket &&other) noexcept
{
    if (this != &other) {
        close();
        m_descriptor = std::exchange(other.m_descriptor, -1);
    }
    return *this;
}

void UnixSocket::close()
{
    if (m_descriptor >= 0) {
        ::close(m_descriptor);
        m_descriptor = -1;
    }
}

UnixSocket UnixSocket::adopt(int descriptor)
{
    return UnixSocket(descriptor);
}

Result<UnixSocket> UnixSocket::connectTo(const QString &path, int timeoutMs)
{
    const QByteArray encoded = QFile::encodeName(path);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (encoded.isEmpty() || static_cast<std::size_t>(encoded.size()) >= sizeof(address.sun_path)) {
        return fail(ErrorCode::Failure, i18n("The socket path %1 is longer than the system allows (%2 bytes).", path, Paths::MaxSocketPathLength));
    }
    std::memcpy(address.sun_path, encoded.constData(), static_cast<std::size_t>(encoded.size()));

    const int descriptor = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (descriptor < 0) {
        return fail(ErrorCode::Io, i18n("Cannot create a socket: %1", errnoText(errno)));
    }
    UnixSocket socket(descriptor);

    const QDeadlineTimer deadline(timeoutMs);
    for (;;) {
        // The address structure is passed through the generic socket address type, as
        // the socket interface requires.
        if (::connect(descriptor, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0) {
            return socket;
        }
        const int error = errno;
        if (error == EINTR) {
            continue;
        }
        if (error == EAGAIN) {
            // The listener's queue is full; it is serving another client.
            if (deadline.hasExpired()) {
                return fail(ErrorCode::Timeout, i18n("%1 is busy with another client.", path));
            }
            QThread::msleep(20);
            continue;
        }
        if (error == ENOENT || error == ECONNREFUSED) {
            return fail(ErrorCode::NotFound, i18n("Nothing is listening on %1.", path));
        }
        return fail(ErrorCode::Io, i18n("Cannot connect to %1: %2", path, errnoText(error)));
    }
}

Status UnixSocket::send(QByteArrayView data, std::span<const int> descriptors, int timeoutMs)
{
    if (!isOpen()) {
        return fail(ErrorCode::Io, i18n("The connection is closed."));
    }
    if (descriptors.size() > MaxDescriptors) {
        return fail(ErrorCode::Failure, i18n("Internal error: too many file descriptors in one message."));
    }
    if (data.isEmpty()) {
        return fail(ErrorCode::Failure, i18n("Internal error: empty message."));
    }

    const QDeadlineTimer deadline(timeoutMs);
    qsizetype sent = 0;
    bool descriptorsPending = !descriptors.empty();
    while (sent < data.size()) {
        iovec part{};
        // sendmsg takes a non-const pointer but does not modify the data.
        part.iov_base = const_cast<char *>(data.constData() + sent);
        part.iov_len = static_cast<std::size_t>(data.size() - sent);

        msghdr message{};
        message.msg_iov = &part;
        message.msg_iovlen = 1;

        alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int) * MaxDescriptors)> control{};
        if (descriptorsPending) {
            const std::size_t payload = sizeof(int) * descriptors.size();
            message.msg_control = control.data();
            message.msg_controllen = CMSG_SPACE(payload);
            cmsghdr *header = CMSG_FIRSTHDR(&message);
            header->cmsg_level = SOL_SOCKET;
            header->cmsg_type = SCM_RIGHTS;
            header->cmsg_len = CMSG_LEN(payload);
            std::memcpy(CMSG_DATA(header), descriptors.data(), payload);
        }

        const ssize_t written = ::sendmsg(m_descriptor, &message, MSG_NOSIGNAL);
        if (written > 0) {
            sent += written;
            descriptorsPending = false;
            continue;
        }
        const int error = errno;
        if (written < 0 && error == EINTR) {
            continue;
        }
        if (written < 0 && error == EAGAIN) {
            if (waitFor(m_descriptor, POLLOUT, deadline) <= 0) {
                return fail(ErrorCode::Timeout, i18n("Timed out while sending."));
            }
            continue;
        }
        return fail(ErrorCode::Io, i18n("Cannot send: %1", errnoText(error)));
    }
    return {};
}

Result<ReadResult> UnixSocket::receive(int timeoutMs, qsizetype maximumBytes)
{
    if (!isOpen()) {
        return ReadResult{ReadState::Closed, {}};
    }
    const QDeadlineTimer deadline(timeoutMs);
    for (;;) {
        const int ready = waitFor(m_descriptor, POLLIN, deadline);
        if (ready == 0) {
            return ReadResult{ReadState::Timeout, {}};
        }
        if (ready < 0) {
            return fail(ErrorCode::Io, i18n("Cannot receive: %1", errnoText(errno)));
        }
        QByteArray buffer(maximumBytes, Qt::Uninitialized);
        const ssize_t count = ::recv(m_descriptor, buffer.data(), static_cast<std::size_t>(buffer.size()), 0);
        if (count > 0) {
            buffer.truncate(count);
            return ReadResult{ReadState::Data, buffer};
        }
        if (count == 0) {
            return ReadResult{ReadState::Closed, {}};
        }
        const int error = errno;
        if (error == EINTR || error == EAGAIN) {
            continue;
        }
        if (error == ECONNRESET) {
            return ReadResult{ReadState::Closed, {}};
        }
        return fail(ErrorCode::Io, i18n("Cannot receive: %1", errnoText(error)));
    }
}

} // namespace PlasmaVm
