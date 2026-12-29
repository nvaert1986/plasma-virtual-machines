// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "qemu/commandline.h"
#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>

namespace PlasmaVm
{

/// The hardware that a running VM has now. `vm.json` can already say something else, for its next
/// start. A snapshot with the running state keeps it too, because that state fits only this
/// hardware (PLUG-10).
struct RunningConfig {
    VmConfig config;
    /// Memory that was added while the VM ran. The size in the configuration includes it.
    QList<MemoryModule> modules;
    /// The memory was made so that programs beside QEMU can use it, which shared folders need. It stays
    /// that way when the last folder is gone.
    bool sharedMemory = false;

    friend bool operator==(const RunningConfig &, const RunningConfig &) = default;

    [[nodiscard]] QByteArray toJson() const;
    /// Checks everything, as VmConfig::fromJson() does.
    [[nodiscard]] static Result<RunningConfig> fromJson(const QByteArray &data);

    /// The file in a runtime directory or in the folder of a snapshot.
    [[nodiscard]] static QString filePath(const QString &dir);
    [[nodiscard]] static Result<RunningConfig> load(const QString &dir);
    [[nodiscard]] Status save(const QString &dir) const;
};

} // namespace PlasmaVm
