// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Virtual machines of VMware and Hyper-V.

#include "fuzzcommon.h"
#include "inventedhyperv.h"

#include "config/vmconfig.h"
#include "manage/foreignvm.h"
#include "manage/hypervtree.h"
#include "manage/vmimport.h"
#include "osinfo/oslist.h"

using namespace PlasmaVm;

namespace
{

/// Whatever the description says has to fit in a VM, and its disks stay in its folder.
void check(const Result<ForeignVm> &vm)
{
    if (!vm) {
        return;
    }
    for (const ForeignVm::Disk &disk : vm->disks) {
        FUZZ_REQUIRE(!disk.file.contains(u'/') && !disk.file.contains(u'\\') && disk.file != QLatin1StringView(".."));
    }
    const VmImport::Translation made = VmImport::translate(*vm, OsList::builtIn());
    FUZZ_REQUIRE(isValidVmName(made.options.name) && made.disks.size() == vm->disks.size());
    FUZZ_REQUIRE(made.options.cores >= 1 && made.options.memoryMiB >= Limits::MinMemoryMiB);
}

void check(const Result<HyperVTree> &tree)
{
    if (tree) {
        check(ForeignVm::fromHyperV(*tree));
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const QByteArray input = fuzzInput(data, size);
    check(ForeignVm::fromVmx(input));
    check(HyperVTree::fromXml(input));
    check(HyperVTree::fromVmcx(input));
    // Behind a whole beginning, because the fuzzer cannot find its checksum: once as the list of tables, and once as what
    // is in the only table.
    const QByteArray log = QByteArray::fromHex("030011010000000000000000").leftJustified(0x1000, '\0');
    const QByteArray start = InventedHyperV::header(1).repeated(2);
    check(HyperVTree::fromVmcx(start + input.leftJustified(0x8000, '\0', true) + log + input));
    QByteArray objects;
    InventedHyperV::put<quint32>(objects, 0x01110001);
    InventedHyperV::put<quint32>(objects, 1);
    InventedHyperV::put<quint8>(objects, 2);
    InventedHyperV::put<quint32>(objects, 0);
    InventedHyperV::put<quint64>(objects, 0xb000);
    InventedHyperV::put<quint32>(objects, static_cast<quint32>(10 + input.size()));
    InventedHyperV::put<quint8>(objects, 1);
    check(HyperVTree::fromVmcx(start + objects.leftJustified(0x8000, '\0') + log + QByteArray::fromHex("02000100050000000000") + input));
    return 0;
}
