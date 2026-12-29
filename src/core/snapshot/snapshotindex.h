// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

namespace PlasmaVm
{

/// One earlier moment of a VM (SNAP-1).
struct Snapshot {
    /// Eight hexadecimal digits. Also the name of its folder.
    QString id;
    QString name;
    QString description;
    QDateTime created;
    /// The snapshot that was the present one when this was taken; empty for the first.
    QString parent;
    /// It holds the running state (SNAP-2), of a guest that was running and not paused.
    bool hasState = false;
    bool wasRunning = false;
    /// The application made it by itself and may delete it (ASN-2).
    bool automatic = false;

    friend bool operator==(const Snapshot &, const Snapshot &) = default;
};

/// The snapshots of a VM and how they follow each other. The file is untrusted (SNAP-11).
struct SnapshotIndex {
    static constexpr int Version = 1;
    static constexpr int MaxSnapshots = 256;
    static constexpr qsizetype MaxNameLength = 100;
    static constexpr qsizetype MaxDescriptionLength = 4000;
    static constexpr qint64 MaxBytes = 4LL * 1024 * 1024;

    QList<Snapshot> snapshots;
    /// The snapshot that the present state of the VM comes from; empty when there is none.
    QString current;

    friend bool operator==(const SnapshotIndex &, const SnapshotIndex &) = default;

    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] static Result<SnapshotIndex> fromJson(const QByteArray &data);

    /// The snapshot with this identifier, or null.
    [[nodiscard]] const Snapshot *find(const QString &id) const;

    /// Finds a snapshot by its name, ignoring case, or by its identifier.
    [[nodiscard]] Result<Snapshot> lookUp(const QString &reference) const;

    /// An identifier that is not in use.
    [[nodiscard]] QString newId() const;

    /// Whether a snapshot can get this name. @p except is the one that has it already.
    [[nodiscard]] Status checkName(const QString &name, const QString &except = {}) const;

    /// Whether a snapshot can have this description.
    [[nodiscard]] static Status checkDescription(const QString &description);
    /// Adds a snapshot of the present state.
    void append(Snapshot snapshot);

    /// Takes a snapshot out. Its children get its parent (SNAP-9).
    void remove(const QString &id);
};

} // namespace PlasmaVm
