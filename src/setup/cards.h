// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/// The PCI cards of a computer and what speaks against giving one to a VM (CARD-1, CARD-2).
///
/// Without Qt, because the part of the application that runs as root judges with the same rules as the
/// list that the user chooses from (CARD-7).
namespace Cards
{

/// One function of a card, as in /sys/bus/pci/devices.
struct Function {
    /// Such as 0000:01:00.0.
    std::string address;
    std::uint32_t vendor = 0;
    std::uint32_t device = 0;
    /// Class, subclass and interface: 0x030000 is a graphics card.
    std::uint32_t type = 0;
    /// Empty when no driver has it.
    std::string driver;
    /// The number of its IOMMU group. Empty without an IOMMU.
    std::string group;
    /// How many parts it can have, and how many there are (CARD-11).
    int maxParts = 0;
    int parts = 0;
    /// For a part: the address of the function it is a part of.
    std::string partOf;

    friend bool operator==(const Function &, const Function &) = default;
};

enum class Obstacle : std::uint8_t {
    None,
    /// There is no card at the address, or another one than was chosen (CARD-4).
    NotThere,
    OtherCard,
    /// A bridge, a memory controller and other parts of the board, or a function beside one of those.
    Board,
    /// It is a part of another card, which is given as a part.
    IsPart,
    NoIommu,
    /// Detail: the address of the other card in the group.
    SharedGroup,
    /// The present picture comes from it.
    Screen,
    /// Detail: the names of the programs (CARD-9).
    OpenBy,
    /// Another VM has it.
    Taken,
    /// It cannot be divided, or its parts are all in use (CARD-12).
    CannotDivide,
    NoFreePart,
};

struct Judgement {
    Obstacle obstacle = Obstacle::None;
    std::string detail;

    friend bool operator==(const Judgement &, const Judgement &) = default;
};

/// The word for an obstacle that the part with rights gives to the application, and back.
[[nodiscard]] std::string_view word(Obstacle obstacle);
[[nodiscard]] Obstacle fromWord(std::string_view text);

/// Whether the function is something that a computer cannot do without, such as a bridge or a memory controller.
[[nodiscard]] bool isBoard(const Function &function);

/// Whether the text is an address such as 0000:01:00.0 and nothing else.
[[nodiscard]] bool isAddress(std::string_view text);
/// The address without the function: 0000:01:00.
[[nodiscard]] std::string slotOf(const std::string &address);

class Computer
{
public:
    /// Tests give a folder with an invented computer in it (TST-50).
    explicit Computer(std::string root = "/");

    /// Every function, by address.
    [[nodiscard]] std::vector<Function> all() const;
    /// The functions of the card at the address (CARD-3).
    [[nodiscard]] std::vector<Function> functionsOf(const std::string &address) const;
    /// The parts of a function, by number.
    [[nodiscard]] std::vector<Function> partsOf(const std::string &address) const;

    /// What speaks against giving the whole card. Disks on it are for the caller to look at.
    [[nodiscard]] Judgement judge(const std::string &address) const;
    /// What speaks against giving a part of it. Does not look for a free one.
    [[nodiscard]] Judgement judgeDividing(const std::string &address) const;
    /// Whether nothing here uses the part.
    [[nodiscard]] bool isFree(const Function &part) const;

    /// The disks on the card, such as sda.
    [[nodiscard]] std::vector<std::string> disksOf(const std::string &address) const;
    /// The network interfaces of the function, such as enp1s0f0.
    [[nodiscard]] std::vector<std::string> interfacesOf(const std::string &address) const;
    [[nodiscard]] bool isUp(const std::string &interface) const;

    /// The folder of the function in /sys.
    [[nodiscard]] std::string folder(const std::string &address) const;

private:
    [[nodiscard]] Function read(const std::string &address) const;
    [[nodiscard]] bool hasScreen(const Function &function) const;
    [[nodiscard]] std::vector<std::string> openedBy(const std::vector<std::string> &nodes) const;
    [[nodiscard]] std::vector<std::string> graphicsNodes(const Function &function) const;

    std::string m_root;
};

} // namespace Cards
