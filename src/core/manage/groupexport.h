// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/groups.h"
#include "registry/registry.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QUuid>

/// A group of virtual machines in one file, with its networks and its order (GRP-1 to GRP-3).
///
/// The file is a tar archive that is not compressed: a description, and then a `.pvm` file for each VM as
/// VmExport makes it. Each of those is checked as if it came alone.
namespace PlasmaVm::GroupExport
{

/// The first file in the archive, by which it is recognised.
inline constexpr QLatin1StringView DescriptionName("group.json");
inline constexpr int MaxMembers = 200;

struct Description {
    struct Member {
        QString name;
        /// Its number in the file. The settings of the VM have to say the same.
        QUuid uuid;
        GroupStep step = {};

        friend bool operator==(const Member &, const Member &) = default;
    };
    QString name;
    /// The internal networks of the VMs.
    QStringList networks;
    /// In the order of the archive.
    QList<Member> members;

    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] static Result<Description> fromJson(const QByteArray &data);

    friend bool operator==(const Description &, const Description &) = default;
};

/// What the file does not have, with the name of the VM before it.
[[nodiscard]] QStringList leftOut(const QList<KnownVm> &vms);

/// Writes the VMs of @p group, which are all off, to @p file. An existing file is replaced only when all went well.
[[nodiscard]] Status exportTo(const QString &group, const QList<KnownVm> &vms, const Groups &groups, const QString &file, const TaskControl &control = {});

/// Reads the description only.
[[nodiscard]] Result<Description> inspect(const QString &file);

/// The names that the networks of the file get here: another one when this computer has a network with that name,
/// so that nothing is connected to each other that was not (GRP-2).
[[nodiscard]] QHash<QString, QString> newNetworks(const Description &description);
/// The name that the group gets here when the user does not choose one.
[[nodiscard]] QString freeGroupName(const QString &name);

struct ImportRequest {
    QString file;
    /// Of the group; empty for the name in the file.
    QString name;
    /// Folder to create the folders of the VMs in; empty for the default location.
    QString location;
    /// The network cards keep their MAC addresses.
    bool keepAddresses = false;
};
/// Returns the folders of the new VMs. Either all of them are made or none.
[[nodiscard]] Result<QStringList> importFrom(const ImportRequest &request, const TaskControl &control = {});

} // namespace PlasmaVm::GroupExport
