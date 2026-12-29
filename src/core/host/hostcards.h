// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "host/hostuse.h"
#include "util/result.h"

/// The PCI cards of this computer that a VM can get (CARD-1, CARD-2, CARD-11).
///
/// This only looks. The part of the application with rights judges with the same rules, and takes them.
namespace PlasmaVm::HostCards
{

struct Card {
    /// The first function, such as 0000:01:00.0.
    QString address;
    QString vendorId;
    QString productId;
    /// Maker and type, from the list of the system.
    QString name;
    /// Such as "Network card".
    QString kind;
    QList<int> functions;
    /// The drivers that have it now.
    QStringList drivers;
    bool isNetwork = false;
    /// Two of its functions are in one IOMMU group, so they can only have one view of the memory together.
    bool sharesGroup = false;
    /// How many parts it can have, how many there are, and how many of those nobody uses.
    int maxParts = 0;
    int parts = 0;
    int freeParts = 0;
    /// Why it cannot go as a whole, or as a part. Empty when it can.
    QString problem;
    QString partProblem;
    /// What stops working here while a VM has the whole card. Empty when nothing important does.
    QString consequence;

    friend bool operator==(const Card &, const Card &) = default;
};

/// All cards, without the parts of cards and what belongs to the board.
[[nodiscard]] QList<Card> read(const HostUse::Source &source);

/// What this computer misses for giving cards to a VM at all, and what to do about it (CARD-5). Empty when nothing is missing.
struct Missing {
    QString text;
    QString advice;
};
[[nodiscard]] std::optional<Missing> missing(const HostUse::Source &source);

/// The place without the part that is the same for all, such as 01:00.0.
[[nodiscard]] QString shortAddress(const QString &address);
/// Name and place, for the user.
[[nodiscard]] QString title(const Card &card);
[[nodiscard]] QString title(const CardConfig &card);

/// The card that @p text names: 01:00.0 or 0000:01:00.0.
[[nodiscard]] Result<Card> find(const QList<Card> &cards, const QString &text);
/// The settings for giving it, without a place in the guest. A network card needs a MAC address for a part.
[[nodiscard]] CardConfig choice(const Card &card, bool part, int makeParts, const QString &mac);
/// What the user must know before (spec 016, chapter 4).
[[nodiscard]] QString warning(const Card &card, bool part);

/// Finds the card of a VM and checks that it is the same one, and can go (CARD-2, CARD-4).
[[nodiscard]] Status check(const CardConfig &wanted, const QList<Card> &cards, bool guestIommu = false);

/// The text for a word of the part with rights, such as "shared-group".
[[nodiscard]] QString problemText(const QString &word, const QString &title, const QString &detail);

/// The names in a list as pci.ids for vendor:device pairs, such as 8086:10c9. Exposed for the tests.
[[nodiscard]] QHash<QString, QString> parseNames(const QByteArray &list, const QSet<QString> &wanted);

/// A graphics card that can draw for a guest (GL-3).
struct Renderer {
    QString address;
    QString name;
    /// Such as /dev/dri/renderD128.
    QString node;
    /// The present screen is on it.
    bool isMain = false;

    friend bool operator==(const Renderer &, const Renderer &) = default;
};
/// The one of the screen comes first.
[[nodiscard]] QList<Renderer> renderers(const HostUse::Source &source);
/// The node of the one that draws for a VM. Empty when there is none.
[[nodiscard]] QString renderNode(const VideoConfig &video, const QList<Renderer> &renderers);

} // namespace PlasmaVm::HostCards
