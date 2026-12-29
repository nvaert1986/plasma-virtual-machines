// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/otherviewer.h"

#include "qemu/commandline.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QFileInfo>
#include <QProcess>

using namespace Qt::StringLiterals;

namespace PlasmaVm::OtherViewer
{

bool isPossible(const VmConfig &config)
{
    // The runtime directory of a VM is gone when it is off.
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    return runtimeDir && QFileInfo::exists(CommandLine::spiceScreenSocket(*runtimeDir));
}

Status open(const KnownVm &vm)
{
    const VmConfig &config = vm.validConfig();
    if (!isPossible(config)) {
        return fail(ErrorCode::WrongState,
                    config.spiceScreen
                        ? i18n("%1 does not offer its screen now. Start it, or shut it down and start it again.", config.name)
                        : i18n("%1 does not offer its screen to other viewers. Switch that on in its settings: plasma-vm set %1 spice on", config.name));
    }
    const QString viewer = Paths::remoteViewer();
    if (viewer.isEmpty()) {
        return fail(ErrorCode::Preflight, i18n("remote-viewer was not found. Install virt-viewer."));
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    if (!runtimeDir) {
        return fail(runtimeDir.error());
    }
    const QStringList arguments{u"--title"_s, config.name, u"spice+unix://"_s + CommandLine::spiceScreenSocket(*runtimeDir)};
    if (!QProcess::startDetached(viewer, arguments)) {
        return fail(ErrorCode::Failure, i18n("%1 could not be started.", viewer));
    }
    return {};
}

} // namespace PlasmaVm::OtherViewer
