// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVersionNumber>

#include <optional>

namespace PlasmaVm
{

/// Splits the QMP byte stream into messages. QMP sends one JSON object per line.
///
/// This class never touches a socket, so tests and the fuzz target drive it directly.
class QmpFramer
{
public:
    /// A single message larger than this breaks the stream (QMP-3).
    static constexpr qsizetype MaxMessageBytes = 16LL * 1024 * 1024;

    /// Appends received bytes. Returns false once the stream is broken; it stays broken.
    bool feed(QByteArrayView data);

    /// The next complete message, without its line ending. Empty lines are skipped.
    [[nodiscard]] std::optional<QByteArray> next();

    [[nodiscard]] bool failed() const
    {
        return m_failed;
    }

private:
    QByteArray m_buffer;
    qsizetype m_scanned = 0;
    bool m_failed = false;
};

/// One decoded QMP message.
struct QmpMessage {
    enum class Kind {
        Invalid,
        Greeting,
        Return,
        Error,
        Event,
    };

    Kind kind = Kind::Invalid;
    /// Greeting: version of QEMU.
    QVersionNumber qemuVersion;
    /// Return and Error: the identifier of the command, when the reply carries one.
    std::optional<qint64> id;
    /// Return: the result.
    QJsonValue returnValue;
    /// Error: class and description as QEMU reports them.
    QString errorClass;
    QString errorDescription;
    /// Event: name and data.
    QString eventName;
    QJsonObject eventData;

    /// Decodes one message. Anything that is not a well-formed QMP message is Invalid.
    [[nodiscard]] static QmpMessage parse(const QByteArray &line);
};

/// Encodes a command as one line, including the line ending.
[[nodiscard]] QByteArray encodeQmpCommand(const QString &name, const QJsonObject &arguments, qint64 id);

} // namespace PlasmaVm
