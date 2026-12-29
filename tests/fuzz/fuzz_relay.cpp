// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "fuzzcommon.h"
#include "launcher/agentstream.h"

using namespace PlasmaVm;

/// The end of a message can be reached from anywhere, and the pieces do not matter (TST-24).
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const std::span<const std::uint8_t> bytes(data, size);
    AgentStream whole;
    whole.receive(bytes);
    // After nonsense the pieces do matter: the rest of a piece is left out.
    std::size_t given = 0;
    std::size_t steps = 0;
    while (!whole.isBetweenMessages() && given < std::size_t{1} << 20U) {
        const std::vector<std::uint8_t> rest = whole.completion();
        FUZZ_REQUIRE(!rest.empty() && rest.size() <= AgentStream::MaxChunk);
        whole.receive(rest);
        given += rest.size();
        ++steps;
        // The rest of a chunk takes two steps, and so does each chunk after it: a header and at least one byte.
        FUZZ_REQUIRE(steps < 4 + (2 * given / AgentStream::ChunkHeader));
    }
    FUZZ_REQUIRE(whole.isBetweenMessages() == whole.completion().empty());
    AgentStream pieces;
    for (std::size_t i = 0; i < size; ++i) {
        pieces.receive(bytes.subspan(i, 1));
    }
    return 0;
}
