// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/inventory.h"

#include "util/paths.h"

#include <QDir>

#include <algorithm>

namespace PlasmaVm
{

Result<Inventory> Inventory::load()
{
    Result<Registry> registry = Registry::load();
    if (!registry) {
        return fail(registry.error());
    }
    Inventory inventory;
    inventory.registry = std::move(*registry);
    inventory.discovery = inventory.registry.discover();
    return inventory;
}

QSet<QString> Inventory::macs() const
{
    QSet<QString> macs;
    for (const KnownVm &vm : discovery.vms) {
        if (vm.config) {
            for (const NicConfig &nic : vm.config->nics) {
                macs.insert(nic.mac);
            }
        }
    }
    return macs;
}

QSet<qint64> Inventory::vsockNumbers() const
{
    QSet<qint64> numbers;
    for (const KnownVm &vm : discovery.vms) {
        if (vm.config && vm.config->vsock.number != 0) {
            numbers.insert(vm.config->vsock.number);
        }
    }
    return numbers;
}

bool Inventory::nameTaken(const QString &name, const QString &exceptFolder) const
{
    const QString folded = name.toCaseFolded();
    return std::ranges::any_of(discovery.vms, [&](const KnownVm &vm) {
        return vm.config && vm.folder != exceptFolder && vm.config->name.toCaseFolded() == folded;
    });
}

QString Inventory::defaultLocation() const
{
    const QStringList locations = registry.locations();
    return locations.isEmpty() ? QDir::cleanPath(Paths::defaultLocation()) : locations.constFirst();
}

} // namespace PlasmaVm
