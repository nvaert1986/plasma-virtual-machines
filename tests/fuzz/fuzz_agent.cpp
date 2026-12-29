// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/agentprotocol.h"
#include "fuzzcommon.h"
#include "lifecycle/guestcommand.h"
#include "qmp/qemuguestagent.h"

#include <fuzzer/FuzzedDataProvider.h>

using namespace PlasmaVm;

namespace
{

/// The output of a command, as it goes to a terminal (GCM-3).
void readText(const QByteArray &output)
{
    const QString text = GuestCommand::readable(output);
    FUZZ_REQUIRE(text.size() <= output.size());
    for (const QChar character : text) {
        FUZZ_REQUIRE(character == u'\n' || character == u'\t' || character.category() != QChar::Other_Control);
    }
}

/// What the application reads from a message of the agent of SPICE.
void readMessage(const AgentProtocol::Message &message)
{
    FUZZ_REQUIRE(message.data.size() <= AgentProtocol::MaxData);
    FUZZ_REQUIRE(!message.skipped || message.data.isEmpty());
    (void)AgentProtocol::parseCapabilities(message.data);
    (void)AgentProtocol::parseFileStatus(message.data);
    for (const bool selection : {false, true}) {
        const std::optional<QByteArrayView> part = AgentProtocol::clipboardPart(message.data, selection);
        if (!part) {
            continue;
        }
        (void)AgentProtocol::offers(*part, AgentProtocol::PngPicture);
        (void)AgentProtocol::requestedType(*part);
        if (const std::optional<QString> text = AgentProtocol::receivedText(*part)) {
            FUZZ_REQUIRE(text->size() <= AgentProtocol::MaxText);
            FUZZ_REQUIRE(!text->contains(QChar(u'\0')));
        }
        if (const std::optional<QByteArray> picture = AgentProtocol::receivedPicture(*part)) {
            FUZZ_REQUIRE(AgentProtocol::isPicture(*picture) && picture->size() <= AgentProtocol::MaxPicture);
        }
    }
}

/// The same bytes in one piece or in many give the same messages.
void readStream(const QByteArray &stream, qsizetype step)
{
    AgentProtocol::Reader whole;
    AgentProtocol::Reader parts;
    whole.feed(stream);
    QList<AgentProtocol::Message> fromParts;
    for (qsizetype position = 0; position < stream.size(); position += step) {
        parts.feed(QByteArrayView(stream).sliced(position, std::min(step, stream.size() - position)));
        while (const std::optional<AgentProtocol::Message> message = parts.next()) {
            fromParts.append(*message);
        }
    }
    FUZZ_REQUIRE(whole.failed() == parts.failed());
    qsizetype count = 0;
    while (const std::optional<AgentProtocol::Message> message = whole.next()) {
        FUZZ_REQUIRE(count < fromParts.size() && fromParts.at(count) == *message);
        readMessage(*message);
        ++count;
    }
    FUZZ_REQUIRE(whole.failed() || count == fromParts.size());
}

/// What the QEMU guest agent answers.
void readAnswer(const QByteArray &line)
{
    const Result<QJsonValue> value = QemuGuestAgent::parseReply(line);
    if (!value) {
        return;
    }
    for (const QString &text : {QemuGuestAgent::parseHostName(*value), QemuGuestAgent::parseSystem(*value)}) {
        FUZZ_REQUIRE(text.size() <= 255 && !text.contains(u'\n'));
    }
    FUZZ_REQUIRE(QemuGuestAgent::parseAddresses(*value).size() <= 16);
    if (const auto status = GuestCommand::parseStatus(*value); status && status->has_value()) {
        FUZZ_REQUIRE((*status)->output.size() <= GuestCommand::MaxOutputBytes);
        readText((*status)->output);
    }
}

} // namespace

/// Any bytes from either agent in the guest (AGT-4, AGT-8, TST-24).
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    FuzzedDataProvider input(data, size);
    const int kind = input.ConsumeIntegralInRange<int>(0, 3);
    const auto step = static_cast<qsizetype>(input.ConsumeIntegralInRange<int>(1, 64));
    if (kind == 0) {
        readAnswer(QByteArray::fromStdString(input.ConsumeRemainingBytesAsString()));
        return 0;
    }
    if (kind == 3) {
        readText(QByteArray::fromStdString(input.ConsumeRemainingBytesAsString()));
        return 0;
    }
    if (kind == 1) {
        readStream(QByteArray::fromStdString(input.ConsumeRemainingBytesAsString()), step);
        return 0;
    }
    // Well-formed messages with any content, and what is sent must be readable too.
    QByteArray stream;
    qsizetype count = 0;
    while (input.remaining_bytes() > 0 && count < 16) {
        const auto type = static_cast<AgentProtocol::Type>(input.ConsumeIntegralInRange<quint32>(0, 20));
        stream += AgentProtocol::encode(type, QByteArray::fromStdString(input.ConsumeRandomLengthString(6000)));
        ++count;
    }
    AgentProtocol::Reader reader;
    reader.feed(stream);
    FUZZ_REQUIRE(!reader.failed());
    for (qsizetype i = 0; i < count; ++i) {
        FUZZ_REQUIRE(reader.next().has_value());
    }
    readStream(stream, step);
    return 0;
}
