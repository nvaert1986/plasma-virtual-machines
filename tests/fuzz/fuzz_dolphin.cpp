// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Fuzzes the answers of plasma-vm as the plugins for Dolphin read them (TST-45), and the beginning of an image as
// plasma-vm reads it before QEMU may open it (DOL-23).

#include "fuzzcommon.h"

#include "manage/imageuse.h"
#include "vmquery.h"

#include <QUuid>

using namespace PlasmaVm;

namespace
{

void checkUsers(const QList<Query::User> &users)
{
    for (const Query::User &user : users) {
        FUZZ_REQUIRE(!QUuid::fromString(user.uuid).isNull());
        FUZZ_REQUIRE(!user.name.isEmpty());
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const QByteArray input = fuzzInput(data, size);

    if (const std::optional<QList<Query::Vm>> vms = Query::parseVms(input)) {
        for (const Query::Vm &vm : *vms) {
            // It becomes an argument of the application.
            FUZZ_REQUIRE(!QUuid::fromString(vm.uuid).isNull() && !vm.uuid.startsWith(QLatin1Char('-')));
            FUZZ_REQUIRE(!vm.name.isEmpty());
        }
    }
    if (const std::optional<Query::Images> images = Query::parseImages(input)) {
        for (const Query::Image &image : images->images) {
            FUZZ_REQUIRE(!image.paths.isEmpty() && !image.users.isEmpty());
            FUZZ_REQUIRE(images->find(image.paths.constFirst()) != nullptr);
            checkUsers(image.users);
        }
        for (const QString &path : images->watch + images->vmFolders) {
            FUZZ_REQUIRE(path.startsWith(QLatin1Char('/')));
        }
    }
    if (const std::optional<Query::Properties> image = Query::parseProperties(input)) {
        FUZZ_REQUIRE(!image->format.isEmpty());
        FUZZ_REQUIRE(image->actualSizeBytes >= 0 && image->virtualSizeBytes.value_or(0) >= 0);
        checkUsers(image->users);
    }

    const QByteArray head = input.left(512);
    if (const Result<QString> format = ImageUse::formatOf(head, input.right(512))) {
        FUZZ_REQUIRE(!format->isEmpty());
        // An image with a separate data file never gets to QEMU.
        FUZZ_REQUIRE(!(head.size() >= 80 && head.startsWith("QFI\xfb") && head.at(4) == 0 && head.at(5) == 0 && head.at(6) == 0 && head.at(7) == 3
                       && (head.at(79) & 4) != 0));
    }
    return 0;
}
