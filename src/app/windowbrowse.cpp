// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// The part of the window that opens the files in a disk of a VM that is off (BRW-24).

#include "mainwindow.h"

#include "browse/browsing.h"
#include "browsedialog.h"
#include "host/hostsetup.h"
#include "messages.h"
#include "snapshot/snapshots.h"
#include "util/background.h"

#include <KIO/JobUiDelegateFactory>
#include <KIO/OpenUrlJob>
#include <KLocalizedString>
#include <KProtocolInfo>

#include <QFileInfo>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

void MainWindow::browseFiles()
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    const KnownVm vm = entry->vm;
    const QList<DiskConfig> disks = BrowseDialog::disksOf(*vm.config);
    const SnapshotIndex snapshots = Snapshots::list(vm.folder).value_or(SnapshotIndex{});
    if (disks.size() == 1 && snapshots.snapshots.isEmpty()) {
        browseChosen([vm, disk = disks.constFirst().id] {
            return Browsing::chooseDisk(vm, disk, {}, allVms());
        });
        return;
    }
    auto *dialog = new BrowseDialog(*vm.config, snapshots, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog, vm] {
        browseChosen([vm, disk = dialog->disk(), snapshot = dialog->snapshot()] {
            return Browsing::chooseDisk(vm, disk, snapshot, allVms());
        });
    });
    dialog->open();
}

void MainWindow::browseImage(const QString &file)
{
    browseChosen([file] {
        return Browsing::choose(file, {}, QFileInfo(file).completeBaseName(), allVms());
    });
}

void MainWindow::browseChosen(std::function<Result<Browsing::Choice>()> choose)
{
    // The file manager opens it through a part that is a package of its own.
    if (!KProtocolInfo::isKnownProtocol(u"vmfiles"_s)) {
        Messages::showError(
            this,
            Error{ErrorCode::Preflight,
                  i18n("The part for the file manager is not installed."),
                  {i18n("It is in the package plasma-virtual-machines-dolphin-integrations."), i18n("On a terminal it works without: plasma-vm files list")}});
        return;
    }
    runInBackground(this, std::move(choose), [this](const Result<Browsing::Choice> &choice) {
        if (!choice) {
            Messages::showError(this, choice.error());
            return;
        }
        if (choice->agreed) {
            openChosen(*choice);
            return;
        }
        Messages::ask(this,
                      i18nc("@title:window", "Browse Files"),
                      Browsing::warning(*choice),
                      i18nc("@action:button", "Browse"),
                      u"document-open-folder"_s,
                      [this, choice = *choice] {
                          if (const Status agreed = Browsing::agree(choice.id); !agreed) {
                              Messages::showError(this, agreed.error());
                              return;
                          }
                          openChosen(choice);
                      });
    });
}

void MainWindow::openChosen(const Browsing::Choice &choice)
{
    if (!HostSetup::isFuseShared()) {
        Messages::ask(
            this,
            i18nc("@title:window", "Allow UDisks Once"),
            i18n("UDisks opens the partitions on the disk, and it is another user than you. An administrator has to allow once that other users "
                 "may use what your programs show with FUSE. This adds the line \"user_allow_other\" to the file /etc/fuse.conf.\n\nIt counts for all "
                 "users of this computer. Each program still decides by itself whether to share."),
            i18nc("@action:button", "Allow…"),
            u"dialog-password"_s,
            [this, choice] {
                runInBackground(this, &HostSetup::shareFuse, [this, choice](const Status &shared) {
                    if (shared) {
                        openChosen(choice);
                    } else {
                        Messages::showError(this, shared.error());
                    }
                });
            });
        return;
    }
    // Here, because this can ask for the password of an encrypted disk and say well what is wrong.
    runInBackground(
        this,
        [choice]() -> Status {
            const Result<QList<Browsing::View>> views = Browsing::open(choice.id, allVms());
            return views ? Status() : fail(views.error());
        },
        [this, choice](const Status &opened) {
            if (!opened) {
                if (opened.error().code != ErrorCode::Cancelled) {
                    Messages::showError(this, opened.error());
                }
                return;
            }
            auto *job = new KIO::OpenUrlJob(QUrl(Browsing::address(choice)), u"inode/directory"_s, this);
            job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, this));
            job->start();
        });
}

} // namespace PlasmaVm
