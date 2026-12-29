// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Fuzzes the parser of firmware description files (FW-1, TST-13).

#include "fuzzcommon.h"

#include "firmware/uefiimages.h"

using namespace PlasmaVm;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const Result<std::optional<UefiImage>> parsed = UefiImages::parseDescription(fuzzInput(data, size));
    if (!parsed || !*parsed) {
        return 0;
    }
    // What is accepted has full paths and a machine type to go with.
    const UefiImage &image = **parsed;
    FUZZ_REQUIRE(image.codeFile.startsWith(QLatin1Char('/')));
    FUZZ_REQUIRE(image.variablesTemplate.startsWith(QLatin1Char('/')));
    FUZZ_REQUIRE(!image.machines.isEmpty());
    // Choosing accepts any pattern a file can hold.
    for (const bool secureBoot : {false, true}) {
        const std::optional<UefiImage> chosen = UefiImages::choose({image}, QStringLiteral("pc-q35-10.2"), secureBoot);
        FUZZ_REQUIRE(!chosen || *chosen == image);
        FUZZ_REQUIRE(!chosen || chosen->secureBoot == secureBoot);
    }
    return 0;
}
