// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "overviewpage.h"

#include "config/forwardspec.h"
#include "config/vmstore.h"
#include "hints.h"
#include "host/usbdevices.h"
#include "messages.h"
#include "networklinkedit.h"
#include "usageview.h"
#include "vmlistmodel.h"
#include "wrappedlabel.h"

#include <KAcceleratorManager>
#include <KFormat>
#include <KLocalizedString>
#include <KMessageWidget>

#include <QAction>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 BytesPerMiB = 1024LL * 1024;

QString networkText(const NicConfig &nic)
{
    if (nic.backend != NicBackend::Passt) {
        return connectionText(VmManager::linkOf(nic));
    }
    QStringList forwards;
    for (const PortForward &forward : nic.forwards) {
        forwards.append(formatPortForward(forward));
    }
    return forwards.isEmpty() ? i18nc("network card", "NAT") : i18nc("network card, list of port forwards", "NAT, forwards %1", forwards.join(u", "_s));
}

bool sameContent(const VmEntry &a, const VmEntry &b)
{
    const auto text = [](const std::optional<Error> &error) {
        return error ? error->fullText() : QString();
    };
    const auto statusText = [](const VmEntry &entry) {
        return entry.status ? entry.status->warnings + QStringList{QString::number(static_cast<int>(entry.status->pendingChanges) + (entry.status->throwaway ? 2 : 0)), entry.status->guestStatus}
                            : QStringList();
    };
    return a.vm.folder == b.vm.folder && a.vm.config == b.vm.config && text(a.vm.error) == text(b.vm.error) && text(a.statusError) == text(b.statusError)
        && a.vm.duplicateName == b.vm.duplicateName && a.vm.duplicateUuid == b.vm.duplicateUuid && a.status.has_value() == b.status.has_value()
        && a.state() == b.state() && statusText(a) == statusText(b)
        && (!a.status || (a.status->lastExit == b.status->lastExit && a.status->captures == b.status->captures));
}

} // namespace

OverviewPage::OverviewPage(QWidget *parent)
    : QScrollArea(parent)
{
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    auto *content = new QWidget(this);
    auto *layout = new QVBoxLayout(content);
    m_title = new QLabel(content);
    m_title->setTextFormat(Qt::PlainText);
    QFont font = m_title->font();
    font.setPointSizeF(font.pointSizeF() * 1.4);
    m_title->setFont(font);
    m_message = new KMessageWidget(content);
    m_message->setObjectName("problem"_L1);
    m_message->setMessageType(KMessageWidget::Warning);
    m_message->setCloseButtonVisible(false);
    m_message->setWordWrap(true);
    m_message->hide();
    m_form = new QFormLayout;
    m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addWidget(m_title);
    layout->addWidget(m_message);
    layout->addLayout(m_form);
    m_usage = new UsageView(content);
    layout->addWidget(m_usage);
    layout->addStretch();
    setWidget(content);
    // Alt with a letter belongs to the menus and the tabs, not to lines of text.
    KAcceleratorManager::setNoAccel(content);
}

void OverviewPage::clearRows()
{
    while (m_form->rowCount() > 0) {
        m_form->removeRow(0);
    }
    m_message->hide();
    const QList<QAction *> actions = m_message->actions();
    for (QAction *action : actions) {
        m_message->removeAction(action);
        action->deleteLater();
    }
}

QLabel *OverviewPage::addRow(const QString &label, const QString &text)
{
    auto *value = new QLabel(widget());
    value->setTextFormat(Qt::PlainText);
    value->setText(text);
    value->setWordWrap(true);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    m_form->addRow(label, value);
    return value;
}

void OverviewPage::showProblem(const QString &text)
{
    m_message->setText(Messages::asRichText(text));
    m_message->show();
}

void OverviewPage::showGroup(const QString &name, const QList<const VmEntry *> &members)
{
    m_valid = false;
    clearRows();
    m_title->setText(name);
    for (const VmEntry *entry : members) {
        addRow(i18nc("@label name of a virtual machine", "%1:", displayName(*entry)), stateText(*entry));
    }
}

void OverviewPage::showLocation(const LocationProblem &problem)
{
    m_valid = false;
    clearRows();
    m_title->setText(QFileInfo(problem.location).fileName());
    showProblem(problem.message);
    auto *remove = new QAction(QIcon::fromTheme(u"list-remove"_s), i18nc("@action:button", "Forget This Location"), m_message);
    connect(remove, &QAction::triggered, this, [this, location = problem.location] {
        Q_EMIT removeLocationRequested(location);
    });
    m_message->addAction(remove);
    addRow(i18nc("@label", "Location:"), problem.location);
}

void OverviewPage::showEntry(const VmEntry &entry, const QString &systemName, const GuestInfo &guest)
{
    if (m_valid && m_shownSystem == systemName && m_shownGuest == guest && sameContent(m_shown, entry)) {
        return;
    }
    m_shown = entry;
    m_shownSystem = systemName;
    m_shownGuest = guest;
    m_valid = true;
    clearRows();
    m_title->setText(displayName(entry));

    QStringList messages;
    if (const QString problem = problemText(entry); !problem.isEmpty()) {
        messages.append(problem);
    }
    if (entry.status) {
        messages += entry.status->warnings;
        if (entry.status->throwaway) {
            messages.append(i18n("This run keeps nothing: when the virtual machine is off, its disks are as before."));
        }
        if (entry.status->pendingChanges) {
            messages.append(i18n("Some changed settings take effect at the next start."));
        }
    }
    if (!messages.isEmpty()) {
        showProblem(messages.join(u'\n'));
        QAction *fix = nullptr;
        if (entry.vm.error) {
            fix = new QAction(QIcon::fromTheme(u"document-open-folder"_s), i18nc("@action:button", "Open Folder"), m_message);
            connect(fix, &QAction::triggered, this, [this, folder = entry.vm.folder] {
                Q_EMIT openFolderRequested(folder);
            });
        } else if (entry.vm.duplicateUuid) {
            fix = new QAction(QIcon::fromTheme(u"edit-copy"_s), i18nc("@action:button", "Give It Its Own Identity"), m_message);
            connect(fix, &QAction::triggered, this, &OverviewPage::newIdentityRequested);
        } else if (entry.vm.duplicateName) {
            fix = new QAction(QIcon::fromTheme(u"edit-rename"_s), i18nc("@action:button", "Rename…"), m_message);
            connect(fix, &QAction::triggered, this, &OverviewPage::renameRequested);
        }
        if (fix != nullptr) {
            m_message->addAction(fix);
        }
    }

    addRow(i18nc("@label", "State:"), stateText(entry));
    if (entry.status) {
        for (const Capture::State &capture : entry.status->captures) {
            auto *row = new QWidget(widget());
            auto *rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            const QString begun = QLocale().toString(capture.started.toLocalTime(), QLocale::ShortFormat);
            auto *text =
                new WrappedLabel(capture.ended.isEmpty() ? i18nc("%1 is a date and time, %2 a file", "Running since %1, to %2", begun, capture.file)
                                                         : i18nc("%1 is the reason, %2 a file", "Ended: %1 The traffic is in %2", capture.ended, capture.file),
                                 row);
            text->setTextFormat(Qt::PlainText);
            auto *open = new QPushButton(QIcon::fromTheme(u"document-open"_s), i18nc("@action:button", "Open"), row);
            open->setObjectName(u"open-capture-"_s + capture.nic);
            open->setToolTip(i18nc("@info:tooltip", "Open what was captured until now, in Wireshark when that is installed"));
            connect(open, &QPushButton::clicked, this, [this, file = capture.file] {
                Q_EMIT openCaptureRequested(file);
            });
            rowLayout->addWidget(text, 1);
            rowLayout->addWidget(open);
            m_form->addRow(i18nc("@label %1 is a network card", "Capture of %1:", capture.nic), row);
        }
    }
    if (!guest.facts.hostName.isEmpty()) {
        addRow(i18nc("@label", "Name of the guest:"), guest.facts.hostName);
    }
    if (!guest.facts.system.isEmpty()) {
        addRow(i18nc("@label", "System of the guest:"), guest.facts.system);
    }
    if (!guest.facts.addresses.isEmpty()) {
        addRow(i18nc("@label", "Addresses:"), guest.facts.addresses.join(u'\n'));
    }
    if (guest.agent != AgentState::None) {
        const QString text = guest.agent == AgentState::Answers ? i18nc("the desktop agent in a guest", "Answers")
            : guest.agent == AgentState::Silent                 ? Hints::agentIsSilent()
                                                                : i18nc("the desktop agent in a guest", "No channel");
        addRow(i18nc("@label", "Desktop agent:"), text)->setToolTip(Hints::spiceAgent());
    }
    if (entry.vm.config) {
        const VmConfig &config = *entry.vm.config;
        const KFormat format;
        if (!config.description.isEmpty()) {
            addRow(i18nc("@label", "Description:"), config.description);
        }
        if (!systemName.isEmpty()) {
            addRow(i18nc("@label", "System:"), systemName);
        }
        addRow(i18nc("@label", "Processors:"), Hardware::processors(config.cpu));
        addRow(i18nc("@label", "Memory:"), format.formatByteSize(static_cast<double>(config.memory.sizeMiB * BytesPerMiB)));
        for (const DiskConfig &disk : config.disks) {
            addRow(i18nc("@label %1 is an identifier such as disk0", "Disk %1:", disk.id),
                   disk.readOnly ? i18nc("a disk image", "%1 (read-only)", disk.file) : disk.file);
        }
        for (const SharedFolderConfig &folder : config.sharedFolders) {
            addRow(i18nc("@label %1 is the name of a shared folder", "Shared folder %1:", folder.name),
                   folder.readOnly ? i18nc("a folder", "%1 (read-only)", folder.path) : folder.path);
        }
        for (const UsbDeviceConfig &device : config.usbDevices) {
            addRow(i18nc("@label", "USB device:"), UsbDevices::title(device));
        }
        const auto addDrive = [this, &entry](const QString &id, const QString &label, const QString &file, const QString &icon, const QString &toolTip) {
            auto *row = new QWidget(widget());
            auto *rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            auto *name = new QLabel(row);
            name->setTextFormat(Qt::PlainText);
            name->setText(file.isEmpty() ? i18nc("a CD or floppy drive", "Empty") : QFileInfo(file).fileName());
            name->setToolTip(file);
            auto *insert = new QPushButton(QIcon::fromTheme(icon), i18nc("@action:button", "Insert…"), row);
            insert->setObjectName(u"insert-"_s + id);
            insert->setToolTip(toolTip);
            auto *eject = new QPushButton(QIcon::fromTheme(u"media-eject"_s), i18nc("@action:button", "Eject"), row);
            eject->setObjectName(u"eject-"_s + id);
            eject->setEnabled(!file.isEmpty());
            insert->setEnabled(entry.vm.usable());
            connect(insert, &QPushButton::clicked, this, [this, id] {
                Q_EMIT insertRequested(id);
            });
            connect(eject, &QPushButton::clicked, this, [this, id] {
                Q_EMIT ejectRequested(id);
            });
            rowLayout->addWidget(name, 1);
            rowLayout->addWidget(insert);
            rowLayout->addWidget(eject);
            m_form->addRow(label, row);
        };
        for (const CdromConfig &cdrom : config.cdroms) {
            addDrive(cdrom.id,
                     i18nc("@label %1 is an identifier such as cd0", "CD drive %1:", cdrom.id),
                     cdrom.file,
                     u"media-optical"_s,
                     i18nc("@info:tooltip", "Put an ISO file in the drive"));
        }
        for (const FloppyConfig &floppy : config.floppies) {
            addDrive(floppy.id,
                     i18nc("@label %1 is an identifier such as fd0", "Floppy drive %1:", floppy.id),
                     floppy.file,
                     u"media-floppy"_s,
                     i18nc("@info:tooltip", "Put a floppy image in the drive"));
        }
        for (const NicConfig &nic : config.nics) {
            addRow(i18nc("@label %1 is an identifier such as net0", "Network %1:", nic.id), networkText(nic));
        }
        addRow(i18nc("@label", "Starts at login:"), config.lifecycle.autostart ? i18n("Yes") : i18n("No"));
    }
    if (entry.status && entry.status->lastExit && entry.state() == VmState::Stopped) {
        const LastExit &last = *entry.status->lastExit;
        addRow(i18nc("@label", "Last run:"),
               i18nc("date and time, how the run ended", "%1: %2", QLocale().toString(last.time.toLocalTime(), QLocale::ShortFormat), last.summary()));
    }
    addRow(i18nc("@label", "Folder:"), entry.vm.folder);
}

} // namespace PlasmaVm
