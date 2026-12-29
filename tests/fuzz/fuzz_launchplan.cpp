// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Fuzzes the parser of the launch plan, which the launcher executes.

#include "fuzzcommon.h"

#include "lifecycle/lastexit.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/usbcontrol.h"

#include <QDir>

using namespace PlasmaVm;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const QByteArray input = fuzzInput(data, size);

    // The record of the last run shares this target; it is a small sibling format.
    if (const Result<LastExit> exit = LastExit::fromJson(input)) {
        (void)exit->summary();
        const Result<LastExit> again = LastExit::fromJson(exit->toJson());
        FUZZ_REQUIRE(again.has_value());
        FUZZ_REQUIRE(again->reason == exit->reason);
    }

    // So does the list of USB devices of a running VM.
    if (const Result<UsbControl::State> state = UsbControl::State::fromJson(input)) {
        const Result<UsbControl::State> again = UsbControl::State::fromJson(state->toJson());
        FUZZ_REQUIRE(again.has_value());
        FUZZ_REQUIRE(*again == *state);
    }

    const Result<LaunchPlan> parsed = LaunchPlan::fromJson(input);
    if (!parsed) {
        return 0;
    }
    // Everything the launcher would execute is an absolute path.
    FUZZ_REQUIRE(QDir::isAbsolutePath(parsed->qemuProgram));
    for (const HelperCommand &helper : parsed->helpers) {
        FUZZ_REQUIRE(QDir::isAbsolutePath(helper.program));
    }
    for (const PhysicalDiskFile &disk : parsed->physicalDisks) {
        FUZZ_REQUIRE(isLastingDiskName(disk.device));
        FUZZ_REQUIRE(disk.fd > 2);
    }
    const Result<LaunchPlan> again = LaunchPlan::fromJson(parsed->toJson());
    FUZZ_REQUIRE(again.has_value());
    FUZZ_REQUIRE(*again == *parsed);
    return 0;
}
