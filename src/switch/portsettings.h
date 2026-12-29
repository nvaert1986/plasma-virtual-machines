// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "switch/linksimulator.h"

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace PlasmaVm
{

/// What a port of the switch lets through, and how good its cable is (NET-24, NET-31, NET-33,
/// NET-34). The application writes it as text in a file, and the switch reads that.
struct PortSettings {
    static constexpr unsigned MaxVlan = 4094;
    static constexpr std::size_t CardDigits = 12;

    enum class Kind {
        /// Frames pass as they are, with any tag.
        Open,
        /// Only frames of `vlan`, without a tag.
        Access,
        /// The VLANs in `vlans` with a tag, and `vlan` without one when it is not 0.
        Trunk,
        /// Gets a copy of the frames of the VLAN `vlan`, or of `card` when that is not 0. Sends nothing.
        Mirror,
        /// Nothing passes.
        Silent,
    };

    Kind kind = Kind::Open;
    unsigned vlan = 0;
    std::bitset<MaxVlan + 1> vlans = {};
    /// The card to copy, by its number in the name of its file.
    std::uint64_t card = 0;
    LinkQuality toGuest = {};
    LinkQuality fromGuest = {};

    /// Empty when anything in @p text is not understood. The port then has to be silent: a trunk
    /// must not pass more than was asked for.
    [[nodiscard]] static std::optional<PortSettings> parse(std::string_view text);
    [[nodiscard]] std::string toText() const;

    friend bool operator==(const PortSettings &, const PortSettings &) = default;
};

/// A list such as "10,20-30". Empty when it is not one, or when a number is not a VLAN.
[[nodiscard]] std::optional<std::bitset<PortSettings::MaxVlan + 1>> parseVlans(std::string_view text);
[[nodiscard]] std::string vlansText(const std::bitset<PortSettings::MaxVlan + 1> &vlans);

/// The number of a card: 12 hexadecimal digits in small letters, and not 0.
[[nodiscard]] std::optional<std::uint64_t> parseCard(std::string_view text);
[[nodiscard]] std::string cardText(std::uint64_t card);

} // namespace PlasmaVm
