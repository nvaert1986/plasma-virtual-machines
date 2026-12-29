// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"
#include "util/unixsocket.h"

#include <QByteArray>
#include <QDeadlineTimer>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace PlasmaVm
{

/// What a guest says about itself (AGT-7). It comes from the guest, so it is only for showing.
struct GuestFacts {
    QString hostName;
    QString system;
    QStringList addresses;

    [[nodiscard]] bool isEmpty() const
    {
        return hostName.isEmpty() && system.isEmpty() && addresses.isEmpty();
    }
    friend bool operator==(const GuestFacts &, const GuestFacts &) = default;
};

/// A short exchange with the QEMU guest agent (`qemu-ga`) in a guest.
///
/// It serves one connection, so nobody keeps one open. All answers are untrusted: they are limited in
/// size and time, and texts from them are shortened and cleaned (AGT-8).
class QemuGuestAgent
{
public:
    /// Largest answer that is accepted.
    static constexpr qsizetype MaxReplyBytes = 1024LL * 1024;

    /// Connects and makes sure that the agent answers, which an agent does at once.
    [[nodiscard]] static Result<QemuGuestAgent> connectTo(const QString &socketPath, int timeoutMs = 3000);

    [[nodiscard]] Result<QJsonValue>
    execute(const QString &command, const QJsonObject &arguments = {}, int timeoutMs = 3000, qsizetype maxBytes = MaxReplyBytes);

    /// Asks for the name, the system and the addresses. What the agent does not tell stays empty.
    [[nodiscard]] GuestFacts facts();

    /// Asks the guest to shut down. An agent that does so gives no answer.
    [[nodiscard]] Status shutDown();

    /// The value of an answer, or the error in it.
    [[nodiscard]] static Result<QJsonValue> parseReply(const QByteArray &line);
    [[nodiscard]] static QString parseHostName(const QJsonValue &value);
    [[nodiscard]] static QString parseSystem(const QJsonValue &value);
    /// Without the ones that only count inside the guest or on its own cable.
    [[nodiscard]] static QStringList parseAddresses(const QJsonValue &value);

private:
    explicit QemuGuestAgent(UnixSocket socket)
        : m_socket(std::move(socket))
    {
    }

    [[nodiscard]] Status synchronise(const QDeadlineTimer &deadline);
    [[nodiscard]] Result<QByteArray> readUntil(char end, const QDeadlineTimer &deadline, qsizetype maxBytes = MaxReplyBytes);

    UnixSocket m_socket;
    QByteArray m_input;
};

} // namespace PlasmaVm
