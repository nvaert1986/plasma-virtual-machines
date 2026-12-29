// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/listener.h"
#include "fuzzcommon.h"

#include <QScopeGuard>

#include <fuzzer/FuzzedDataProvider.h>

#include <sys/mman.h>
#include <unistd.h>

using namespace PlasmaVm;

namespace
{

constexpr std::array<uint, 6> Formats{0x20020888, 0x20028888, 0x18020888, 0x10020565, 0x10020555, 0x12345678};

/// Mostly small numbers, so that a good part of the messages is accepted.
template<typename T>
T number(FuzzedDataProvider &input)
{
    return input.ConsumeIntegralInRange<int>(0, 15) == 0 ? input.ConsumeIntegral<T>() : static_cast<T>(input.ConsumeIntegralInRange<int>(-1, 80));
}

} // namespace

/// Any sequence of screen messages, with any sizes and with shared memory of any length.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    FuzzedDataProvider input(data, size);
    const int descriptor = ::memfd_create("fuzz", MFD_CLOEXEC);
    FUZZ_REQUIRE(descriptor >= 0);
    const auto closeIt = qScopeGuard([descriptor] {
        ::close(descriptor);
    });
    const QDBusUnixFileDescriptor memory(descriptor);
    DisplayListener listener(true);
    FrameStore &store = listener.frames();

    for (int message = 0; message < 32 && input.remaining_bytes() > 0; ++message) {
        const uint format = input.PickValueInArray(Formats);
        const QSize before = store.image().size();
        FrameStore::Outcome outcome = FrameStore::Outcome::Rejected;
        switch (input.ConsumeIntegralInRange<int>(0, 7)) {
        case 0: {
            const std::string pixels = input.ConsumeRandomLengthString(4096);
            outcome = store.scanout(number<uint>(input), number<uint>(input), number<uint>(input), format, QByteArray::fromStdString(pixels));
            break;
        }
        case 1: {
            const std::string pixels = input.ConsumeRandomLengthString(4096);
            outcome = store.update(number<int>(input), number<int>(input), number<int>(input), number<int>(input), number<uint>(input), format, QByteArray::fromStdString(pixels));
            FUZZ_REQUIRE(store.image().size() == before);
            break;
        }
        case 2:
            FUZZ_REQUIRE(::ftruncate(descriptor, input.ConsumeIntegralInRange<int>(0, 65536)) == 0);
            continue;
        case 3:
            outcome = store.scanoutMap(memory, number<uint>(input), number<uint>(input), number<uint>(input), number<uint>(input), format);
            break;
        case 4:
            outcome = store.updateMap(number<int>(input), number<int>(input), number<int>(input), number<int>(input));
            FUZZ_REQUIRE(store.image().size() == before);
            break;
        case 5: {
            const std::string pixels = input.ConsumeRandomLengthString(4096);
            listener.defineCursor(number<int>(input), number<int>(input), number<int>(input), number<int>(input), QByteArray::fromStdString(pixels));
            continue;
        }
        case 7:
            listener.updateShared(number<int>(input), number<int>(input), number<int>(input), number<int>(input));
            FUZZ_REQUIRE(store.image().size() == before);
            continue;
        default:
            listener.disable();
            FUZZ_REQUIRE(store.image().isNull());
            continue;
        }
        if (outcome == FrameStore::Outcome::Replaced) {
            FUZZ_REQUIRE(!store.image().isNull());
        }
    }
    return 0;
}
