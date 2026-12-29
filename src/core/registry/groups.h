// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QUuid>

#include <functional>

namespace PlasmaVm
{

/// The place of a VM in the order in which its group starts, and what to wait for before the next one (ORD-1).
struct GroupStep {
    static constexpr int MaxWaitSec = 3600;

    /// From 1; 0 for a VM without a place, which comes after the others.
    int position = 0;
    int waitSec = 0;
    /// Until its QEMU guest agent answers, instead of a time.
    bool waitForAgent = false;

    friend bool operator==(const GroupStep &, const GroupStep &) = default;
};

/// The groups in the list of virtual machines (USE-4). They belong to this application and this user; a VM
/// knows nothing of them. A group exists as long as something is in it.
class Groups
{
public:
    static constexpr qsizetype MaxGroups = 256;
    static constexpr qsizetype MaxNameLength = 64;

    [[nodiscard]] static QString filePath();

    /// A file that does not exist has no groups.
    [[nodiscard]] static Result<Groups> load();
    [[nodiscard]] static Result<Groups> fromJson(const QByteArray &data);
    [[nodiscard]] QByteArray toJson() const;

    /// Changes the file, for one program at a time.
    [[nodiscard]] static Status change(const std::function<Status(Groups &)> &edit);

    /// Whether a group can have this name.
    [[nodiscard]] static bool isName(const QString &name);

    /// In the order of the alphabet.
    [[nodiscard]] QStringList names() const;
    /// The present name of a group, written in any case; empty when there is none.
    [[nodiscard]] QString find(const QString &name) const;
    /// Empty for a VM that is in no group.
    [[nodiscard]] QString groupOf(const QUuid &vm) const;

    /// Puts a VM in a group, which is made when needed. An empty name takes it out of its group.
    [[nodiscard]] Status assign(const QUuid &vm, const QString &group);
    [[nodiscard]] Status rename(const QString &group, const QString &newName);
    /// The VMs stay.
    [[nodiscard]] Status dissolve(const QString &group);

    [[nodiscard]] GroupStep stepOf(const QUuid &vm) const;
    [[nodiscard]] Status setStep(const QUuid &vm, const GroupStep &step);
    /// Whether the user gave this group an order.
    [[nodiscard]] bool hasOrder(const QString &group) const;

    friend bool operator==(const Groups &, const Groups &) = default;

private:
    QHash<QUuid, QString> m_groups;
    QHash<QUuid, GroupStep> m_steps;
};

} // namespace PlasmaVm
