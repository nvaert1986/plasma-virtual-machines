// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Starting and shutting down a group in its order (ORD-1, ORD-2).

#include "grouporderdialog.h"
#include "lifecycle/grouporder.h"
#include "mainwindow.h"
#include "manage/groupexport.h"
#include "manage/vmexport.h"
#include "messages.h"
#include "util/background.h"
#include "vmlistmodel.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileDialog>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <chrono>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace PlasmaVm
{

struct MainWindow::GroupRun {
    QList<KnownVm> members;
    Groups groups;
    bool starts = true;
    qsizetype next = 0;

    [[nodiscard]] Error stoppedAt(const KnownVm &vm, const Error &error) const
    {
        QStringList others;
        std::ranges::transform(members.sliced(next), std::back_inserter(others), [](const KnownVm &other) {
            return other.validConfig().name;
        });
        return GroupOrder::stoppedAt(vm.validConfig().name, error, others);
    }
};

void MainWindow::runGroup(const QString &group, const QList<const VmEntry *> &entries, bool starts)
{
    const VmState from = starts ? VmState::Stopped : VmState::Running;
    QList<KnownVm> members;
    for (const VmEntry *entry : entries) {
        if (isReady(*entry) && !entry->vm.validConfig().isTemplate && entry->state() == from) {
            members.append(entry->vm);
        }
    }
    const Groups &groups = m_monitor->snapshot().groups;
    if (!groups.hasOrder(group)) {
        // Together, each on its own.
        for (const KnownVm &vm : std::as_const(members)) {
            if (starts) {
                startFolder(vm.folder);
            } else if (const VmEntry *entry = m_monitor->find(vm.folder)) {
                shutDownVm(*entry);
            }
        }
        return;
    }
    members = GroupOrder::members(groups, group, members);
    if (const Status possible = starts ? GroupOrder::check(groups, members) : Status(); !possible) {
        Messages::showError(this, possible.error());
        return;
    }
    if (!starts) {
        std::ranges::reverse(members);
    }
    const auto run = std::make_shared<GroupRun>();
    run->members = std::move(members);
    run->groups = groups;
    run->starts = starts;
    nextOfGroup(run);
}

void MainWindow::nextOfGroup(const std::shared_ptr<GroupRun> &group)
{
    if (group->next >= group->members.size()) {
        return;
    }
    const KnownVm vm = group->members.at(group->next++);
    const VmEntry *entry = m_monitor->find(vm.folder);
    if (entry == nullptr || !isReady(*entry) || entry->state() != (group->starts ? VmState::Stopped : VmState::Running)) {
        // Somebody else was busy with it in the meantime.
        nextOfGroup(group);
        return;
    }
    const auto worked = std::make_shared<bool>(false);
    const auto carryOut = [this, group, vm, worked] {
        run(
            vm.folder,
            group->starts ? i18nc("state of a virtual machine", "Starting") : i18nc("state of a virtual machine", "Shutting down"),
            [group, vm, worked]() -> Status {
                const Status done = group->starts ? startIn(vm.folder) : VmControl::stop(vm, false);
                *worked = done.has_value();
                return done ? done : fail(group->stoppedAt(vm, done.error()));
            },
            [this, group, vm, worked] {
                if (*worked) {
                    waitInGroup(group, vm);
                }
            });
    };
    if (!group->starts) {
        carryOut();
        return;
    }
    withAgreement(vm.folder, i18nc("state of a virtual machine", "Starting"), i18nc("@action:button", "Agree and Start"), u"media-playback-start"_s, carryOut);
}

void MainWindow::waitInGroup(const std::shared_ptr<GroupRun> &group, const KnownVm &vm)
{
    const GroupStep step = group->groups.stepOf(vm.validConfig().uuid);
    if (!group->starts || group->next >= group->members.size() || (!step.waitForAgent && step.waitSec == 0)) {
        nextOfGroup(group);
        return;
    }
    // The next one says why it does not start yet.
    const QString waiting = group->members.at(group->next).folder;
    const QString text = i18nc("state of a virtual machine, %1 is another one", "Waiting for %1", vm.validConfig().name);
    if (!m_busy.contains(waiting)) {
        m_busy.insert(waiting, text);
        m_model->setBusy(waiting, text);
        updateActions();
    }
    const QDeadlineTimer deadline(std::chrono::seconds(step.waitForAgent ? GroupOrder::AgentWaitSec : step.waitSec));
    lookInGroup(group, vm, deadline);
}

void MainWindow::lookInGroup(const std::shared_ptr<GroupRun> &group, const KnownVm &vm, const QDeadlineTimer &deadline)
{
    const auto end = [this, group, vm](const Status &waited) {
        const QString waiting = group->members.at(group->next).folder;
        m_busy.remove(waiting);
        m_model->setBusy(waiting, {});
        updateActions();
        if (waited) {
            nextOfGroup(group);
        } else {
            Messages::showError(this, group->stoppedAt(vm, waited.error()));
        }
    };
    const bool forAgent = group->groups.stepOf(vm.validConfig().uuid).waitForAgent;
    struct Look {
        bool answers = false;
        bool ended = false;
    };
    const auto look = std::make_shared<Look>();
    runInBackground(
        this,
        [look, config = vm.validConfig(), forAgent]() -> Status {
            look->ended = VmControl::state(config).value_or(VmState::Running) == VmState::Stopped;
            look->answers = !look->ended && forAgent && GroupOrder::agentAnswers(config);
            return {};
        },
        [this, group, vm, deadline, forAgent, look, end](const Status &) {
            if (look->answers || (!look->ended && !forAgent && deadline.hasExpired())) {
                end({});
            } else if (look->ended) {
                end(fail(ErrorCode::WrongState, i18n("It ended while the group waited for it.")));
            } else if (deadline.hasExpired()) {
                end(fail(ErrorCode::Timeout, i18n("Its guest agent did not answer within %1 seconds.", GroupOrder::AgentWaitSec)));
            } else {
                const auto pause = std::clamp(std::chrono::milliseconds(deadline.remainingTime()), 1ms, 1000ms);
                QTimer::singleShot(pause, this, [this, group, vm, deadline] {
                    lookInGroup(group, vm, deadline);
                });
            }
        });
}

void MainWindow::exportGroup(const QString &group)
{
    const QList<VmEntry> &entries = m_monitor->snapshot().entries;
    QList<KnownVm> vms;
    std::ranges::transform(entries, std::back_inserter(vms), &VmEntry::vm);
    vms = GroupOrder::members(m_monitor->snapshot().groups, group, vms);
    for (const KnownVm &vm : std::as_const(vms)) {
        const VmEntry *entry = m_monitor->find(vm.folder);
        if (entry == nullptr || entry->state() != VmState::Stopped) {
            Messages::showInformation(this, i18nc("@title:window", "Export %1", group), i18n("%1 is running. Shut it down first.", vm.validConfig().name));
            return;
        }
    }
    agreeWithGroup(group, vms, 0);
}

void MainWindow::agreeWithGroup(const QString &group, const QList<KnownVm> &vms, qsizetype next)
{
    if (next >= vms.size()) {
        askGroupFile(group, vms);
        return;
    }
    withAgreement(vms.at(next).folder,
                  i18nc("state of a virtual machine", "Reading"),
                  i18nc("@action:button", "Agree and Export"),
                  u"document-export"_s,
                  [this, group, vms, next] {
                      agreeWithGroup(group, vms, next + 1);
                  });
}

void MainWindow::askGroupFile(const QString &group, const QList<KnownVm> &vms)
{
    const QStringList left = GroupExport::leftOut(vms);
    const QString text = i18np("The file gets the settings, the disks and the secrets of the TPM of one virtual machine, and the order of the group.",
                               "The file gets the settings, the disks and the secrets of the TPM of %1 virtual machines, and the order of the group.",
                               vms.size())
        + u' ' + i18n("Keep it as safe as the virtual machines themselves.")
        + (left.isEmpty() ? QString() : u"\n\n"_s + i18n("Not in the file:") + u'\n' + left.join(u'\n'));
    Messages::ask(this, i18nc("@title:window", "Export %1", group), text, i18nc("@action:button", "Choose File…"), u"document-export"_s, [this, group, vms] {
        const QString suffix = VmExport::FileSuffix;
        // The name of a group can have what a file cannot.
        const QString name = QString(group).replace(u'/', u'-') + suffix;
        const QString file = QFileDialog::getSaveFileName(this,
                                                          i18nc("@title:window", "Export %1", group),
                                                          QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(name),
                                                          i18nc("@item:inlistbox file type", "Exported virtual machines (*%1)", suffix));
        if (file.isEmpty()) {
            return;
        }
        const Groups groups = m_monitor->snapshot().groups;
        runCopy(vms.constFirst().folder, i18n("Exporting %1…", group), [group, vms, groups, file](const TaskControl &control) -> Result<QString> {
            const Status done = GroupExport::exportTo(group, vms, groups, file, control);
            return done ? Result<QString>(vms.constFirst().folder) : fail(done.error());
        });
    });
}

void MainWindow::orderGroup(const QString &group)
{
    const Groups &groups = m_monitor->snapshot().groups;
    const QList<VmEntry> &entries = m_monitor->snapshot().entries;
    QList<KnownVm> vms;
    std::ranges::transform(entries, std::back_inserter(vms), &VmEntry::vm);
    auto *dialog = new GroupOrderDialog(group, GroupOrder::members(groups, group, vms), groups, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog] {
        changeGroups([dialog](Groups &present) {
            return dialog->apply(present);
        });
    });
    dialog->open();
}

} // namespace PlasmaVm
