// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/grouporder.h"

#include "lifecycle/vmcontrol.h"
#include "qemu/commandline.h"
#include "qmp/qemuguestagent.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDeadlineTimer>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <limits>

using namespace Qt::StringLiterals;

namespace PlasmaVm::GroupOrder
{

QList<KnownVm> members(const Groups &groups, const QString &group, const QList<KnownVm> &vms)
{
    QList<KnownVm> members;
    std::ranges::copy_if(vms, std::back_inserter(members), [&](const KnownVm &vm) {
        return vm.config && groups.groupOf(vm.config->uuid) == group;
    });
    std::ranges::stable_sort(members, {}, [&groups](const KnownVm &vm) {
        const int position = groups.stepOf(vm.validConfig().uuid).position;
        return position == 0 ? std::numeric_limits<int>::max() : position;
    });
    return members;
}

Status arrange(Groups &groups, const QList<QUuid> &vms)
{
    int position = 0;
    for (const QUuid &vm : vms) {
        GroupStep step = groups.stepOf(vm);
        step.position = ++position;
        if (const Status set = groups.setStep(vm, step); !set) {
            return set;
        }
    }
    return {};
}

Status check(const Groups &groups, const QList<KnownVm> &members)
{
    // Nobody waits for the last one.
    for (qsizetype i = 0; i + 1 < members.size(); ++i) {
        const VmConfig &config = members.at(i).validConfig();
        if (groups.stepOf(config.uuid).waitForAgent && !config.agents.qemu) {
            return fail(ErrorCode::WrongState,
                        i18n("The group waits for the guest agent of %1, but that virtual machine has no channel for it. Switch on the QEMU guest agent in its "
                             "settings, or choose another wait.",
                             config.name));
        }
    }
    return {};
}

bool agentAnswers(const VmConfig &config)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    return runtimeDir && QemuGuestAgent::connectTo(CommandLine::guestAgentSocket(*runtimeDir), 2000).has_value();
}

Status waitAfter(const KnownVm &vm, const GroupStep &step)
{
    const VmConfig &config = vm.validConfig();
    if (!step.waitForAgent && step.waitSec == 0) {
        return {};
    }
    const QDeadlineTimer deadline(std::chrono::seconds(step.waitForAgent ? AgentWaitSec : step.waitSec));
    while (!deadline.hasExpired()) {
        if (step.waitForAgent && agentAnswers(config)) {
            return {};
        }
        if (VmControl::state(config).value_or(VmState::Running) == VmState::Stopped) {
            return fail(ErrorCode::WrongState, i18n("It ended while the group waited for it."));
        }
        QThread::msleep(static_cast<unsigned long>(std::clamp<qint64>(deadline.remainingTime(), 1, 500)));
    }
    return step.waitForAgent ? fail(ErrorCode::Timeout, i18n("Its guest agent did not answer within %1 seconds.", AgentWaitSec)) : Status();
}

Error stoppedAt(const QString &vm, const Error &error, const QStringList &others)
{
    Error named{error.code, i18nc("%1 is a virtual machine, %2 what went wrong with it", "%1: %2", vm, error.message), error.details};
    if (!others.isEmpty()) {
        named.details.append(i18n("Because of the order of the group, nothing was done with: %1", others.join(u", "_s)));
    }
    return named;
}

} // namespace PlasmaVm::GroupOrder
