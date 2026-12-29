// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "manage/vmmanager.h"
#include "registry/registry.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QString>
#include <QStringList>

#include <optional>

/// Copies of whole virtual machines (section 3.2 of specification 010).
///
/// A copy is made in a hidden folder next to where it goes, which gets its real name at the end. So a
/// copy that fails or is cancelled leaves nothing behind (COPY-10).
namespace PlasmaVm::VmCopy
{

struct CloneRequest {
    QString name;
    /// Folder to create the folder of the clone in; empty for that of the original.
    QString location;
    /// Keep only the differences to the disks of the original (COPY-1).
    bool linked = false;
    /// What can be different from the start (TPL-2). Without a value it is as in the original.
    std::optional<int> sockets = {};
    std::optional<int> cores = {};
    std::optional<qint64> memoryMiB = {};
    /// For its first network card.
    std::optional<VmManager::NicLink> nicLink = {};
};

/// What cloning a VM means, for the user to read first (COPY-4, COPY-5).
struct ClonePreview {
    /// Things of this computer that the clone gets as well.
    QStringList shared;
    /// What it does not get, because only one VM can have it.
    QStringList leftOut;
    /// It has a TPM, and the clone gets an empty one.
    bool hasTpm = false;
    /// Why there can be no linked clone; empty when there can.
    QString linkObstacle;
};
[[nodiscard]] ClonePreview preview(const KnownVm &vm);
/// What the user should know about a clone with a TPM.
[[nodiscard]] QString tpmText();

/// Clones a VM that is off. Returns the folder of the clone. The user must have agreed to what the
/// original uses of this computer (CFG-36).
[[nodiscard]] Result<QString> clone(const KnownVm &vm, const CloneRequest &request, const TaskControl &control = {});

} // namespace PlasmaVm::VmCopy
