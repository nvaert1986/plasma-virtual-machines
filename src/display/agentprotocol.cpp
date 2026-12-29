// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/agentprotocol.h"

#include <QStringDecoder>
#include <QtEndian>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::AgentProtocol
{

namespace
{

constexpr qsizetype ChunkHeader = 8;
constexpr qsizetype MessageHeader = 20;
/// What the agents accept (VD_AGENT_MAX_DATA_SIZE).
constexpr qsizetype ChunkToSend = 2048;
constexpr quint32 ClientPort = 1;
constexpr quint32 ProtocolVersion = 1;
constexpr quint32 DefaultDepth = 32;

quint32 number(QByteArrayView data, qsizetype offset)
{
    return qFromLittleEndian<quint32>(data.data() + offset);
}

void append(QByteArray &data, quint32 value)
{
    value = qToLittleEndian(value);
    data.append(reinterpret_cast<const char *>(&value), sizeof(value));
}

/// The clipboard, not the marked text.
QByteArray start(bool selection)
{
    return selection ? QByteArray(4, '\0') : QByteArray();
}

} // namespace

void Reader::feed(QByteArrayView data)
{
    if (m_failed) {
        return;
    }
    m_input.append(data);
    qsizetype position = 0;
    while (!m_failed && m_input.size() - position >= ChunkHeader) {
        const quint32 port = number(m_input, position);
        const quint32 size = number(m_input, position + 4);
        if (port < 1 || port > m_ports.size() || size > MaxChunk) {
            m_failed = true;
            break;
        }
        if (m_input.size() - position - ChunkHeader < static_cast<qsizetype>(size)) {
            break;
        }
        take(m_ports.at(port - 1), QByteArrayView(m_input).sliced(position + ChunkHeader, size));
        position += ChunkHeader + static_cast<qsizetype>(size);
    }
    if (m_failed) {
        m_input.clear();
        m_messages.clear();
    } else {
        m_input.remove(0, position);
    }
}

void Reader::take(Assembly &assembly, QByteArrayView data)
{
    while (!data.isEmpty() && !m_failed) {
        if (!assembly.inData) {
            const qsizetype part = std::min(MessageHeader - assembly.header.size(), data.size());
            assembly.header.append(data.first(part));
            data = data.sliced(part);
            if (assembly.header.size() < MessageHeader) {
                return;
            }
            const quint32 size = number(assembly.header, 16);
            if (number(assembly.header, 0) != ProtocolVersion || size > MaxDeclared) {
                m_failed = true;
                return;
            }
            assembly.message = Message{number(assembly.header, 4)};
            assembly.message.skipped = static_cast<qsizetype>(size) > MaxData;
            assembly.header.clear();
            assembly.missing = size;
            assembly.inData = true;
        }
        const qsizetype part = std::min<qsizetype>(assembly.missing, data.size());
        if (!assembly.message.skipped) {
            assembly.message.data.append(data.first(part));
        }
        assembly.missing -= static_cast<quint32>(part);
        data = data.sliced(part);
        finish(assembly);
    }
}

void Reader::finish(Assembly &assembly)
{
    if (assembly.missing == 0) {
        m_messages.append(std::exchange(assembly.message, Message{}));
        assembly.inData = false;
    }
}

std::optional<Message> Reader::next()
{
    if (m_messages.isEmpty()) {
        return std::nullopt;
    }
    return m_messages.takeFirst();
}

QByteArray encode(Type type, QByteArrayView data)
{
    QByteArray message;
    message.reserve(MessageHeader + data.size());
    append(message, ProtocolVersion);
    append(message, static_cast<quint32>(type));
    append(message, 0);
    append(message, 0);
    append(message, static_cast<quint32>(data.size()));
    message.append(data);

    QByteArray chunks;
    chunks.reserve(message.size() + (((message.size() / ChunkToSend) + 1) * ChunkHeader));
    for (qsizetype position = 0; position < message.size(); position += ChunkToSend) {
        const QByteArrayView part = QByteArrayView(message).sliced(position, std::min(ChunkToSend, message.size() - position));
        append(chunks, ClientPort);
        append(chunks, static_cast<quint32>(part.size()));
        chunks.append(part);
    }
    return chunks;
}

QByteArray capabilities(bool request)
{
    quint32 bits = 0;
    for (const Capability capability :
         {Capability::MonitorsConfig, Capability::Reply, Capability::ClipboardByDemand, Capability::ClipboardSelection, Capability::DetailedFileErrors}) {
        bits |= 1U << static_cast<unsigned>(capability);
    }
    QByteArray data;
    append(data, request ? 1 : 0);
    append(data, bits);
    return encode(Type::Capabilities, data);
}

std::optional<quint64> parseCapabilities(QByteArrayView data)
{
    if (data.size() < 8) {
        return std::nullopt;
    }
    quint64 bits = number(data, 4);
    if (data.size() >= 12) {
        bits |= static_cast<quint64>(number(data, 8)) << 32U;
    }
    return bits;
}

QByteArray grab(bool selection, const QList<quint32> &types)
{
    QByteArray data = start(selection);
    for (const quint32 type : types) {
        append(data, type);
    }
    return encode(Type::ClipboardGrab, data);
}

QByteArray request(bool selection, quint32 type)
{
    QByteArray data = start(selection);
    append(data, type);
    return encode(Type::ClipboardRequest, data);
}

QByteArray release(bool selection)
{
    return encode(Type::ClipboardRelease, start(selection));
}

QByteArray clipboardData(bool selection, quint32 type, const std::optional<QByteArray> &data)
{
    QByteArray message = start(selection);
    append(message, data ? type : NoData);
    if (data) {
        message.append(*data);
    }
    return encode(Type::Clipboard, message);
}

QByteArray maxClipboard()
{
    QByteArray data;
    append(data, static_cast<quint32>(MaxPicture));
    return encode(Type::MaxClipboard, data);
}

QByteArray monitors(const QList<QRect> &monitors)
{
    constexpr quint32 UsePositions = 1;
    QByteArray data;
    append(data, static_cast<quint32>(monitors.size()));
    append(data, monitors.size() > 1 ? UsePositions : 0);
    for (const QRect &monitor : monitors) {
        const bool on = !monitor.isEmpty();
        append(data, on ? static_cast<quint32>(monitor.height()) : 0);
        append(data, on ? static_cast<quint32>(monitor.width()) : 0);
        append(data, on ? DefaultDepth : 0);
        append(data, on ? static_cast<quint32>(monitor.x()) : 0);
        append(data, on ? static_cast<quint32>(monitor.y()) : 0);
    }
    return encode(Type::MonitorsConfig, data);
}

std::optional<QByteArrayView> clipboardPart(QByteArrayView data, bool selection)
{
    if (!selection) {
        return data;
    }
    if (data.size() < 4 || data.at(0) != '\0') {
        return std::nullopt;
    }
    return data.sliced(4);
}

bool offers(QByteArrayView part, quint32 type)
{
    for (qsizetype position = 0; position + 4 <= part.size(); position += 4) {
        if (number(part, position) == type) {
            return true;
        }
    }
    return false;
}

std::optional<quint32> requestedType(QByteArrayView part)
{
    return part.size() >= 4 ? std::optional(number(part, 0)) : std::nullopt;
}

std::optional<QString> receivedText(QByteArrayView part)
{
    if (requestedType(part) != Utf8Text || part.size() - 4 > MaxText) {
        return std::nullopt;
    }
    QByteArrayView bytes = part.sliced(4);
    // Some programs end their text with a zero.
    while (bytes.endsWith('\0')) {
        bytes.chop(1);
    }
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    QString text = decoder(bytes);
    if (decoder.hasError() || text.contains(QChar(u'\0'))) {
        return std::nullopt;
    }
    return text.replace("\r\n"_L1, "\n"_L1);
}

bool isPicture(QByteArrayView data)
{
    // The signature, and then always the block with the size.
    static constexpr QByteArrayView Start("\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16);
    if (data.size() < Start.size() + 8 || data.size() > MaxPicture || !data.startsWith(Start)) {
        return false;
    }
    const auto width = qint64{qFromBigEndian<quint32>(data.data() + Start.size())};
    const auto height = qint64{qFromBigEndian<quint32>(data.data() + Start.size() + 4)};
    return width > 0 && height > 0 && width <= MaxPicturePoints && height <= MaxPicturePoints / width;
}

std::optional<QByteArray> receivedPicture(QByteArrayView part)
{
    if (requestedType(part) != PngPicture || !isPicture(part.sliced(4))) {
        return std::nullopt;
    }
    return part.sliced(4).toByteArray();
}

QByteArray fileStart(quint32 id, const QString &name, qint64 size)
{
    QByteArray data;
    append(data, id);
    data.append("[vdagent-file-xfer]\nname=" + name.toUtf8() + "\nsize=" + QByteArray::number(size) + '\n');
    data.append('\0');
    return encode(Type::FileStart, data);
}

QByteArray fileData(quint32 id, QByteArrayView data)
{
    QByteArray message;
    message.reserve(12 + data.size());
    append(message, id);
    append(message, static_cast<quint32>(data.size()));
    append(message, 0);
    message.append(data);
    return encode(Type::FileData, message);
}

QByteArray cancelFile(quint32 id)
{
    QByteArray data;
    append(data, id);
    append(data, static_cast<quint32>(FileResult::Cancelled));
    return encode(Type::FileStatus, data);
}

std::optional<FileStatus> parseFileStatus(QByteArrayView data)
{
    if (data.size() < 8) {
        return std::nullopt;
    }
    const quint32 result = number(data, 4);
    return FileStatus{number(data, 0), result <= static_cast<quint32>(FileResult::Disabled) ? static_cast<FileResult>(result) : FileResult::Error};
}

QString fileNameForGuest(const QString &name, bool windows)
{
    // The agent reads it from a file with settings, where a backslash has a meaning.
    const QStringView never = windows ? QStringView(u"/\\<>:\"|?*") : QStringView(u"/\\");
    QString result = name;
    for (QChar &letter : result) {
        if (letter.category() == QChar::Other_Control || letter == QChar::LineSeparator || letter == QChar::ParagraphSeparator || never.contains(letter)) {
            letter = u'_';
        }
    }
    // Spaces at the ends get lost, and Windows does not know a dot at the end.
    if (result.startsWith(u' ')) {
        result[0] = u'_';
    }
    if (result.endsWith(u' ') || (windows && result.endsWith(u'.'))) {
        result.back() = u'_';
    }
    return result.isEmpty() || result == "."_L1 || result == ".."_L1 ? u"_"_s : result;
}

std::optional<QByteArray> textForGuest(QString text, bool crLf)
{
    // Before the replacements below, which can double it at most.
    if (text.size() > MaxText) {
        return std::nullopt;
    }
    text.replace("\r\n"_L1, "\n"_L1);
    if (crLf) {
        text.replace("\n"_L1, "\r\n"_L1);
    }
    QByteArray bytes = text.toUtf8();
    return bytes.size() > MaxText ? std::nullopt : std::optional(std::move(bytes));
}

} // namespace PlasmaVm::AgentProtocol
