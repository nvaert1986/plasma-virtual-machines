// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Fuzzes the parser of `vm.json` (CFG-9) and everything that consumes an accepted
// configuration: the writer, the validator and the command line generator.

#include "fuzzcommon.h"

#include "config/hardware.h"
#include "config/vmconfig.h"
#include "qemu/commandline.h"
#include "referencesplit.h"

using namespace PlasmaVm;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const Result<VmConfig> parsed = VmConfig::fromJson(fuzzInput(data, size));
    if (!parsed) {
        return 0;
    }

    // Whatever is accepted is valid, and survives a write and read unchanged.
    FUZZ_REQUIRE(parsed->validate().isEmpty());
    FUZZ_REQUIRE(parsed->formatVersion == CurrentFormatVersion);
    // A version 1 document comes out with exactly the hardware of version 1.
    const Result<int> stored = VmConfig::storedFormatVersion(fuzzInput(data, size));
    FUZZ_REQUIRE(stored.has_value());
    if (*stored < 3) {
        FUZZ_REQUIRE(!parsed->uefi && !parsed->tpm.enabled && !parsed->cpu.hyperv && !parsed->machine.pciBridge && !parsed->scsiController && parsed->scsiCards.isEmpty());
        FUZZ_REQUIRE(parsed->machine.chipset == Chipset::Q35 && parsed->sound == SoundConfig{} && parsed->floppies.isEmpty());
    }
    if (*stored < 4) {
        for (const NicConfig &nic : parsed->nics) {
            FUZZ_REQUIRE(nic.cable && (nic.backend == NicBackend::Passt || nic.backend == NicBackend::None));
        }
        for (const SerialConfig &serial : parsed->serials) {
            FUZZ_REQUIRE(serial.backend == SerialBackend::Socket);
        }
    }
    if (*stored < 5) {
        FUZZ_REQUIRE(parsed->video.screens == 1);
    }
    if (*stored < 6) {
        FUZZ_REQUIRE(!parsed->cpu.numa);
    }
    // The order for the guest names every card once.
    FUZZ_REQUIRE(Hardware::guestNicOrder(*parsed).size() == parsed->nics.size());
    if (*stored == 1) {
        FUZZ_REQUIRE(parsed->cdroms.isEmpty() && parsed->video.model == VideoModel::Vga && !parsed->input.tablet);
    }
    const Result<VmConfig> again = VmConfig::fromJson(parsed->toJson());
    FUZZ_REQUIRE(again.has_value());
    FUZZ_REQUIRE(*again == *parsed);

    // An accepted configuration always yields a command line, and the same one twice.
    const GenContext context{QStringLiteral("/vms/fuzz, with=odd chars"), QStringLiteral("/run/user/1000/plasma-virtual-machines/fuzz")};
    const QStringList arguments = CommandLine::qemuArguments(*parsed, context);
    FUZZ_REQUIRE(arguments == CommandLine::qemuArguments(*parsed, context));
    FUZZ_REQUIRE(!arguments.isEmpty());
    for (const CdromConfig &cdrom : parsed->cdroms) {
        // Replacing a CD by itself changes nothing, whatever the paths look like.
        if (parsed->extraArgs.isEmpty()) {
            FUZZ_REQUIRE(CommandLine::withCdromReplaced(arguments, parsed->machine.chipset, cdrom, context) == arguments);
        }
    }
    for (const FloppyConfig &floppy : parsed->floppies) {
        if (parsed->extraArgs.isEmpty() && !floppy.bootIndex) {
            FUZZ_REQUIRE(CommandLine::withFloppyReplaced(arguments, floppy, context) == arguments);
        }
    }
    (void)CommandLine::helperCommands(*parsed, context, {QStringLiteral("/usr/bin/passt"), QStringLiteral("/usr/bin/swtpm"), QStringLiteral("/usr/libexec/plasma-vm-launch"), QStringLiteral("/usr/libexec/virtiofsd")});
    (void)CommandLine::socketPaths(*parsed, context);

    // No value from the configuration may break out of its option: the name given to
    // QEMU reads back, by QEMU's own splitting rule, exactly as configured.
    const qsizetype nameIndex = arguments.indexOf(QStringLiteral("-name"));
    FUZZ_REQUIRE(nameIndex >= 0 && nameIndex + 1 < arguments.size());
    const auto nameParts = TestSupport::splitLikeQemu(arguments.at(nameIndex + 1));
    FUZZ_REQUIRE(nameParts.size() == 2);
    FUZZ_REQUIRE(nameParts.at(0).second == parsed->name);
    return 0;
}
