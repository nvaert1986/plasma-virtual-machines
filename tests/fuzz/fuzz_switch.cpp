// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "fuzzcommon.h"
#include "switch/frameswitch.h"

#include <array>
#include <fuzzer/FuzzedDataProvider.h>
#include <string>

using namespace PlasmaVm;

namespace
{

/// Settings as text, half of them with a form that can be right.
std::optional<PortSettings> settings(FuzzedDataProvider &input)
{
    static constexpr std::array Kinds{"open", "access 2", "trunk 1-3 0", "trunk 2,7 1", "mirror-card 000000000001", "mirror-vlan 2", "silent"};
    std::string text;
    if (input.ConsumeBool()) {
        text = input.PickValueInArray(Kinds);
        for (const char *direction : {"to-guest", "from-guest"}) {
            if (input.ConsumeBool()) {
                text += std::string("\n") + direction;
                for (const unsigned most : {200U, 200U, 1000U, 100000U}) {
                    text += ' ' + std::to_string(input.ConsumeIntegralInRange<unsigned>(0, most));
                }
            }
        }
        text += '\n';
    } else {
        text = input.ConsumeRandomLengthString(100);
    }
    std::optional<PortSettings> result = PortSettings::parse(text);
    if (result) {
        FUZZ_REQUIRE(result->toGuest.isValid() && result->fromGuest.isValid());
        FUZZ_REQUIRE(PortSettings::parse(result->toText()) == result);
    }
    return result;
}

} // namespace

/// Several ports that come and go, send any bytes and read as slowly as they like (TST-17).
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    FuzzedDataProvider input(data, size);
    FrameSwitch fabric;
    std::vector<int> ports;
    FrameSwitch::Time now{};
    while (input.remaining_bytes() > 0) {
        const int port = ports.empty() ? -1 : ports.at(input.ConsumeIntegralInRange<std::size_t>(0, ports.size() - 1));
        switch (input.ConsumeIntegralInRange<int>(0, 8)) {
        case 0:
            if (const std::optional<int> added = fabric.addPort(input.ConsumeBool() ? FrameSwitch::PortKind::Stream : FrameSwitch::PortKind::Frames, settings(input).value_or(PortSettings{}), input.ConsumeIntegralInRange<unsigned>(0, 3))) {
                ports.push_back(*added);
            }
            break;
        case 1:
            fabric.removePort(port);
            std::erase(ports, port);
            break;
        case 2: {
            const std::size_t waiting = fabric.pending(port).size();
            fabric.consume(port, input.ConsumeIntegralInRange<std::size_t>(0, waiting));
            break;
        }
        case 3:
            // From parts of a millisecond to minutes.
            now += std::chrono::microseconds(1LL << input.ConsumeIntegralInRange<int>(0, 28));
            fabric.advance(now);
            FUZZ_REQUIRE(!fabric.nextDue() || *fabric.nextDue() > now);
            break;
        case 5:
            fabric.setPortSettings(port, settings(input).value_or(PortSettings{}));
            break;
        case 4: {
            const std::vector<std::uint8_t> frame = input.ConsumeBytes<std::uint8_t>(input.ConsumeIntegralInRange<std::size_t>(0, 80));
            fabric.receiveFrame(port, frame, now);
            break;
        }
        default: {
            // Half of them with a length that is right.
            std::vector<std::uint8_t> bytes = input.ConsumeBytes<std::uint8_t>(input.ConsumeIntegralInRange<std::size_t>(0, 80));
            if (input.ConsumeBool()) {
                bytes.insert(bytes.begin(), {0, 0, 0, static_cast<std::uint8_t>(bytes.size())});
            }
            if (!fabric.receive(port, bytes, now)) {
                fabric.removePort(port);
                std::erase(ports, port);
            }
            break;
        }
        }
        FUZZ_REQUIRE(fabric.portCount() == ports.size());
        FUZZ_REQUIRE(fabric.addressCount() <= ports.size() * FrameSwitch::MaxAddresses);
        FUZZ_REQUIRE(!ports.empty() || fabric.addressCount() == 0);
        for (const int id : ports) {
            FUZZ_REQUIRE(fabric.pending(id).size() <= FrameSwitch::MaxQueued);
        }
    }
    return 0;
}
