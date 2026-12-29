// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/autostart.h"

#include "lifecycle/userunits.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <algorithm>
#include <iterator>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Autostart
{

QString unitName()
{
    return Paths::unitPrefix() + u"autostart.service"_s;
}

QString unitFilePath()
{
    return UserUnits::filePath(unitName());
}

QString unitFileContent(const QString &cliBinary)
{
    return u"[Unit]\n"
           "Description=Start virtual machines marked for autostart\n"
           "\n"
           "[Service]\n"
           "Type=oneshot\n"
           "ExecStart=%1 autostart run\n"
           "\n"
           "[Install]\n"
           "WantedBy=default.target\n"_s.arg(UserUnits::quoted(cliBinary));
}

QList<KnownVm> startSequence(const QList<KnownVm> &vms)
{
    QList<KnownVm> marked;
    std::ranges::copy_if(vms, std::back_inserter(marked), [](const KnownVm &vm) {
        return vm.usable() && vm.validConfig().lifecycle.autostart;
    });
    std::ranges::stable_sort(marked, {}, [](const KnownVm &vm) {
        const int order = vm.validConfig().lifecycle.startOrder;
        return order == 0 ? Limits::MaxStartOrder + 1 : order;
    });
    return marked;
}

Status enable()
{
    const QString cli = Paths::cliBinary();
    if (cli.isEmpty()) {
        return fail(ErrorCode::Preflight, i18n("The plasma-vm program was not found at its installed location."));
    }
    if (const Status written = UserUnits::write(unitName(), unitFileContent(cli)); !written) {
        return written;
    }
    if (const Status reloaded = UserUnits::systemctl({u"daemon-reload"_s}); !reloaded) {
        return reloaded;
    }
    return UserUnits::systemctl({u"enable"_s, unitName()});
}

Status disable()
{
    return UserUnits::remove(unitName());
}

bool isEnabled()
{
    return UserUnits::systemctl({u"is-enabled"_s, unitName()}).has_value();
}

} // namespace PlasmaVm::Autostart
