// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "cards.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <set>
#include <system_error>
#include <utility>

namespace Cards
{

namespace
{

namespace fs = std::filesystem;

constexpr std::string_view HexDigits = "0123456789abcdef";
constexpr std::size_t MaxLine = 4096;

constexpr std::array Words{
    std::pair{Obstacle::NotThere, std::string_view("not-there")},
    std::pair{Obstacle::OtherCard, std::string_view("other-card")},
    std::pair{Obstacle::Board, std::string_view("board")},
    std::pair{Obstacle::IsPart, std::string_view("is-part")},
    std::pair{Obstacle::NoIommu, std::string_view("no-iommu")},
    std::pair{Obstacle::SharedGroup, std::string_view("shared-group")},
    std::pair{Obstacle::Screen, std::string_view("screen")},
    std::pair{Obstacle::OpenBy, std::string_view("open-by")},
    std::pair{Obstacle::Taken, std::string_view("taken")},
    std::pair{Obstacle::CannotDivide, std::string_view("cannot-divide")},
    std::pair{Obstacle::NoFreePart, std::string_view("no-free-part")},
};

/// The first line of a small file, or nothing.
std::string line(const std::string &path)
{
    std::ifstream file(path);
    std::string text;
    std::getline(file, text);
    if (text.size() > MaxLine) {
        text.clear();
    }
    return text;
}

std::uint32_t number(std::string_view text, int base = 10)
{
    if (base == 16 && text.starts_with("0x")) {
        text.remove_prefix(2);
    }
    std::uint32_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    return error == std::errc() && end == text.data() + text.size() ? value : 0;
}

/// Where a link points to, without the folders before it. Empty without the link.
std::string linkName(const std::string &path)
{
    std::error_code error;
    const fs::path target = fs::read_symlink(path, error);
    return error ? std::string() : target.filename().string();
}

/// What is in a folder, sorted. Empty without the folder.
std::vector<std::string> names(const std::string &folder)
{
    std::vector<std::string> found;
    std::error_code error;
    for (fs::directory_iterator entry(folder, fs::directory_options::skip_permission_denied, error), end; !error && entry != end; entry.increment(error)) {
        found.push_back(entry->path().filename().string());
    }
    std::ranges::sort(found);
    return found;
}

bool isGraphics(const Function &function)
{
    return function.type >> 16U == 0x03;
}

bool isBridge(const Function &function)
{
    return function.type >> 8U == 0x0604;
}

std::string joined(const std::vector<std::string> &texts)
{
    std::string all;
    for (const std::string &text : texts) {
        all += (all.empty() ? "" : ", ") + text;
    }
    return all;
}

} // namespace

std::string_view word(Obstacle obstacle)
{
    const auto *const found = std::ranges::find(Words, obstacle, &std::pair<Obstacle, std::string_view>::first);
    return found == Words.end() ? std::string_view("none") : found->second;
}

Obstacle fromWord(std::string_view text)
{
    const auto *const found = std::ranges::find(Words, text, &std::pair<Obstacle, std::string_view>::second);
    return found == Words.end() ? Obstacle::None : found->first;
}

bool isBoard(const Function &function)
{
    const std::uint32_t kind = function.type >> 16U;
    const std::uint32_t exact = function.type >> 8U;
    constexpr std::uint32_t SmBus = 0x0c05;
    constexpr std::uint32_t OtherCommunication = 0x0780;
    // On the first bus these are in the chipset: the I2C controller of a touchpad, the sensors and the control of the
    // temperature. On another bus they can be a card in a slot, such as one with serial ports.
    constexpr std::uint32_t OtherSerialBus = 0x0c80;
    if (function.address.find(":00:") == 4 && (kind == 0x07 || kind == 0x11 || exact == OtherSerialBus)) {
        return true;
    }
    return kind == 0x05 || kind == 0x06 || kind == 0x08 || kind == 0x0b || exact == SmBus || exact == OtherCommunication;
}

bool isAddress(std::string_view text)
{
    constexpr std::string_view Form = "xxxx:xx:xx.7";
    if (text.size() != Form.size()) {
        return false;
    }
    for (std::size_t i = 0; i < Form.size(); ++i) {
        const char wanted = Form.at(i);
        const char given = text.at(i);
        const bool right = wanted == 'x' ? HexDigits.contains(given) : wanted == '7' ? given >= '0' && given <= '7' : given == wanted;
        if (!right) {
            return false;
        }
    }
    return true;
}

std::string slotOf(const std::string &address)
{
    return address.substr(0, address.rfind('.'));
}

Computer::Computer(std::string root)
    : m_root(std::move(root))
{
    if (!m_root.ends_with('/')) {
        m_root += '/';
    }
}

std::string Computer::folder(const std::string &address) const
{
    return m_root + "sys/bus/pci/devices/" + address;
}

Function Computer::read(const std::string &address) const
{
    const std::string place = folder(address) + '/';
    return {
        .address = address,
        .vendor = number(line(place + "vendor"), 16),
        .device = number(line(place + "device"), 16),
        .type = number(line(place + "class"), 16),
        .driver = linkName(place + "driver"),
        .group = linkName(place + "iommu_group"),
        .maxParts = static_cast<int>(number(line(place + "sriov_totalvfs"))),
        .parts = static_cast<int>(number(line(place + "sriov_numvfs"))),
        .partOf = linkName(place + "physfn"),
    };
}

std::vector<Function> Computer::all() const
{
    std::vector<Function> found;
    for (const std::string &name : names(m_root + "sys/bus/pci/devices")) {
        if (isAddress(name)) {
            found.push_back(read(name));
        }
    }
    return found;
}

std::vector<Function> Computer::functionsOf(const std::string &address) const
{
    std::vector<Function> functions = all();
    std::erase_if(functions, [&address](const Function &function) {
        // Parts can have an address beside the card, and are given one by one.
        return slotOf(function.address) != slotOf(address) || !function.partOf.empty();
    });
    return functions;
}

std::vector<Function> Computer::partsOf(const std::string &address) const
{
    std::vector<Function> parts;
    const int count = static_cast<int>(number(line(folder(address) + "/sriov_numvfs")));
    for (int i = 0; i < count; ++i) {
        const std::string part = linkName(folder(address) + "/virtfn" + std::to_string(i));
        if (isAddress(part)) {
            parts.push_back(read(part));
        }
    }
    return parts;
}

std::vector<std::string> Computer::graphicsNodes(const Function &function) const
{
    std::vector<std::string> nodes;
    for (const std::string &name : names(folder(function.address) + "/drm")) {
        nodes.push_back("/dev/dri/" + name);
    }
    if (function.driver == "nvidia") {
        // Its driver has nodes of its own.
        std::ifstream information(m_root + "proc/driver/nvidia/gpus/" + function.address + "/information");
        for (std::string text; std::getline(information, text);) {
            if (text.starts_with("Device Minor:")) {
                const std::size_t start = text.find_first_of("0123456789");
                nodes.push_back("/dev/nvidia" + (start == std::string::npos ? "0" : text.substr(start)));
            }
        }
    }
    return nodes;
}

bool Computer::hasScreen(const Function &function) const
{
    const std::string place = folder(function.address) + '/';
    if (line(place + "boot_vga") == "1") {
        return true;
    }
    const fs::path cards = fs::path(place) / "drm";
    for (const std::string &card : names(cards.string())) {
        for (const std::string &connector : names((cards / card).string())) {
            const fs::path output = cards / card / connector;
            if (connector.starts_with(card + '-') && line((output / "status").string()) == "connected" && line((output / "enabled").string()) == "enabled") {
                return true;
            }
        }
    }
    return false;
}

std::vector<std::string> Computer::openedBy(const std::vector<std::string> &nodes) const
{
    std::set<std::string> programs;
    if (nodes.empty()) {
        return {};
    }
    for (const std::string &process : names(m_root + "proc")) {
        if (process.find_first_not_of("0123456789") != std::string::npos) {
            continue;
        }
        const fs::path place = fs::path(m_root) / "proc" / process / "fd";
        const std::vector<std::string> files = names(place.string());
        const bool uses = std::ranges::any_of(files, [&place, &nodes](const std::string &file) {
            std::error_code error;
            const fs::path target = fs::read_symlink(place / file, error);
            return !error && std::ranges::contains(nodes, target.string());
        });
        if (uses) {
            programs.insert(line((fs::path(m_root) / "proc" / process / "comm").string()));
        }
    }
    return {programs.begin(), programs.end()};
}

Judgement Computer::judge(const std::string &address) const
{
    const std::vector<Function> everything = all();
    const auto chosen = std::ranges::find(everything, address, &Function::address);
    if (chosen == everything.end()) {
        return {.obstacle = Obstacle::NotThere, .detail = {}};
    }
    if (!chosen->partOf.empty()) {
        return {.obstacle = Obstacle::IsPart, .detail = chosen->partOf};
    }
    const std::vector<Function> functions = functionsOf(address);
    if (std::ranges::any_of(functions, isBoard)) {
        return {.obstacle = Obstacle::Board, .detail = {}};
    }
    for (const Function &function : functions) {
        if (function.group.empty()) {
            return {.obstacle = Obstacle::NoIommu, .detail = {}};
        }
        // The kernel gives a group to one user as a whole. Bridges between it and the processor may stay.
        const auto other = std::ranges::find_if(everything, [&function, &functions](const Function &present) {
            return present.group == function.group && !isBridge(present) && !std::ranges::contains(functions, present.address, &Function::address);
        });
        if (other != everything.end()) {
            return {.obstacle = Obstacle::SharedGroup, .detail = other->address};
        }
    }
    for (const Function &function : functions) {
        if (function.driver == "vfio-pci" && !openedBy({"/dev/vfio/" + function.group}).empty()) {
            return {.obstacle = Obstacle::Taken, .detail = {}};
        }
        if (!isGraphics(function)) {
            continue;
        }
        if (hasScreen(function)) {
            return {.obstacle = Obstacle::Screen, .detail = {}};
        }
        if (const std::vector<std::string> programs = openedBy(graphicsNodes(function)); !programs.empty()) {
            return {.obstacle = Obstacle::OpenBy, .detail = joined(programs)};
        }
    }
    return {};
}

Judgement Computer::judgeDividing(const std::string &address) const
{
    if (!isAddress(address) || !std::ranges::contains(names(m_root + "sys/bus/pci/devices"), address)) {
        return {.obstacle = Obstacle::NotThere, .detail = {}};
    }
    const Function function = read(address);
    if (function.maxParts == 0) {
        return {.obstacle = Obstacle::CannotDivide, .detail = {}};
    }
    if (function.group.empty()) {
        return {.obstacle = Obstacle::NoIommu, .detail = {}};
    }
    return {};
}

bool Computer::isFree(const Function &part) const
{
    if (part.driver.empty()) {
        return true;
    }
    if (part.driver == "vfio-pci") {
        return false;
    }
    const std::vector<std::string> interfaces = interfacesOf(part.address);
    return !interfaces.empty() && std::ranges::none_of(interfaces, [this](const std::string &interface) {
        return isUp(interface);
    });
}

std::vector<std::string> Computer::disksOf(const std::string &address) const
{
    std::vector<std::string> disks;
    std::error_code error;
    const std::string place = fs::canonical(folder(address), error).string() + '/';
    if (error) {
        return disks;
    }
    for (const std::string &name : names(m_root + "sys/class/block")) {
        const std::string disk = m_root + "sys/class/block/" + name;
        const std::string path = fs::canonical(disk, error).string();
        if (!error && path.starts_with(place) && !fs::exists(disk + "/partition", error)) {
            disks.push_back(name);
        }
    }
    return disks;
}

std::vector<std::string> Computer::interfacesOf(const std::string &address) const
{
    return names(folder(address) + "/net");
}

bool Computer::isUp(const std::string &interface) const
{
    constexpr std::uint32_t Up = 0x1;
    return (number(line(m_root + "sys/class/net/" + interface + "/flags"), 16) & Up) != 0;
}

} // namespace Cards
