// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

#include <span>

namespace PlasmaVm
{

enum class ReadState {
    Data,
    Timeout,
    Closed,
};

struct ReadResult {
    ReadState state = ReadState::Timeout;
    QByteArray data;
};

/// A connected unix stream socket.
///
/// Handled at the descriptor level because passing file descriptors to the peer
/// (QMP-5) needs `sendmsg` with ancillary data, which the high-level Qt socket classes
/// do not offer.
class UnixSocket
{
public:
    UnixSocket() = default;
    ~UnixSocket();

    UnixSocket(UnixSocket &&other) noexcept;
    UnixSocket &operator=(UnixSocket &&other) noexcept;
    UnixSocket(const UnixSocket &) = delete;
    UnixSocket &operator=(const UnixSocket &) = delete;

    /// Connects to a listening socket, waiting at most @p timeoutMs.
    [[nodiscard]] static Result<UnixSocket> connectTo(const QString &path, int timeoutMs);

    /// Takes ownership of an already connected descriptor.
    [[nodiscard]] static UnixSocket adopt(int descriptor);

    [[nodiscard]] bool isOpen() const
    {
        return m_descriptor >= 0;
    }

    [[nodiscard]] int descriptor() const
    {
        return m_descriptor;
    }

    void close();

    /// Sends all of @p data. File descriptors in @p descriptors travel with the first byte.
    [[nodiscard]] Status send(QByteArrayView data, std::span<const int> descriptors, int timeoutMs);

    /// Returns the bytes that are available, waiting at most @p timeoutMs for the first.
    [[nodiscard]] Result<ReadResult> receive(int timeoutMs, qsizetype maximumBytes = 65536);

private:
    explicit UnixSocket(int descriptor)
        : m_descriptor(descriptor)
    {
    }

    int m_descriptor = -1;
};

} // namespace PlasmaVm
