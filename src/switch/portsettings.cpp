// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "switch/portsettings.h"

#include <algorithm>
#include <charconv>
#include <system_error>
#include <vector>

namespace PlasmaVm
{

namespace
{

/// A number without a sign or anything after it.
std::optional<unsigned> parseNumber(std::string_view text, unsigned max)
{
    unsigned number = 0;
    const auto [end, problem] = std::from_chars(text.data(), text.data() + text.size(), number);
    if (text.empty() || problem != std::errc() || end != text.data() + text.size() || number > max) {
        return std::nullopt;
    }
    return number;
}

std::optional<unsigned> parseVlan(std::string_view text)
{
    const std::optional<unsigned> vlan = parseNumber(text, PortSettings::MaxVlan);
    return vlan && *vlan != 0 ? vlan : std::nullopt;
}

std::vector<std::string_view> split(std::string_view text, char separator)
{
    std::vector<std::string_view> parts;
    while (true) {
        const std::size_t end = text.find(separator);
        parts.push_back(text.substr(0, end));
        if (end == std::string_view::npos) {
            return parts;
        }
        text.remove_prefix(end + 1);
    }
}

std::optional<LinkQuality> parseQuality(const std::vector<std::string_view> &words)
{
    if (words.size() != 5) {
        return std::nullopt;
    }
    const std::optional<unsigned> delay = parseNumber(words.at(1), LinkQuality::MaxDelayMs);
    const std::optional<unsigned> jitter = parseNumber(words.at(2), LinkQuality::MaxDelayMs);
    const std::optional<unsigned> loss = parseNumber(words.at(3), LinkQuality::AllLost);
    const std::optional<unsigned> rate = parseNumber(words.at(4), LinkQuality::MaxRateKbit);
    if (!delay || !jitter || !loss || !rate) {
        return std::nullopt;
    }
    const LinkQuality quality{*delay, *jitter, *loss, *rate};
    return quality.isValid() ? std::optional(quality) : std::nullopt;
}

std::string qualityText(std::string_view name, const LinkQuality &quality)
{
    if (quality == LinkQuality{}) {
        return {};
    }
    std::string text(name);
    for (const unsigned number : {quality.delayMs, quality.jitterMs, quality.lossPerMille, quality.rateKbit}) {
        text += ' ' + std::to_string(number);
    }
    return text + '\n';
}

bool parseKind(PortSettings *settings, const std::vector<std::string_view> &words)
{
    const std::string_view kind = words.front();
    if (words.size() == 1 && (kind == "open" || kind == "silent")) {
        settings->kind = kind == "open" ? PortSettings::Kind::Open : PortSettings::Kind::Silent;
        return true;
    }
    if (words.size() == 2 && (kind == "access" || kind == "mirror-vlan")) {
        settings->kind = kind == "access" ? PortSettings::Kind::Access : PortSettings::Kind::Mirror;
        settings->vlan = parseVlan(words.at(1)).value_or(0);
        return settings->vlan != 0;
    }
    if (words.size() == 2 && kind == "mirror-card") {
        settings->kind = PortSettings::Kind::Mirror;
        settings->card = parseCard(words.at(1)).value_or(0);
        return settings->card != 0;
    }
    if (words.size() == 3 && kind == "trunk") {
        const auto vlans = parseVlans(words.at(1));
        const std::optional<unsigned> untagged = parseNumber(words.at(2), PortSettings::MaxVlan);
        if (!vlans || !untagged) {
            return false;
        }
        settings->kind = PortSettings::Kind::Trunk;
        settings->vlans = *vlans;
        settings->vlan = *untagged;
        return true;
    }
    return false;
}

} // namespace

std::optional<PortSettings> PortSettings::parse(std::string_view text)
{
    // The first line is the kind, and each line has an end. A file that is empty or cut off is not valid.
    if (text.empty() || text.back() != '\n') {
        return std::nullopt;
    }
    text.remove_suffix(1);
    const std::vector<std::string_view> lines = split(text, '\n');
    PortSettings settings;
    if (!parseKind(&settings, split(lines.front(), ' '))) {
        return std::nullopt;
    }
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const std::vector<std::string_view> words = split(lines.at(i), ' ');
        const std::optional<LinkQuality> quality = parseQuality(words);
        if (!quality || (words.front() != "to-guest" && words.front() != "from-guest")) {
            return std::nullopt;
        }
        (words.front() == "to-guest" ? settings.toGuest : settings.fromGuest) = *quality;
    }
    return settings;
}

std::string PortSettings::toText() const
{
    std::string text;
    switch (kind) {
    case Kind::Open:
        text = "open";
        break;
    case Kind::Access:
        text = "access " + std::to_string(vlan);
        break;
    case Kind::Trunk:
        text = "trunk " + vlansText(vlans) + ' ' + std::to_string(vlan);
        break;
    case Kind::Mirror:
        text = card != 0 ? "mirror-card " + cardText(card) : "mirror-vlan " + std::to_string(vlan);
        break;
    case Kind::Silent:
        text = "silent";
        break;
    }
    return text + '\n' + qualityText("to-guest", toGuest) + qualityText("from-guest", fromGuest);
}

std::optional<std::bitset<PortSettings::MaxVlan + 1>> parseVlans(std::string_view text)
{
    std::bitset<PortSettings::MaxVlan + 1> vlans;
    for (const std::string_view part : split(text, ',')) {
        const std::size_t dash = part.find('-');
        const std::optional<unsigned> first = parseVlan(part.substr(0, dash));
        const std::optional<unsigned> last = dash == std::string_view::npos ? first : parseVlan(part.substr(dash + 1));
        if (!first || !last || *first > *last) {
            return std::nullopt;
        }
        for (unsigned vlan = *first; vlan <= *last; ++vlan) {
            vlans.set(vlan);
        }
    }
    return vlans;
}

std::string vlansText(const std::bitset<PortSettings::MaxVlan + 1> &vlans)
{
    std::string text;
    for (unsigned vlan = 1; vlan < vlans.size(); ++vlan) {
        if (!vlans.test(vlan)) {
            continue;
        }
        const unsigned first = vlan;
        while (vlan + 1 < vlans.size() && vlans.test(vlan + 1)) {
            ++vlan;
        }
        text += (text.empty() ? "" : ",") + std::to_string(first);
        if (vlan != first) {
            text += '-' + std::to_string(vlan);
        }
    }
    return text;
}

std::optional<std::uint64_t> parseCard(std::string_view text)
{
    const auto isDigit = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    };
    if (text.size() != PortSettings::CardDigits || !std::ranges::all_of(text, isDigit)) {
        return std::nullopt;
    }
    std::uint64_t card = 0;
    std::from_chars(text.data(), text.data() + text.size(), card, 16);
    return card != 0 ? std::optional(card) : std::nullopt;
}

std::string cardText(std::uint64_t card)
{
    constexpr std::string_view Digits = "0123456789abcdef";
    std::string text(PortSettings::CardDigits, '0');
    for (std::size_t i = text.size(); i > 0; --i) {
        text.at(i - 1) = Digits.at(card % 16);
        card /= 16;
    }
    return text;
}

} // namespace PlasmaVm
