// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "switch/linksimulator.h"
#include "switch/portsettings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace PlasmaVm
{

/// The network switch of an internal network (NET-15 to NET-19), without sockets: bytes and
/// frames of the ports go in, and what each port has to send comes out.
///
/// An open port is transparent. Every frame passes unchanged, whatever its type, VLAN tag or destination
/// address is, so also those that a real switch keeps for itself, such as LLDP.
class FrameSwitch
{
public:
    using Bytes = std::span<const std::uint8_t>;
    /// Since any moment, as long as it is the same one for all calls.
    using Time = LinkSimulator::Time;

    static constexpr std::size_t MaxPorts = 64;
    /// Ethernet header, two VLAN tags and 9216 bytes of data (NET-18).
    static constexpr std::size_t MaxFrame = 14 + 8 + 9216;
    /// Larger than any frame QEMU sends. A length above it means that the other side does not
    /// speak this protocol.
    static constexpr std::size_t MaxLength = 128UL * 1024;
    /// What a port may have waiting. Frames that do not fit are dropped.
    static constexpr std::size_t MaxQueued = 4UL * 1024 * 1024;
    /// Addresses remembered for one port, so that no port can use up the room of the others.
    static constexpr std::size_t MaxAddresses = 1024;
    static constexpr Time AddressLifetime = std::chrono::seconds(300);

    enum class PortKind {
        /// Each frame has its length in front, as four bytes in network order.
        Stream,
        /// Whole frames, for a TAP interface.
        Frames,
    };

    /// @p seed is for the frames that a bad cable loses.
    explicit FrameSwitch(std::uint32_t seed = 1);

    /// Empty when all ports are taken. @p card is the number by which a mirror port can name it, or 0.
    [[nodiscard]] std::optional<int> addPort(PortKind kind, const PortSettings &settings = {}, std::uint64_t card = 0);
    /// Works at once. What waits already is still sent.
    void setPortSettings(int port, const PortSettings &settings);
    void removePort(int port);
    [[nodiscard]] std::size_t portCount() const;

    /// Takes bytes from a stream port. False when they are not valid; the port has to be closed.
    [[nodiscard]] bool receive(int port, Bytes data, Time now);
    /// Takes one frame from any port.
    void receiveFrame(int port, Bytes frame, Time now);

    /// When advance() has something to do, for frames on a slow cable.
    [[nodiscard]] std::optional<Time> nextDue() const;
    void advance(Time now);

    /// What to send next: for a stream port all bytes that are waiting, else one frame.
    /// Valid until the next call that is not const.
    [[nodiscard]] Bytes pending(int port) const;
    /// So many bytes of pending() were sent. For a port with whole frames that is all of it.
    void consume(int port, std::size_t count);

    [[nodiscard]] std::uint64_t droppedFrames(int port) const;
    /// Bytes in frames since the port exists (USE-5).
    struct Traffic {
        std::uint64_t fromGuest = 0;
        std::uint64_t toGuest = 0;
    };
    [[nodiscard]] Traffic traffic(int port) const;
    [[nodiscard]] std::size_t addressCount() const;

private:
    struct Port {
        explicit Port(std::uint32_t seed)
            : fromGuest(seed)
            , toGuest(seed + 1)
        {
        }

        PortKind kind = PortKind::Stream;
        PortSettings settings;
        std::uint64_t card = 0;
        LinkSimulator fromGuest;
        LinkSimulator toGuest;
        /// The frame that is coming in, after its length.
        std::vector<std::uint8_t> input;
        std::array<std::uint8_t, 4> header{};
        std::size_t headerBytes = 0;
        std::size_t remaining = 0;
        bool skipping = false;
        /// Frames that wait, each with its length in front. Those before `sent` are gone.
        std::vector<std::uint8_t> output;
        std::size_t sent = 0;
        std::size_t addresses = 0;
        std::uint64_t dropped = 0;
        Traffic traffic;
    };
    struct Location {
        int port = 0;
        Time seen{};
    };
    /// A frame inside the switch.
    struct Frame {
        Bytes data;
        /// 0 when it is in none.
        unsigned vlan = 0;
        /// Whether `data` has the tag of that VLAN.
        bool tagged = false;
    };

    void learn(int port, std::uint64_t key, Time now);
    void forgetOld(Time now);
    void forgetPort(int port);
    /// What the frame is inside the switch. Empty when the port does not let it in. @p room is for a
    /// frame that has to be changed.
    [[nodiscard]] static std::optional<Frame> enter(const PortSettings &settings, Bytes frame, LinkSimulator::Frame *room);
    /// Passes on a frame that has come through the cable of its port.
    void forward(int port, Bytes data, Time now);
    /// Passes it to a port, when that lets it through, and to those that watch the port.
    void deliver(Port &port, const Frame &frame, Time now);
    /// Copies to the mirror ports that watch @p card, or the VLAN of the frame when @p card is 0.
    void mirror(std::uint64_t card, const Frame &frame, Time now);
    /// Sends it with its tag, or without one.
    static void sendTagged(Port &port, const Frame &frame, bool tagged, Time now);
    /// Puts one frame, made of these parts, in the queue of the port.
    static void enqueue(Port &port, Bytes start, Bytes tag = {}, Bytes rest = {});

    std::map<int, Port> m_ports;
    std::unordered_map<std::uint64_t, Location> m_addresses;
    Time m_lastClean{};
    std::uint32_t m_seed;
};

} // namespace PlasmaVm
