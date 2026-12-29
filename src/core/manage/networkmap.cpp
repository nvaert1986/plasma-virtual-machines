// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/networkmap.h"

#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int FileVersion = 1;
constexpr qint64 MaxFileBytes = 4LL * 1024 * 1024;
constexpr qsizetype MaxPlaces = 20000;

constexpr double StepX = 210;
constexpr double RowY = 210;
constexpr int LongestRow = 12;

NetworkMap::Kind kindOf(NicBackend backend)
{
    return backend == NicBackend::Bridge ? NetworkMap::Kind::Bridge : backend == NicBackend::Internal ? NetworkMap::Kind::Internal : NetworkMap::Kind::Nat;
}

QStringList vlansOf(const NetworkPort &port)
{
    QStringList vlans;
    if (port.use == PortUse::Trunk) {
        vlans = port.trunk.split(u',', Qt::SkipEmptyParts);
    }
    if (port.use == PortUse::Mirror) {
        return port.mirror.vlan > 0 ? QStringList{QString::number(port.mirror.vlan)} : QStringList();
    }
    if (port.vlan > 0) {
        vlans.append(QString::number(port.vlan));
    }
    return vlans;
}

/// Puts @p keys next to each other, with the middle at zero.
void placeRow(QHash<QString, QPointF> &places, const QStringList &keys, double y, double step)
{
    double x = -step * static_cast<double>(keys.size() - 1) / 2;
    for (const QString &key : keys) {
        places.insert(key, QPointF(x, y));
        x += step;
    }
}

} // namespace

QString NetworkMap::keyOf(const QUuid &vm)
{
    return u"vm:"_s + Paths::uuidText(vm);
}

QString NetworkMap::keyOf(Kind kind, const QString &name)
{
    switch (kind) {
    case Kind::Nat:
        return u"nat"_s;
    case Kind::Bridge:
        return u"bridge:"_s + name;
    case Kind::Internal:
        break;
    }
    return u"internal:"_s + name;
}

QString NetworkMap::portText(const NetworkPort &port)
{
    switch (port.use) {
    case PortUse::All:
        return {};
    case PortUse::Vlan:
        return i18nc("a port of a switch, short", "VLAN %1", QString::number(port.vlan));
    case PortUse::Trunk:
        return i18nc("a port of a switch, short, with a list of VLANs", "trunk %1", port.trunk);
    case PortUse::Mirror:
        return i18nc("a port of a switch, short", "mirror");
    }
    return {};
}

NetworkMap NetworkMap::from(const QList<Source> &vms)
{
    NetworkMap map;
    for (const Source &vm : vms) {
        map.machines.append(Machine{vm.config->uuid, vm.folder, vm.config->name});
        for (const NicConfig &nic : vm.config->nics) {
            Card card{.vm = vm.config->uuid,
                      .id = nic.id,
                      .network = {},
                      .port = nic.backend == NicBackend::Internal ? nic.port : NetworkPort(),
                      .cable = nic.cable};
            card.isBad = card.port.toGuest != LinkQuality{} || card.port.fromGuest != LinkQuality{};
            if (nic.backend != NicBackend::None) {
                const Kind kind = kindOf(nic.backend);
                const QString name = kind == Kind::Bridge ? nic.bridge : kind == Kind::Internal ? nic.network : QString();
                card.network = keyOf(kind, name);
                auto network = std::ranges::find(map.networks, card.network, &Network::key);
                if (network == map.networks.end()) {
                    map.networks.append(Network{.key = card.network, .kind = kind, .name = name});
                    network = std::prev(map.networks.end());
                }
                if (kind == Kind::Internal && !nic.hostInterface.isEmpty() && !network->hostInterfaces.contains(nic.hostInterface)) {
                    network->hostInterfaces.append(nic.hostInterface);
                }
                const QStringList vlans = vlansOf(card.port);
                for (const QString &vlan : vlans) {
                    if (!network->vlans.contains(vlan)) {
                        network->vlans.append(vlan);
                    }
                }
            }
            map.cards.append(card);
        }
    }
    std::ranges::sort(map.networks, {}, [](const Network &network) {
        return std::pair(network.kind, network.name);
    });
    for (Network &network : map.networks) {
        std::ranges::sort(network.vlans, {}, [](const QString &vlan) {
            return vlan.section(u'-', 0, 0).toInt();
        });
    }
    return map;
}

QHash<QString, QPointF> NetworkMap::arrange() const
{
    QHash<QString, QPointF> places;
    QStringList middle;
    std::ranges::transform(networks, std::back_inserter(middle), &Network::key);

    // Near the middle of the networks a VM is in, so that few lines cross.
    struct Placed {
        QString key;
        double middle = 0;
        bool isConnected = false;
    };
    QList<Placed> connected;
    QStringList alone;
    for (const Machine &machine : machines) {
        double sum = 0;
        int count = 0;
        for (const Card &card : cards) {
            if (card.vm == machine.uuid && !card.network.isEmpty()) {
                sum += static_cast<double>(middle.indexOf(card.network));
                ++count;
            }
        }
        if (count == 0) {
            alone.append(keyOf(machine.uuid));
        } else {
            connected.append(Placed{keyOf(machine.uuid), sum / count, true});
        }
    }
    std::ranges::stable_sort(connected, {}, &Placed::middle);
    // In turn above and below, and in more rows when there are many.
    QList<QStringList> above(1);
    QList<QStringList> below(1);
    for (qsizetype i = 0; i < connected.size(); ++i) {
        QList<QStringList> &side = i % 2 == 0 ? above : below;
        if (side.last().size() >= LongestRow) {
            side.append(QStringList());
        }
        side.last().append(connected.at(i).key);
    }
    qsizetype widest = 1;
    for (const QList<QStringList> *side : {&above, &below}) {
        for (qsizetype row = 0; row < side->size(); ++row) {
            const double y = (side == &above ? -RowY : RowY) * static_cast<double>(row + 1);
            placeRow(places, side->at(row), y, StepX);
            widest = std::max(widest, side->at(row).size());
        }
    }
    const double step = middle.size() < 2 ? StepX : std::max(StepX, StepX * static_cast<double>(widest) / static_cast<double>(middle.size()));
    placeRow(places, middle, 0, step);
    for (qsizetype start = 0; start < alone.size(); start += LongestRow) {
        const qsizetype fullRows = start / LongestRow;
        const auto row = static_cast<double>(below.size() + 1 + fullRows);
        placeRow(places, alone.mid(start, LongestRow), RowY * row, StepX);
    }
    return places;
}

QString MapPlaces::filePath()
{
    return QDir(Paths::configDir()).filePath(u"network-map.json"_s);
}

Result<MapPlaces> MapPlaces::load()
{
    if (!QFileInfo::exists(filePath())) {
        return MapPlaces();
    }
    const Result<QByteArray> data = readFileLimited(filePath(), MaxFileBytes);
    return data ? fromJson(*data) : fail(data.error());
}

Result<MapPlaces> MapPlaces::fromJson(const QByteArray &data)
{
    const QJsonObject root = QJsonDocument::fromJson(data).object();
    const QJsonObject all = root.value("places"_L1).toObject();
    if (data.size() > MaxFileBytes || root.value("version"_L1).toInt() != FileVersion || all.size() > MaxPlaces) {
        return fail(ErrorCode::InvalidConfig, i18n("The file %1 is not valid.", filePath()));
    }
    MapPlaces result;
    for (auto it = all.begin(); it != all.end(); ++it) {
        const QJsonArray place = it.value().toArray();
        const QPointF point(place.at(0).toDouble(), place.at(1).toDouble());
        // One bad place is no reason to lose the others.
        if (place.size() == 2 && std::abs(point.x()) <= Furthest && std::abs(point.y()) <= Furthest) {
            result.places.insert(it.key(), point);
        }
    }
    return result;
}

QByteArray MapPlaces::toJson() const
{
    QJsonObject all;
    for (const auto &[key, place] : places.asKeyValueRange()) {
        all.insert(key, QJsonArray{std::round(place.x()), std::round(place.y())});
    }
    return QJsonDocument(QJsonObject{{u"version"_s, FileVersion}, {u"places"_s, all}}).toJson(QJsonDocument::Indented);
}

Status MapPlaces::save() const
{
    if (!QDir().mkpath(Paths::configDir())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", Paths::configDir()));
    }
    return writeFileAtomic(filePath(), toJson());
}

} // namespace PlasmaVm
