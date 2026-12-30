// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/hostcards.h"

#include "setup/cards.h"
#include "util/fileio.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace PlasmaVm::HostCards
{

namespace
{

constexpr qint64 MaxNamesBytes = 16LL * 1024 * 1024;
constexpr qint64 MaxModulesBytes = 8LL * 1024 * 1024;
constexpr quint32 NetworkKind = 0x02;
constexpr quint32 GraphicsKind = 0x03;

QString text(const std::string &value)
{
    return QString::fromStdString(value);
}

QString hex(quint32 number)
{
    return u"%1"_s.arg(number, 4, 16, QLatin1Char('0'));
}

QString idsOf(const Cards::Function &function)
{
    return hex(function.vendor) + u':' + hex(function.device);
}

QString kindOf(quint32 type)
{
    constexpr quint32 Usb = 0x0c03;
    constexpr quint32 Nvme = 0x0108;
    if (type >> 8U == Usb) {
        return i18nc("a kind of PCI card", "USB controller");
    }
    if (type >> 8U == Nvme) {
        return i18nc("a kind of PCI card", "NVMe drive");
    }
    switch (type >> 16U) {
    case 0x01:
        return i18nc("a kind of PCI card", "Drive controller");
    case NetworkKind:
        return i18nc("a kind of PCI card", "Network card");
    case GraphicsKind:
        return i18nc("a kind of PCI card", "Graphics card");
    case 0x04:
        return i18nc("a kind of PCI card", "Sound or video card");
    case 0x0d:
        return i18nc("a kind of PCI card", "Wireless card");
    case 0x12:
        return i18nc("a kind of PCI card", "Accelerator");
    default:
        return i18nc("a kind of PCI card", "Card");
    }
}

QHash<QString, QString> readNames(const QString &root, const QSet<QString> &wanted)
{
    const std::array places{u"usr/share/hwdata/pci.ids"_s, u"usr/share/misc/pci.ids"_s};
    for (const QString &place : places) {
        if (const Result<QByteArray> list = readFileLimited(QDir(root).filePath(place), MaxNamesBytes)) {
            return parseNames(*list, wanted);
        }
    }
    return {};
}

QString nameOf(const QHash<QString, QString> &names, const Cards::Function &function)
{
    const QString ids = idsOf(function);
    return names.value(ids, i18n("Unknown card %1", ids));
}

QSet<QString> idsOf(const std::vector<Cards::Function> &functions)
{
    QSet<QString> ids;
    for (const Cards::Function &function : functions) {
        ids.insert(idsOf(function));
    }
    return ids;
}

bool isOfBoard(const Cards::Computer &computer, const Cards::Function &function)
{
    return std::ranges::any_of(computer.functionsOf(function.address), Cards::isBoard);
}

QString judged(const Cards::Judgement &judgement, const QString &title)
{
    if (judgement.obstacle == Cards::Obstacle::None) {
        return {};
    }
    return problemText(QString::fromLatin1(Cards::word(judgement.obstacle).data(), static_cast<qsizetype>(Cards::word(judgement.obstacle).size())),
                       title,
                       text(judgement.detail));
}

} // namespace

QHash<QString, QString> parseNames(const QByteArray &list, const QSet<QString> &wanted)
{
    QHash<QString, QString> names;
    QByteArray vendor;
    QString maker;
    qsizetype start = 0;
    while (start < list.size() && names.size() < wanted.size()) {
        qsizetype end = list.indexOf('\n', start);
        end = end < 0 ? list.size() : end;
        const QByteArrayView line = QByteArrayView(list).sliced(start, end - start);
        start = end + 1;
        // Vendors start at the beginning of the line, their cards after one tab, and variants after two. The classes at the end
        // of the file start with a letter C.
        const bool isCard = line.startsWith('\t');
        const QByteArrayView content = isCard ? line.sliced(1) : line;
        if (line.startsWith('#')) {
            // Also in the middle of the cards of a vendor.
            continue;
        }
        if (content.size() < 7 || content.startsWith('\t') || content.at(1) == ' ' || content.sliced(4, 2) != "  ") {
            if (!isCard) {
                vendor.clear();
            }
            continue;
        }
        const QByteArray id = content.first(4).toByteArray();
        const QString name = QString::fromUtf8(content.sliced(6)).simplified();
        if (!isCard) {
            vendor = id;
            maker = name;
        } else if (const QString ids = QString::fromLatin1(vendor + ':' + id); !vendor.isEmpty() && wanted.contains(ids)) {
            names.insert(ids, maker + u' ' + name);
        }
    }
    return names;
}

QString shortAddress(const QString &address)
{
    return address.startsWith("0000:"_L1) ? address.sliced(5) : address;
}

QString title(const Card &card)
{
    return i18nc("the name of a card and its place", "%1 (%2)", card.name, shortAddress(card.address));
}

QString title(const CardConfig &card)
{
    const QString name = card.name.isEmpty() ? card.vendorId + u':' + card.productId : card.name;
    return i18nc("the name of a card and its place", "%1 (%2)", name, shortAddress(card.address));
}

QString problemText(const QString &word, const QString &title, const QString &detail)
{
    if (word == u"disk"_s) {
        return i18n("This computer uses the disk %1 on the card %2.", detail, title);
    }
    if (word == u"divided"_s) {
        return i18n("The card %1 is divided into parts. Give a part of it, or take the parts away first.", title);
    }
    if (word == u"port-off"_s) {
        return i18n("The network interface %1 of the card %2 is switched off, and its parts only work while it is on.", detail, title);
    }
    if (word == u"no-vfio"_s) {
        return i18n("The kernel of this computer cannot give cards to virtual machines. It needs the option CONFIG_VFIO_PCI.");
    }
    switch (Cards::fromWord(word.toStdString())) {
    case Cards::Obstacle::NotThere:
        return i18n("The card %1 is not in this computer.", title);
    case Cards::Obstacle::OtherCard:
        return i18n("There is another card now where %1 was. Remove it from the virtual machine and choose the card again.", title);
    case Cards::Obstacle::Board:
        return i18n("%1 is built into the board of this computer, together with parts that it cannot do without.", title);
    case Cards::Obstacle::IsPart:
        return i18n("%1 is a part of the card %2. Choose that card, and give a part of it.", title, shortAddress(detail));
    case Cards::Obstacle::NoIommu:
        return i18n("The card %1 cannot be closed off from the memory of this computer, because the IOMMU does not work.", title);
    case Cards::Obstacle::SharedGroup:
        return i18n("The card %1 cannot go alone, because the board connects it together with the card %2. Another slot can help.",
                    title,
                    shortAddress(detail));
    case Cards::Obstacle::Screen:
        return i18n("The present screen of this computer is on the card %1.", title);
    case Cards::Obstacle::OpenBy:
        return i18n(
            "These programs use the card %1: %2. A driver can hang when it is taken away from them. Reserve the card for virtual machines when the "
            "computer starts; the manual says how.",
            title,
            detail);
    case Cards::Obstacle::Taken:
        return i18n("Another virtual machine has the card %1.", title);
    case Cards::Obstacle::CannotDivide:
        return i18n("The card %1 cannot be divided, or its driver does not support it.", title);
    case Cards::Obstacle::NoFreePart:
        return i18np("The one part of the card %2 is in use.", "All %1 parts of the card %2 are in use.", detail.toInt(), title);
    case Cards::Obstacle::None:
        break;
    }
    return i18n("The card %1 cannot be given: %2", title, word);
}

QList<Card> read(const HostUse::Source &source)
{
    const Cards::Computer computer(source.root.toStdString());
    const std::vector<Cards::Function> functions = computer.all();
    const QHash<QString, QString> names = readNames(source.root, idsOf(functions));
    const HostUse::State use = HostUse::read(source);

    QList<Card> cards;
    for (const Cards::Function &function : functions) {
        if (!function.partOf.empty() || Cards::isBoard(function)) {
            continue;
        }
        // Beside a part of the board, each function is something of its own, such as the network and the sound of a laptop.
        const bool isBesideBoard = isOfBoard(computer, function);
        const bool isFirst = std::ranges::none_of(cards, [&function](const Card &card) {
            return Cards::slotOf(card.address.toStdString()) == Cards::slotOf(function.address);
        });
        if (!isFirst && !isBesideBoard) {
            continue;
        }
        Card card;
        card.address = text(function.address);
        card.vendorId = hex(function.vendor);
        card.productId = hex(function.device);
        card.name = nameOf(names, function);
        card.kind = kindOf(function.type);
        card.isNetwork = function.type >> 16U == NetworkKind;
        card.maxParts = function.maxParts;
        card.parts = function.parts;
        const std::vector<Cards::Function> parts = computer.partsOf(function.address);
        card.freeParts = static_cast<int>(std::ranges::count_if(parts, [&computer](const Cards::Function &part) {
            return computer.isFree(part);
        }));

        card.problem = judged(computer.judge(function.address), title(card));
        QStringList interfaces;
        QSet<QString> groups;
        for (const Cards::Function &one : isBesideBoard ? std::vector{function} : computer.functionsOf(function.address)) {
            card.sharesGroup = card.sharesGroup || groups.contains(text(one.group));
            groups.insert(text(one.group));
            card.functions.append(text(one.address).last(1).toInt());
            if (const QString driver = text(one.driver); !driver.isEmpty() && !card.drivers.contains(driver)) {
                card.drivers.append(driver);
            }
            for (const std::string &disk : computer.disksOf(one.address)) {
                if (card.problem.isEmpty() && !HostUse::usesOf(use, text(disk)).isEmpty()) {
                    card.problem = problemText(u"disk"_s, title(card), text(disk));
                }
            }
            if (one.parts > 0 && card.problem.isEmpty()) {
                card.problem = problemText(u"divided"_s, title(card), {});
            }
            for (const std::string &interface : computer.interfacesOf(one.address)) {
                if (computer.isUp(interface)) {
                    interfaces.append(text(interface));
                }
            }
        }
        if (!interfaces.isEmpty()) {
            card.consequence = i18n("This computer has no network over %1 while the virtual machine runs.", interfaces.join(u", "_s));
        } else if (function.type >> 8U == 0x0c03) {
            card.consequence = i18n("Everything that is plugged into the ports of this USB controller goes to the virtual machine, also a keyboard or mouse.");
        }
        if (function.maxParts > 0) {
            card.partProblem = judged(computer.judgeDividing(function.address), title(card));
            if (card.partProblem.isEmpty() && card.isNetwork && interfaces.isEmpty()) {
                const std::vector<std::string> all = computer.interfacesOf(function.address);
                card.partProblem = problemText(u"port-off"_s, title(card), all.empty() ? QString() : text(all.front()));
            }
        }
        cards.append(card);
    }
    return cards;
}

std::optional<Missing> missing(const HostUse::Source &source)
{
    const QDir root(source.root);
    if (QDir(root.filePath(u"sys/kernel/iommu_groups"_s)).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty()) {
        return Missing{i18n("The IOMMU does not work, which keeps a card away from the memory of this computer."),
                       i18n("Switch on VT-d or AMD-Vi in the settings of the BIOS. The kernel needs CONFIG_INTEL_IOMMU or CONFIG_AMD_IOMMU, and for "
                            "Intel the option intel_iommu=on when it is not on by default.")};
    }
    if (QFileInfo::exists(root.filePath(u"sys/bus/pci/drivers/vfio-pci"_s))) {
        return {};
    }
    // The kernel refuses to read this with a large buffer.
    const QString release = QString::fromLatin1(readFileLimited(root.filePath(u"proc/sys/kernel/osrelease"_s), 256).value_or(QByteArray())).trimmed();
    const Result<QByteArray> modules = readFileLimited(root.filePath(u"lib/modules/%1/modules.dep"_s.arg(release)), MaxModulesBytes);
    if (modules && modules->contains("/vfio-pci.ko")) {
        return {};
    }
    return Missing{i18n("The kernel of this computer cannot give cards to virtual machines."),
                   i18n("Build the kernel with CONFIG_VFIO, CONFIG_VFIO_PCI and, for cards that can be divided, CONFIG_PCI_IOV.")};
}

Result<Card> find(const QList<Card> &cards, const QString &text)
{
    const QString address = text.count(u':') == 1 ? u"0000:"_s + text : text;
    auto found = std::ranges::find(cards, address, &Card::address);
    if (found == cards.end()) {
        found = std::ranges::find_if(cards, [&address](const Card &card) {
            return address.size() > 2 && address.first(address.size() - 2) == card.address.first(card.address.size() - 2);
        });
    }
    if (found == cards.end()) {
        return fail(ErrorCode::NotFound, i18n("This computer has no card %1 that could be given.", text), {i18n("To see them: plasma-vm card list")});
    }
    return *found;
}

CardConfig choice(const Card &card, bool part, int makeParts, const QString &mac)
{
    CardConfig config;
    config.address = card.address;
    config.vendorId = card.vendorId;
    config.productId = card.productId;
    config.name = card.name;
    config.part = part;
    if (part) {
        config.makeParts = std::clamp(makeParts, 1, std::clamp(card.maxParts, 1, Limits::MaxCardParts));
        config.mac = card.isNetwork ? mac : QString();
    } else {
        config.functions = card.functions;
    }
    return config;
}

QString warning(const Card &card, bool part)
{
    const QString rights = i18n("At each start an administrator has to give the password.");
    if (part) {
        return i18n("The virtual machine gets a part of the card %1, and this computer keeps the card.", title(card)) + u' ' + rights;
    }
    QStringList texts{i18n("While the virtual machine runs, this computer cannot use the card %1.", title(card))};
    if (!card.consequence.isEmpty()) {
        texts.append(card.consequence);
    }
    texts.append(rights);
    texts.append(i18n("Only give a card to a guest that you trust: some cards let a guest change their firmware, which this computer uses again afterwards."));
    return texts.join(u' ');
}

Status check(const CardConfig &wanted, const QList<Card> &cards, bool guestIommu)
{
    const auto found = std::ranges::find(cards, wanted.address, &Card::address);
    if (found == cards.end()) {
        return fail(ErrorCode::Preflight, problemText(u"not-there"_s, title(wanted), {}));
    }
    if (found->vendorId != wanted.vendorId || found->productId != wanted.productId || (!wanted.part && found->functions != wanted.functions)) {
        return fail(ErrorCode::Preflight, problemText(u"other-card"_s, title(wanted), {}));
    }
    if (guestIommu && !wanted.part && found->sharesGroup) {
        // An IOMMU in the guest gives each function its own view of the memory, and that of this computer knows only one for all.
        return fail(ErrorCode::Preflight,
                    i18n("The card %1 has several functions that this computer cannot keep apart, so it cannot be used together with an IOMMU for the guest. "
                         "Switch off the IOMMU in the settings of the virtual machine.",
                         title(wanted)));
    }
    if (wanted.part && found->maxParts == 0) {
        return fail(ErrorCode::Preflight, problemText(u"cannot-divide"_s, title(wanted), {}));
    }
    if (const QString problem = wanted.part ? found->partProblem : found->problem; !problem.isEmpty()) {
        return fail(ErrorCode::Preflight, problem);
    }
    if (wanted.part && found->parts > 0 && found->freeParts == 0) {
        return fail(ErrorCode::Preflight, problemText(u"no-free-part"_s, title(wanted), QString::number(found->parts)));
    }
    return {};
}

QList<Renderer> renderers(const HostUse::Source &source)
{
    const Cards::Computer computer(source.root.toStdString());
    std::vector<Cards::Function> functions = computer.all();
    std::erase_if(functions, [](const Cards::Function &function) {
        return function.type >> 16U != GraphicsKind;
    });
    const QHash<QString, QString> names = readNames(source.root, idsOf(functions));
    QList<Renderer> found;
    for (const Cards::Function &function : functions) {
        const QString folder = text(computer.folder(function.address));
        const QStringList nodes = QDir(folder + u"/drm"_s).entryList({u"renderD*"_s}, QDir::Dirs | QDir::NoDotAndDotDot);
        if (nodes.isEmpty()) {
            continue;
        }
        found.append(
            {text(function.address), nameOf(names, function), u"/dev/dri/"_s + nodes.constFirst(), HostUse::readLine(folder + u"/boot_vga"_s) == u"1"_s});
    }
    std::ranges::stable_sort(found, std::ranges::greater(), &Renderer::isMain);
    return found;
}

QString renderNode(const VideoConfig &video, const QList<Renderer> &renderers)
{
    if (video.renderCard.isEmpty()) {
        return renderers.isEmpty() ? QString() : renderers.constFirst().node;
    }
    const auto chosen = std::ranges::find(renderers, video.renderCard, &Renderer::address);
    return chosen != renderers.end() ? chosen->node : QString();
}

} // namespace PlasmaVm::HostCards
