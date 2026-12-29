// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/registry.h"
#include "util/result.h"

#include <QSet>
#include <QString>

namespace PlasmaVm
{

/// The registry and all VMs found through it, read once.
struct Inventory {
    Registry registry;
    Discovery discovery;

    [[nodiscard]] static Result<Inventory> load();

    /// MAC addresses of all known VMs, so a new one is unique among them (CFG-14).
    [[nodiscard]] QSet<QString> macs() const;

    /// The numbers of the vsock channels of all known VMs (VSK-1).
    [[nodiscard]] QSet<qint64> vsockNumbers() const;

    /// True when another VM than the one in @p exceptFolder carries this name, ignoring case.
    [[nodiscard]] bool nameTaken(const QString &name, const QString &exceptFolder = {}) const;

    /// The location new VMs are created in unless another is chosen.
    [[nodiscard]] QString defaultLocation() const;
};

} // namespace PlasmaVm
