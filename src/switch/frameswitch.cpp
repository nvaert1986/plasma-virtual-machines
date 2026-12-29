// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "switch/frameswitch.h"

#include <algorithm>
#include <utility>

namespace PlasmaVm
{

namespace
{

constexpr std::size_t AddressBytes = 6;
constexpr std::size_t HeaderBytes = 14;
constexpr std::size_t LengthBytes = 4;
constexpr FrameSwitch::Time CleanEvery = std::chrono::seconds(30);
/// Where the tag of a VLAN is.
constexpr std::size_t TagAt = 2 * AddressBytes;
constexpr std::size_t TagBytes = 4;
constexpr unsigned CustomerTag = 0x8100;
constexpr unsigned ServiceTag = 0x88a8;
constexpr unsigned VlanCount = 4096;

unsigned number16(FrameSwitch::Bytes data, std::size_t at)
{
    return (static_cast<unsigned>(data[at]) * 256U) + data[at + 1];
}

/// The VLAN of a frame, or 0. Service tags have numbers of their own, after those of the normal
/// tags: the two have nothing to do with each other.
unsigned vlanOf(FrameSwitch::Bytes frame)
{
    if (frame.size() < HeaderBytes + 2) {
        return 0;
    }
    const unsigned type = number16(frame, TagAt);
    const unsigned number = number16(frame, HeaderBytes) % VlanCount;
    if (type == CustomerTag) {
        return number;
    }
    return type == ServiceTag ? VlanCount + number : 0;
}

/// The address at `at` in a VLAN: an address can be in another place in each VLAN.
std::uint64_t addressKey(FrameSwitch::Bytes frame, std::size_t at, unsigned vlan)
{
    std::uint64_t key = vlan;
    for (std::size_t i = 0; i < AddressBytes; ++i) {
        key = (key * 256U) + frame[at + i];
    }
    return key;
}

/// Whether the address at `at` is a multicast or broadcast address.
bool isGroup(FrameSwitch::Bytes frame, std::size_t at)
{
    return frame[at] % 2U == 1U;
}

/// Whether another tag follows the first one. Without the first one, the next port would take the frame for
/// one of the VLAN in the second (NET-34).
bool hidesTag(FrameSwitch::Bytes frame)
{
    if (frame.size() < HeaderBytes + TagBytes) {
        return false;
    }
    const unsigned type = number16(frame, TagAt + TagBytes);
    return type == CustomerTag || type == ServiceTag;
}

std::size_t lengthAt(FrameSwitch::Bytes data)
{
    std::size_t length = 0;
    for (std::size_t i = 0; i < LengthBytes; ++i) {
        length = (length * 256U) + data[i];
    }
    return length;
}

} // namespace

FrameSwitch::FrameSwitch(std::uint32_t seed)
    : m_seed(seed)
{
}

std::optional<int> FrameSwitch::addPort(PortKind kind, const PortSettings &settings, std::uint64_t card)
{
    for (int id = 0; std::cmp_less(id, MaxPorts); ++id) {
        if (!m_ports.contains(id)) {
            m_seed += 2;
            Port &port = m_ports.emplace(id, m_seed).first->second;
            port.kind = kind;
            port.card = card;
            setPortSettings(id, settings);
            return id;
        }
    }
    return std::nullopt;
}

void FrameSwitch::setPortSettings(int port, const PortSettings &settings)
{
    const auto found = m_ports.find(port);
    if (found == m_ports.end()) {
        return;
    }
    // Its addresses can be in another VLAN from now on.
    forgetPort(port);
    Port &changed = found->second;
    changed.addresses = 0;
    changed.settings = settings;
    changed.toGuest.setQuality(settings.toGuest);
    changed.fromGuest.setQuality(settings.fromGuest);
}

void FrameSwitch::removePort(int port)
{
    m_ports.erase(port);
    forgetPort(port);
}

void FrameSwitch::forgetPort(int port)
{
    std::erase_if(m_addresses, [port](const auto &entry) {
        return entry.second.port == port;
    });
}

std::size_t FrameSwitch::portCount() const
{
    return m_ports.size();
}

bool FrameSwitch::receive(int port, Bytes data, Time now)
{
    const auto found = m_ports.find(port);
    if (found == m_ports.end()) {
        return false;
    }
    Port &from = found->second;
    while (!data.empty()) {
        if (from.headerBytes < LengthBytes) {
            from.header.at(from.headerBytes) = data.front();
            ++from.headerBytes;
            data = data.subspan(1);
            if (from.headerBytes < LengthBytes) {
                continue;
            }
            from.remaining = lengthAt(from.header);
            if (from.remaining == 0 || from.remaining > MaxLength) {
                return false;
            }
            // Too large to pass on, but the guest can send such a frame, so it is no reason to
            // close the connection.
            from.skipping = from.remaining > MaxFrame;
            from.dropped += from.skipping ? 1 : 0;
            from.input.clear();
            continue;
        }
        const std::size_t count = std::min(from.remaining, data.size());
        const Bytes part = data.first(count);
        if (!from.skipping) {
            from.input.insert(from.input.end(), part.begin(), part.end());
        }
        data = data.subspan(count);
        from.remaining -= count;
        if (from.remaining == 0) {
            from.headerBytes = 0;
            if (!from.skipping) {
                receiveFrame(port, from.input, now);
            }
        }
    }
    return true;
}

void FrameSwitch::receiveFrame(int port, Bytes frame, Time now)
{
    const auto found = m_ports.find(port);
    if (found == m_ports.end()) {
        return;
    }
    Port &from = found->second;
    const PortSettings::Kind kind = from.settings.kind;
    if (frame.size() < HeaderBytes || frame.size() > MaxFrame || kind == PortSettings::Kind::Mirror || kind == PortSettings::Kind::Silent) {
        ++from.dropped;
        return;
    }
    from.traffic.fromGuest += frame.size();
    if (from.fromGuest.isActive()) {
        from.dropped += from.fromGuest.push(LinkSimulator::Frame(frame.begin(), frame.end()), now) ? 0 : 1;
        return;
    }
    forward(port, frame, now);
}

std::optional<FrameSwitch::Time> FrameSwitch::nextDue() const
{
    std::optional<Time> next;
    for (const auto &[id, port] : m_ports) {
        for (const LinkSimulator *cable : {&port.fromGuest, &port.toGuest}) {
            if (const std::optional<Time> due = cable->nextDue(); due && (!next || *due < *next)) {
                next = due;
            }
        }
    }
    return next;
}

void FrameSwitch::advance(Time now)
{
    // First all that arrives, because it can go on at once.
    for (auto &[id, port] : m_ports) {
        while (const std::optional<LinkSimulator::Frame> frame = port.fromGuest.pop(now)) {
            forward(id, *frame, now);
        }
    }
    for (auto &[id, port] : m_ports) {
        while (const std::optional<LinkSimulator::Frame> frame = port.toGuest.pop(now)) {
            enqueue(port, *frame);
        }
    }
}

std::optional<FrameSwitch::Frame> FrameSwitch::enter(const PortSettings &settings, Bytes frame, LinkSimulator::Frame *room)
{
    const unsigned type = number16(frame, TagAt);
    const bool hasTag = type == CustomerTag || type == ServiceTag;
    const unsigned vlan = vlanOf(frame);
    // Another port can need a tag on a frame that comes without one.
    const bool hasRoom = frame.size() <= MaxFrame - TagBytes;
    switch (settings.kind) {
    case PortSettings::Kind::Open:
        return Frame{frame, vlan, vlan != 0};
    case PortSettings::Kind::Access:
        return !hasTag && hasRoom ? std::optional(Frame{frame, settings.vlan, false}) : std::nullopt;
    case PortSettings::Kind::Trunk:
        if (hasTag && vlan != 0) {
            // A frame of the VLAN without a tag is not expected with one.
            const bool allowed = vlan < settings.vlans.size() && settings.vlans.test(vlan) && vlan != settings.vlan;
            return allowed ? std::optional(Frame{frame, vlan, true}) : std::nullopt;
        }
        if (settings.vlan == 0) {
            return std::nullopt;
        }
        if (!hasTag) {
            return hasRoom ? std::optional(Frame{frame, settings.vlan, false}) : std::nullopt;
        }
        // The tag has only a priority. Systems send such frames for the VLAN without a tag.
        if (type != CustomerTag || frame.size() < HeaderBytes + TagBytes) {
            return std::nullopt;
        }
        if (hidesTag(frame)) {
            return std::nullopt;
        }
        room->assign(frame.begin(), frame.begin() + TagAt);
        room->insert(room->end(), frame.begin() + TagAt + TagBytes, frame.end());
        return Frame{*room, settings.vlan, false};
    case PortSettings::Kind::Mirror:
    case PortSettings::Kind::Silent:
        break;
    }
    return std::nullopt;
}

void FrameSwitch::forward(int port, Bytes data, Time now)
{
    Port &from = m_ports.at(port);
    LinkSimulator::Frame room;
    // The settings can have changed while the frame was on its way.
    const std::optional<Frame> entered = enter(from.settings, data, &room);
    if (!entered) {
        ++from.dropped;
        return;
    }
    const Frame &frame = *entered;
    forgetOld(now);
    if (!isGroup(frame.data, AddressBytes)) {
        learn(port, addressKey(frame.data, AddressBytes, frame.vlan), now);
    }
    mirror(0, frame, now);
    if (from.card != 0) {
        mirror(from.card, frame, now);
    }
    if (!isGroup(frame.data, 0)) {
        if (const auto known = m_addresses.find(addressKey(frame.data, 0, frame.vlan)); known != m_addresses.end()) {
            // A frame for an address behind the same port has already arrived there.
            if (known->second.port != port) {
                deliver(m_ports.at(known->second.port), frame, now);
            }
            return;
        }
    }
    for (auto &[id, other] : m_ports) {
        if (id != port) {
            deliver(other, frame, now);
        }
    }
}

FrameSwitch::Bytes FrameSwitch::pending(int port) const
{
    const auto found = m_ports.find(port);
    if (found == m_ports.end()) {
        return {};
    }
    const Bytes waiting = Bytes(found->second.output).subspan(found->second.sent);
    if (found->second.kind == PortKind::Stream || waiting.empty()) {
        return waiting;
    }
    return waiting.subspan(LengthBytes, lengthAt(waiting));
}

void FrameSwitch::consume(int port, std::size_t count)
{
    const auto found = m_ports.find(port);
    if (found == m_ports.end()) {
        return;
    }
    Port &from = found->second;
    const Bytes waiting = Bytes(from.output).subspan(from.sent);
    if (waiting.empty()) {
        return;
    }
    from.sent += from.kind == PortKind::Stream ? std::min(count, waiting.size()) : LengthBytes + lengthAt(waiting);
    if (from.sent == from.output.size()) {
        from.output.clear();
        from.sent = 0;
    } else if (from.sent > from.output.size() / 2) {
        // Moves each byte once on average.
        from.output.erase(from.output.begin(), from.output.begin() + static_cast<std::ptrdiff_t>(from.sent));
        from.sent = 0;
    }
}

std::uint64_t FrameSwitch::droppedFrames(int port) const
{
    const auto found = m_ports.find(port);
    return found == m_ports.end() ? 0 : found->second.dropped;
}

FrameSwitch::Traffic FrameSwitch::traffic(int port) const
{
    const auto found = m_ports.find(port);
    return found == m_ports.end() ? Traffic{} : found->second.traffic;
}

std::size_t FrameSwitch::addressCount() const
{
    return m_addresses.size();
}

void FrameSwitch::learn(int port, std::uint64_t key, Time now)
{
    Port &owner = m_ports.at(port);
    if (const auto known = m_addresses.find(key); known != m_addresses.end()) {
        if (known->second.port != port) {
            // It moved. When the new port has no room left, it is forgotten and frames for it go
            // to all ports, which is right in any case.
            --m_ports.at(known->second.port).addresses;
            if (owner.addresses >= MaxAddresses) {
                m_addresses.erase(known);
                return;
            }
            ++owner.addresses;
        }
        known->second = Location{port, now};
        return;
    }
    if (owner.addresses < MaxAddresses) {
        m_addresses.emplace(key, Location{port, now});
        ++owner.addresses;
    }
}

void FrameSwitch::forgetOld(Time now)
{
    if (now - m_lastClean < CleanEvery) {
        return;
    }
    m_lastClean = now;
    std::erase_if(m_addresses, [this, now](const auto &entry) {
        if (now - entry.second.seen <= AddressLifetime) {
            return false;
        }
        --m_ports.at(entry.second.port).addresses;
        return true;
    });
}

void FrameSwitch::deliver(Port &port, const Frame &frame, Time now)
{
    const PortSettings &settings = port.settings;
    bool tagged = false;
    switch (settings.kind) {
    case PortSettings::Kind::Open:
        tagged = frame.vlan != 0;
        break;
    case PortSettings::Kind::Access:
        if (frame.vlan != settings.vlan) {
            return;
        }
        break;
    case PortSettings::Kind::Trunk:
        tagged = frame.vlan != settings.vlan;
        if (frame.vlan == 0 || (tagged && (frame.vlan >= settings.vlans.size() || !settings.vlans.test(frame.vlan)))) {
            return;
        }
        break;
    case PortSettings::Kind::Mirror:
    case PortSettings::Kind::Silent:
        return;
    }
    sendTagged(port, frame, tagged, now);
    if (port.card != 0) {
        mirror(port.card, frame, now);
    }
}

void FrameSwitch::mirror(std::uint64_t card, const Frame &frame, Time now)
{
    for (auto &[id, port] : m_ports) {
        const PortSettings &settings = port.settings;
        if (settings.kind == PortSettings::Kind::Mirror && settings.card == card && (card != 0 || settings.vlan == frame.vlan)) {
            sendTagged(port, frame, frame.vlan != 0, now);
        }
    }
}

void FrameSwitch::sendTagged(Port &port, const Frame &frame, bool tagged, Time now)
{
    const std::array<std::uint8_t, TagBytes> tag{CustomerTag / 256U, CustomerTag % 256U, static_cast<std::uint8_t>(frame.vlan / 256U), static_cast<std::uint8_t>(frame.vlan % 256U)};
    Bytes start = frame.data;
    Bytes middle;
    Bytes rest;
    if (tagged != frame.tagged) {
        if (!tagged && (frame.data.size() < HeaderBytes + TagBytes || hidesTag(frame.data))) {
            return;
        }
        start = frame.data.first(TagAt);
        middle = tagged ? Bytes(tag) : Bytes();
        rest = frame.data.subspan(tagged ? TagAt : TagAt + TagBytes);
    }
    if (!port.toGuest.isActive()) {
        enqueue(port, start, middle, rest);
        return;
    }
    LinkSimulator::Frame whole;
    whole.reserve(start.size() + middle.size() + rest.size());
    for (const Bytes part : {start, middle, rest}) {
        whole.insert(whole.end(), part.begin(), part.end());
    }
    port.dropped += port.toGuest.push(std::move(whole), now) ? 0 : 1;
}

void FrameSwitch::enqueue(Port &port, Bytes start, Bytes tag, Bytes rest)
{
    const std::size_t size = start.size() + tag.size() + rest.size();
    if (port.output.size() - port.sent + LengthBytes + size > MaxQueued) {
        ++port.dropped;
        return;
    }
    port.traffic.toGuest += size;
    const std::array<std::uint8_t, LengthBytes> length{0, static_cast<std::uint8_t>(size / 65536U), static_cast<std::uint8_t>(size / 256U % 256U), static_cast<std::uint8_t>(size % 256U)};
    for (const Bytes part : {Bytes(length), start, tag, rest}) {
        port.output.insert(port.output.end(), part.begin(), part.end());
    }
}

} // namespace PlasmaVm
