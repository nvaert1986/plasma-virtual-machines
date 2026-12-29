// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Fuzzes the parsers of the registry file (REG-5) and of the groups (USE-4).

#include "fuzzcommon.h"

#include "registry/groups.h"
#include "registry/registry.h"

using namespace PlasmaVm;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    if (const Result<Groups> groups = Groups::fromJson(fuzzInput(data, size))) {
        const Result<Groups> same = Groups::fromJson(groups->toJson());
        FUZZ_REQUIRE(same && *same == *groups);
    }
    const Result<Registry> parsed = Registry::fromJson(fuzzInput(data, size), QStringLiteral("/tmp/fuzz-registry.json"));
    if (!parsed) {
        return 0;
    }
    const Result<Registry> again = Registry::fromJson(parsed->toJson(), QStringLiteral("/tmp/fuzz-registry.json"));
    FUZZ_REQUIRE(again.has_value());
    FUZZ_REQUIRE(again->locations() == parsed->locations());
    FUZZ_REQUIRE(again->folders() == parsed->folders());
    return 0;
}
