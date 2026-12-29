// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// The partition table of a disk, and the names and links in it, are what a guest wrote (TST-47).

#include "fuzzcommon.h"

#include "browse/guestfiles.h"
#include "browse/partitiontable.h"

using namespace PlasmaVm;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const QByteArray input = fuzzInput(data, size);

    const QString shown = GuestFiles::shownName(input);
    FUZZ_REQUIRE(GuestFiles::nameFromShown(shown) == input);
    FUZZ_REQUIRE(!shown.contains(QChar(0)) && !shown.contains(QLatin1Char('\n')) && shown.isValidUtf16());

    // The input is the first part of a disk that is larger, and its last sector is the end of that.
    constexpr qint64 DiskSize = 4LL * 1024 * 1024;
    const auto readAt = [&input](qint64 offset, qint64 length) {
        FUZZ_REQUIRE(offset >= 0 && length >= 0 && length <= 2LL * 1024 * 1024);
        const qint64 fromEnd = DiskSize - offset;
        const qint64 at = fromEnd <= 512 && input.size() >= fromEnd ? input.size() - fromEnd : offset;
        return at >= input.size() ? QByteArray() : input.mid(at, length);
    };
    const QList<PartitionTable::Part> parts = PartitionTable::read(readAt, DiskSize);
    FUZZ_REQUIRE(parts.size() <= PartitionTable::MaxParts);
    int last = -1;
    for (const PartitionTable::Part &part : parts) {
        FUZZ_REQUIRE(part.number > last);
        last = part.number;
        FUZZ_REQUIRE(part.offset >= 0 && part.size > 0 && part.offset + part.size <= DiskSize);
        FUZZ_REQUIRE(part.number == 0 || part.offset > 0);
        for (const QChar character : part.name) {
            FUZZ_REQUIRE(character.isPrint());
        }
    }
    return 0;
}
