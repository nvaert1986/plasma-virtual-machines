// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Fuzzes the QMP byte stream handling (QMP-3): framing and message decoding.
//
// The first byte of the input chooses how the rest is cut into chunks, so the same
// bytes are exercised with different read boundaries.

#include "fuzzcommon.h"

#include "qmp/qmpprotocol.h"

using namespace PlasmaVm;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    if (size == 0) {
        return 0;
    }
    const qsizetype chunkSize = 1 + data[0];
    const QByteArray stream = fuzzInput(data + 1, size - 1);

    QmpFramer framer;
    QList<QByteArray> chunked;
    for (qsizetype offset = 0; offset < stream.size(); offset += chunkSize) {
        if (!framer.feed(QByteArrayView(stream).mid(offset, chunkSize))) {
            break;
        }
        while (const std::optional<QByteArray> line = framer.next()) {
            chunked.append(*line);
            const QmpMessage message = QmpMessage::parse(*line);
            if (message.kind == QmpMessage::Kind::Event) {
                FUZZ_REQUIRE(!message.eventName.isEmpty());
            }
            if (message.kind == QmpMessage::Kind::Error) {
                (void)message.errorClass.size();
            }
        }
    }

    // The messages found do not depend on where the stream was cut.
    QmpFramer whole;
    QList<QByteArray> unchunked;
    if (whole.feed(stream)) {
        while (const std::optional<QByteArray> line = whole.next()) {
            unchunked.append(*line);
        }
    }
    if (!framer.failed() && !whole.failed()) {
        FUZZ_REQUIRE(chunked == unchunked);
    }

    // Encoding never produces more than one line, whatever the command name holds.
    const QByteArray encoded = encodeQmpCommand(QString::fromUtf8(stream.left(64)), {}, 1);
    FUZZ_REQUIRE(encoded.count('\n') == 1 && encoded.endsWith("\r\n"));
    return 0;
}
