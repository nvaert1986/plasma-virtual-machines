// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Fuzzes the parsers of program output: `qemu-img info` (STO-5), the stored probe
// result and the `-netdev help` text.

#include "fuzzcommon.h"

#include "host/qemuprobe.h"
#include "qemu/qemuimg.h"
#include "storage/diskimport.h"

using namespace PlasmaVm;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const QByteArray input = fuzzInput(data, size);

    if (const Result<ImageInfo> info = QemuImg::parseInfo(input)) {
        FUZZ_REQUIRE(!info->format.isEmpty());
        FUZZ_REQUIRE(info->virtualSizeBytes >= 0);
        FUZZ_REQUIRE(info->actualSizeBytes >= 0);
        FUZZ_REQUIRE(!info->hasBackingFile || !info->otherFiles.isEmpty());
        // Accepted references are plain files next to the image; nothing absolute elsewhere.
        if (!info->otherFiles.isEmpty()) {
            FUZZ_REQUIRE(!DiskImport::checkReferences(*info, QStringLiteral("/nonexistent/image")).has_value());
        }
    }

    if (const Result<QemuInfo> info = QemuInfo::fromJson(input)) {
        (void)info->newestMachine(Chipset::Q35);
        const Result<QemuInfo> again = QemuInfo::fromJson(info->toJson());
        FUZZ_REQUIRE(again.has_value());
        FUZZ_REQUIRE(again->machines == info->machines);
    }

    if (const std::optional<int> percent = DiskImport::parseProgress(input)) {
        FUZZ_REQUIRE(*percent >= 0 && *percent <= 100);
    }

    const QStringList netdevs = QemuProbe::parseHelpList(input);
    FUZZ_REQUIRE(netdevs.size() <= 256);
    return 0;
}
