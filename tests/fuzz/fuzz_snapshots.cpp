// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Fuzzes the parsers of the files about snapshots (TST-28): the index, and the description of the
// hardware that belongs to a running state.

#include "fuzzcommon.h"

#include "lifecycle/runningconfig.h"
#include "snapshot/snapshotindex.h"

using namespace PlasmaVm;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const QByteArray input = fuzzInput(data, size);
    if (Result<SnapshotIndex> index = SnapshotIndex::fromJson(input)) {
        const Result<SnapshotIndex> again = SnapshotIndex::fromJson(index->toJson());
        FUZZ_REQUIRE(again.has_value());
        FUZZ_REQUIRE(*again == *index);
        // Taking them out one by one always leaves a usable tree.
        while (!index->snapshots.isEmpty()) {
            index->remove(index->snapshots.at(index->snapshots.size() / 2).id);
            FUZZ_REQUIRE(SnapshotIndex::fromJson(index->toJson()).has_value());
        }
        FUZZ_REQUIRE(index->current.isEmpty());
    }
    if (const Result<RunningConfig> running = RunningConfig::fromJson(input)) {
        const Result<RunningConfig> again = RunningConfig::fromJson(running->toJson());
        FUZZ_REQUIRE(again.has_value());
        FUZZ_REQUIRE(*again == *running);
    }
    return 0;
}
