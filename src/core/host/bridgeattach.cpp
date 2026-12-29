// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/bridgeattach.h"

#include <KLocalizedString>

#include <QByteArray>
#include <QFile>

#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// Receives the open file that qemu-bridge-helper sends over @p socket, or -1.
int receiveFile(int socket)
{
    char data = 0;
    iovec part{&data, sizeof(data)};
    alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int))> control{};
    msghdr message{};
    message.msg_iov = &part;
    message.msg_iovlen = 1;
    message.msg_control = control.data();
    message.msg_controllen = control.size();
    ssize_t count = -1;
    do {
        count = ::recvmsg(socket, &message, MSG_CMSG_CLOEXEC);
    } while (count < 0 && errno == EINTR);
    const cmsghdr *header = count > 0 ? CMSG_FIRSTHDR(&message) : nullptr;
    if (header == nullptr || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS || header->cmsg_len != CMSG_LEN(sizeof(int))) {
        return -1;
    }
    int file = -1;
    std::memcpy(&file, CMSG_DATA(header), sizeof(file));
    return file;
}

} // namespace

Result<int> attachToBridge(const QString &helperProgram, const QString &bridge)
{
    std::array<int, 2> sockets{-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets.data()) != 0) {
        return fail(ErrorCode::Io, i18n("Cannot make a socket."));
    }
    // Everything is prepared before the fork: after it only a few functions are safe in a program
    // with several threads.
    QByteArray program = QFile::encodeName(helperProgram);
    QByteArray vnet("--use-vnet");
    QByteArray file("--fd=" + QByteArray::number(sockets[1]));
    QByteArray name("--br=" + bridge.toLocal8Bit());
    std::array<char *, 5> argv{program.data(), vnet.data(), file.data(), name.data(), nullptr};
    const pid_t child = ::fork();
    if (child == 0) {
        ::fcntl(sockets[1], F_SETFD, 0);
        ::execv(argv[0], argv.data());
        ::_exit(126);
    }
    ::close(sockets[1]);
    const int received = child > 0 ? receiveFile(sockets[0]) : -1;
    ::close(sockets[0]);
    int status = 0;
    while (child > 0 && ::waitpid(child, &status, 0) < 0 && errno == EINTR) { }
    if (received < 0) {
        return fail(ErrorCode::Failure, i18n("%1 did not attach a network card to the bridge %2.", helperProgram, bridge));
    }
    return received;
}

} // namespace PlasmaVm
