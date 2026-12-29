// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// What others ask of the main window, such as the file manager (WIN-26 to WIN-30).

#include "hints.h"
#include "mainwindow.h"
#include "manage/imageuse.h"
#include "messages.h"
#include "screentab.h"
#include "screenwindow.h"
#include "settingsdialog.h"
#include "util/background.h"

#include <KLocalizedString>

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace PlasmaVm
{

namespace
{

using Action = OpenRequest::Action;

/// How soon to look again whether a window is closed or an agent answers.
constexpr auto LookAgain = 250ms;
constexpr auto AgentPatience = 10s;
constexpr qsizetype MaxWaiting = 100;

Error wrongState(const QString &message)
{
    return Error{ErrorCode::WrongState, message, {}};
}

/// Looks at the files, which can be on a drive that takes its time.
Status checkFiles(const OpenRequest &request)
{
    for (const QString &file : request.files) {
        const QFileInfo entry(file);
        if (!entry.exists() || !entry.isReadable()) {
            return fail(ErrorCode::NotFound, i18n("%1 does not exist or cannot be read.", file));
        }
        if (request.action == Action::ShareFolder && !entry.isDir()) {
            return fail(ErrorCode::Usage, i18n("%1 is not a folder.", file));
        }
        if (request.action != Action::ShareFolder && !entry.isFile()) {
            return fail(ErrorCode::Usage, i18n("%1 is not a file.", file));
        }
    }
    return {};
}

} // namespace

void MainWindow::handle(const Result<OpenRequest> &request)
{
    if (!request) {
        Messages::showError(this, request.error());
        return;
    }
    if (request->action == Action::Present) {
        return;
    }
    if (m_requests.size() >= MaxWaiting) {
        Messages::showError(this, wrongState(i18n("Too much is waiting already. Close the open window first.")));
        return;
    }
    if (request->action == Action::Import) {
        // Each has a window of its own.
        for (const QString &file : request->files) {
            m_requests.enqueue({.action = Action::Import, .files = {file}});
        }
    } else {
        m_requests.enqueue(*request);
    }
    nextRequest();
}

void MainWindow::nextRequest()
{
    if (m_requests.isEmpty()) {
        return;
    }
    if (m_monitor->isLoaded() && !m_isOpening && QApplication::activeModalWidget() == nullptr && QApplication::activePopupWidget() == nullptr) {
        const OpenRequest request = m_requests.dequeue();
        m_isOpening = true;
        runInBackground(
            this,
            [request] {
                return checkFiles(request);
            },
            [this, request](const Status &files) {
                m_isOpening = false;
                if (files) {
                    carryOut(request);
                } else {
                    Messages::showError(this, files.error());
                }
            });
    }
    if (!m_requests.isEmpty()) {
        m_requestTimer.start(LookAgain);
    }
}

void MainWindow::carryOut(const OpenRequest &request)
{
    if (request.action == Action::Import) {
        importFile(request.files.constFirst());
        return;
    }
    if (request.action == Action::NewVm) {
        newVmFrom(request.files.constFirst());
        return;
    }
    if (request.action == Action::BrowseImage) {
        browseImage(request.files.constFirst());
        return;
    }
    const VmEntry *entry = findByUuid(request.vm);
    if (entry == nullptr) {
        Messages::showError(this, Error{ErrorCode::NotFound, i18n("That virtual machine is not there any more."), {}});
        return;
    }
    // The list can be renewed by what follows.
    const VmEntry vm = *entry;
    selectVm(vm.vm.folder);
    if (request.action == Action::ShowVm) {
        return;
    }
    const QString name = vm.vm.validConfig().name;
    if (vm.vm.validConfig().isTemplate) {
        Messages::showError(this, wrongState(i18n("%1 is a template. Make a virtual machine from it first.", name)));
        return;
    }
    if (!isReady(vm)) {
        Messages::showError(this, wrongState(i18n("%1 is busy. Try again in a moment.", name)));
        return;
    }
    switch (request.action) {
    case Action::InsertMedium:
        insertInto(vm, request.files.constFirst());
        break;
    case Action::AttachDisk:
        attachTo(vm, request.files.constFirst());
        break;
    case Action::ShareFolder:
        if (SettingsDialog *dialog = openSettings()) {
            dialog->offerFolder(request.files.constFirst());
        }
        break;
    case Action::SendFiles:
        if (vm.state() != VmState::Running) {
            Messages::showError(this, wrongState(i18n("%1 does not run. Files can only be sent to a virtual machine that runs.", name)));
            return;
        }
        m_isOpening = true;
        sendTo(request.vm, request.files, QDeadlineTimer(AgentPatience));
        break;
    case Action::Present:
    case Action::Import:
    case Action::NewVm:
    case Action::BrowseImage:
    case Action::ShowVm:
        break;
    case Action::StartVm:
        // It can have been started since it was offered.
        if (vm.state() == VmState::Stopped) {
            startFolder(vm.vm.folder);
        }
        break;
    }
}

void MainWindow::insertInto(const VmEntry &entry, const QString &file)
{
    const QList<CdromConfig> &drives = entry.vm.validConfig().cdroms;
    if (drives.isEmpty()) {
        Messages::showError(this, wrongState(i18n("%1 has no CD drive. Add one in its settings.", entry.vm.validConfig().name)));
        return;
    }
    if (drives.size() == 1) {
        insertInDrive(entry.vm.folder, drives.constFirst(), file);
        return;
    }
    auto *dialog = new QDialog(this);
    dialog->setObjectName("choosedrive"_L1);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(i18nc("@title:window", "Insert CD"));
    auto *layout = new QVBoxLayout(dialog);
    auto *question = new QLabel(i18n("Which CD drive gets %1?", QFileInfo(file).fileName()), dialog);
    question->setTextFormat(Qt::PlainText);
    question->setWordWrap(true);
    layout->addWidget(question);
    auto *list = new QListWidget(dialog);
    for (const CdromConfig &drive : drives) {
        const QString content = drive.file.isEmpty() ? i18nc("content of a CD drive", "empty") : QFileInfo(drive.file).fileName();
        list->addItem(i18nc("a CD drive, what is in it", "%1: %2", drive.id, content));
    }
    const auto empty = std::ranges::find_if(drives, [](const CdromConfig &drive) {
        return drive.file.isEmpty();
    });
    list->setCurrentRow(empty == drives.cend() ? 0 : static_cast<int>(empty - drives.cbegin()));
    layout->addWidget(list);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(list, &QListWidget::itemActivated, dialog, &QDialog::accept);
    layout->addWidget(buttons);
    connect(dialog, &QDialog::accepted, this, [this, list, drives, folder = entry.vm.folder, file] {
        insertInDrive(folder, drives.at(std::max(0, list->currentRow())), file);
    });
    dialog->open();
}

void MainWindow::insertInDrive(const QString &folder, const CdromConfig &drive, const QString &file)
{
    if (drive.file.isEmpty()) {
        changeMedium(folder, drive.id, file, false);
        return;
    }
    if (QFileInfo(drive.file) == QFileInfo(file)) {
        return;
    }
    Messages::ask(this,
                  i18nc("@title:window", "Insert CD"),
                  i18n("%1 is in the drive now. Put %2 in its place?", QFileInfo(drive.file).fileName(), QFileInfo(file).fileName()),
                  i18nc("@action:button", "Change"),
                  u"media-optical"_s,
                  [this, folder, id = drive.id, file] {
                      changeMedium(folder, id, file, false);
                  });
}

void MainWindow::attachTo(const VmEntry &entry, const QString &file)
{
    QList<KnownVm> vms;
    for (const VmEntry &other : m_monitor->snapshot().entries) {
        vms.append(other.vm);
    }
    m_isOpening = true;
    runInBackground(
        this,
        [file, vms] {
            return ImageUse::usersOf(file, vms);
        },
        [this, file, folder = entry.vm.folder](const QList<ImageUse::User> &users) {
            m_isOpening = false;
            if (!users.isEmpty()) {
                Messages::showError(
                    this,
                    wrongState(i18n("%1 is used by %2 already. Two virtual machines cannot use the same image.", file, users.constFirst().name)));
                return;
            }
            if (m_current != folder) {
                // The user went on with something else.
                return;
            }
            if (SettingsDialog *dialog = openSettings()) {
                dialog->offerImage(file);
            }
        });
}

void MainWindow::sendTo(const QUuid &vm, const QStringList &files, const QDeadlineTimer &patience)
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config || entry->vm.config->uuid != vm || entry->state() != VmState::Running) {
        // The user went on with something else, or the VM stopped.
        m_isOpening = false;
        return;
    }
    // The screen can be in a window of its own.
    ScreenWindow *window = selectedWindow(0);
    ScreenTab *screen = window != nullptr ? window->tab() : m_screen;
    if (window != nullptr) {
        window->raise();
    } else {
        m_tabs->setCurrentWidget(m_screen);
    }
    if (screen->agentState() == AgentState::Answers || patience.hasExpired()) {
        m_isOpening = false;
        // It says itself what is missing.
        screen->offerFiles(files);
        return;
    }
    QTimer::singleShot(LookAgain, this, [this, vm, files, patience] {
        sendTo(vm, files, patience);
    });
}

} // namespace PlasmaVm
