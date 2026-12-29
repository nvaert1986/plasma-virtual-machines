// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// The files of a VM that comes from elsewhere: the archive, its list, and the list of clones.

#include "fuzzcommon.h"

#include "manage/foreignvm.h"
#include "manage/groupexport.h"
#include "manage/sharedimages.h"
#include "manage/vmexport.h"
#include "manage/vmimport.h"
#include "storage/tararchive.h"

#include <QBuffer>

using namespace PlasmaVm;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    QByteArray input = fuzzInput(data, size);
    if (const auto files = VmExport::listFromJson(input)) {
        const auto again = VmExport::listFromJson(VmExport::listToJson(*files));
        FUZZ_REQUIRE(again && *again == *files);
        for (const VmExport::Contents::File &file : *files) {
            FUZZ_REQUIRE(!file.name.startsWith(u'/') && !file.name.contains(QLatin1StringView("..")) && file.size >= 0);
        }
    }
    if (const auto group = GroupExport::Description::fromJson(input)) {
        const auto again = GroupExport::Description::fromJson(group->toJson());
        FUZZ_REQUIRE(again && *again == *group);
        FUZZ_REQUIRE(!group->members.isEmpty() && GroupExport::newNetworks(*group).size() == group->networks.size());
    }
    if (const auto clones = SharedImages::fromJson(input)) {
        const auto again = SharedImages::fromJson(SharedImages::toJson(*clones));
        FUZZ_REQUIRE(again && *again == *clones);
    }
    // The descriptions of other programs; whatever they say has to fit in a VM.
    for (const auto &foreign : {ForeignVm::fromVirtualBox(input), ForeignVm::fromOvf(input)}) {
        if (foreign) {
            const VmImport::Translation made = VmImport::translate(*foreign, OsList::builtIn());
            FUZZ_REQUIRE(isValidVmName(made.options.name) && made.disks.size() == foreign->disks.size());
            FUZZ_REQUIRE(made.options.cores >= 1 && made.options.memoryMiB >= Limits::MinMemoryMiB);
        }
    }
    QBuffer buffer(&input);
    (void)buffer.open(QIODevice::ReadOnly);
    TarReader reader(buffer);
    while (true) {
        const Result<std::optional<TarEntry>> entry = reader.next();
        if (!entry || !entry->has_value()) {
            break;
        }
        FUZZ_REQUIRE((*entry)->size >= 0);
        // Never more than the archive has.
        qint64 total = 0;
        while (true) {
            const Result<QByteArray> part = reader.read(700);
            if (!part || part->isEmpty()) {
                break;
            }
            total += part->size();
        }
        FUZZ_REQUIRE(total <= (*entry)->size && total <= input.size());
    }
    return 0;
}
