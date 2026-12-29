// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QList>
#include <QRect>
#include <QString>

#include <array>
#include <optional>

/// The messages of the agent of SPICE (`spice-vdagent`), as defined in vd_agent.h of spice-protocol.
///
/// A message is a header of 20 bytes and its data, cut in chunks that each have a header of 8 bytes.
/// All numbers are little endian. What comes from the guest is untrusted (AGT-4).
namespace PlasmaVm::AgentProtocol
{

/// Most text that is taken over in either direction (CLP-6).
inline constexpr qsizetype MaxText = 1024LL * 1024;
/// The largest picture, as a PNG file (USE-6).
inline constexpr qsizetype MaxPicture = 32LL * 1024 * 1024;
/// The most points that such a picture may say it has. A small file can become a very large picture.
inline constexpr qint64 MaxPicturePoints = 128LL * 1024 * 1024;
/// A message that is larger than this is nonsense; one that is only too large for us is skipped.
inline constexpr quint32 MaxDeclared = 256U * 1024 * 1024;
/// Most data of a message that is kept: the picture and the fields before it.
inline constexpr qsizetype MaxData = MaxPicture + 64;
/// Most data of a file in one message.
inline constexpr qsizetype MaxFilePart = 64LL * 1024;
/// The agents use 2048 bytes at most.
inline constexpr quint32 MaxChunk = 64U * 1024;

enum class Type : quint32 {
    MonitorsConfig = 2,
    Reply = 3,
    Clipboard = 4,
    Capabilities = 6,
    ClipboardGrab = 7,
    ClipboardRequest = 8,
    ClipboardRelease = 9,
    FileStart = 10,
    FileStatus = 11,
    FileData = 12,
    ClientDisconnected = 13,
    MaxClipboard = 14,
};

/// What an agent can do. The numbers are bits in its announcement.
enum class Capability {
    MonitorsConfig = 1,
    Reply = 2,
    ClipboardByDemand = 5,
    ClipboardSelection = 6,
    SparseMonitors = 7,
    LineEndCrLf = 9,
    MaxClipboard = 10,
    FilesDisabled = 13,
    DetailedFileErrors = 14,
};

/// Kinds of clipboard data. The agents turn every picture into PNG when it is asked for.
inline constexpr quint32 NoData = 0;
inline constexpr quint32 Utf8Text = 1;
inline constexpr quint32 PngPicture = 2;

/// What the agent says about a file that is sent to it (USE-7).
enum class FileResult : quint32 {
    CanSendData = 0,
    Cancelled = 1,
    Error = 2,
    Success = 3,
    NotEnoughSpace = 4,
    SessionLocked = 5,
    NoSession = 6,
    Disabled = 7,
};

struct Message {
    quint32 type = 0;
    QByteArray data = {};
    /// The data was larger than MaxData and is not in here.
    bool skipped = false;

    friend bool operator==(const Message &, const Message &) = default;
};

/// Puts the messages together from what arrives.
class Reader
{
public:
    void feed(QByteArrayView data);
    /// The next complete message.
    [[nodiscard]] std::optional<Message> next();
    /// What arrived was no message of the agent. Nothing more is read then.
    [[nodiscard]] bool failed() const
    {
        return m_failed;
    }

private:
    /// The agent can mix the messages of its two ports.
    struct Assembly {
        QByteArray header;
        Message message;
        quint32 missing = 0;
        bool inData = false;
    };

    void take(Assembly &assembly, QByteArrayView data);
    void finish(Assembly &assembly);

    QByteArray m_input;
    std::array<Assembly, 2> m_ports;
    QList<Message> m_messages;
    bool m_failed = false;
};

/// A message in chunks, ready to send.
[[nodiscard]] QByteArray encode(Type type, QByteArrayView data = {});

/// The announcement of this application. @p request asks the agent for its own.
[[nodiscard]] QByteArray capabilities(bool request);
/// The capabilities in an announcement, as bits; nothing when it is damaged.
[[nodiscard]] std::optional<quint64> parseCapabilities(QByteArrayView data);
[[nodiscard]] constexpr bool has(quint64 capabilities, Capability capability)
{
    return ((capabilities >> static_cast<unsigned>(capability)) & quint64{1}) != 0;
}

// With `selection` the messages about the clipboard name the clipboard they mean. Agents for Windows
// have only one and leave that out.

[[nodiscard]] QByteArray grab(bool selection, const QList<quint32> &types);
[[nodiscard]] QByteArray request(bool selection, quint32 type);
[[nodiscard]] QByteArray release(bool selection);
/// @p data must not be larger than the limit of its type. No value: there is nothing to give.
[[nodiscard]] QByteArray clipboardData(bool selection, quint32 type, const std::optional<QByteArray> &data);
[[nodiscard]] QByteArray maxClipboard();
/// The monitors of the guest, in order; an empty one is switched off.
[[nodiscard]] QByteArray monitors(const QList<QRect> &monitors);

/// The data after the name of the clipboard; nothing when it is not about the clipboard itself, such as
/// the text that is marked with the mouse on X11.
[[nodiscard]] std::optional<QByteArrayView> clipboardPart(QByteArrayView data, bool selection);
/// Whether an offer has data of a type. @p part is what clipboardPart() gave, as below.
[[nodiscard]] bool offers(QByteArrayView part, quint32 type);
[[nodiscard]] std::optional<quint32> requestedType(QByteArrayView part);
/// The text; nothing when there is none, or when it is not text.
[[nodiscard]] std::optional<QString> receivedText(QByteArrayView part);

/// The picture; nothing when there is none, or when isPicture() says no.
[[nodiscard]] std::optional<QByteArray> receivedPicture(QByteArrayView part);
/// Whether it begins as a PNG file of a sane size. Nothing here reads the picture itself.
[[nodiscard]] bool isPicture(QByteArrayView data);

// Files to the guest. Each has a number that this side chooses.

[[nodiscard]] QByteArray fileStart(quint32 id, const QString &name, qint64 size);
/// @p data must not be larger than MaxFilePart.
[[nodiscard]] QByteArray fileData(quint32 id, QByteArrayView data);
[[nodiscard]] QByteArray cancelFile(quint32 id);
struct FileStatus {
    quint32 id = 0;
    FileResult result = FileResult::Error;

    friend bool operator==(const FileStatus &, const FileStatus &) = default;
};
/// Nothing when it is damaged. A result that is not known counts as an error.
[[nodiscard]] std::optional<FileStatus> parseFileStatus(QByteArrayView data);
/// A name that the agent takes as one name in one line, with only what @p windows allows in it.
[[nodiscard]] QString fileNameForGuest(const QString &name, bool windows);

/// Text of this computer as the guest wants it: UTF-8, with its line ends. Nothing when it is too large.
[[nodiscard]] std::optional<QByteArray> textForGuest(QString text, bool crLf);

} // namespace PlasmaVm::AgentProtocol
