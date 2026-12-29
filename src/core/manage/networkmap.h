// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QHash>
#include <QList>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QUuid>

namespace PlasmaVm
{

/// The virtual machines and the networks between them, to draw (MAP-1). It only describes: nothing here
/// changes a VM or the network of the computer.
struct NetworkMap {
    enum class Kind {
        /// NAT of each VM on its own. VMs do not reach each other through it.
        Nat,
        Bridge,
        Internal,
    };

    struct Machine {
        QUuid uuid;
        QString folder;
        QString name;

        friend bool operator==(const Machine &, const Machine &) = default;
    };

    struct Network {
        /// Stays the same as long as the network has this name.
        QString key;
        Kind kind = Kind::Nat;
        /// Empty for NAT.
        QString name = {};
        /// With which this computer takes part, which makes it a host-only network.
        QStringList hostInterfaces = {};
        /// All VLANs that its ports name, such as "10", "20-30".
        QStringList vlans = {};

        friend bool operator==(const Network &, const Network &) = default;
    };

    struct Card {
        QUuid vm;
        QString id;
        /// Key of its network, or empty when it is not connected.
        QString network;
        NetworkPort port;
        bool cable = true;
        /// Whether its cable is made worse on purpose.
        bool isBad = false;

        friend bool operator==(const Card &, const Card &) = default;
    };

    QList<Machine> machines;
    QList<Network> networks;
    QList<Card> cards;

    /// One VM to draw. Those that cannot be read, and templates, are left out by the caller.
    struct Source {
        QString folder;
        const VmConfig *config = nullptr;
    };
    [[nodiscard]] static NetworkMap from(const QList<Source> &vms);

    [[nodiscard]] static QString keyOf(const QUuid &vm);
    [[nodiscard]] static QString keyOf(Kind kind, const QString &name);
    /// The use of a port in a few characters, or empty.
    [[nodiscard]] static QString portText(const NetworkPort &port);

    /// Where everything goes without the user: networks in the middle, VMs above and below them.
    [[nodiscard]] QHash<QString, QPointF> arrange() const;

    friend bool operator==(const NetworkMap &, const NetworkMap &) = default;
};

/// Where the user put things in the drawing (MAP-4).
class MapPlaces
{
public:
    static constexpr double Furthest = 20000;

    [[nodiscard]] static QString filePath();
    /// A file that does not exist has no places.
    [[nodiscard]] static Result<MapPlaces> load();
    [[nodiscard]] static Result<MapPlaces> fromJson(const QByteArray &data);
    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] Status save() const;

    QHash<QString, QPointF> places;

    friend bool operator==(const MapPlaces &, const MapPlaces &) = default;
};

} // namespace PlasmaVm
