// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "snapshotstab.h"

#include "manage/inventory.h"
#include "messages.h"
#include "registry/localaccess.h"
#include "util/background.h"

#include <KGuiItem>
#include <KLocalizedString>
#include <KMessageDialog>
#include <KMessageWidget>
#include <KStandardGuiItem>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int IdRole = Qt::UserRole;
/// Of the picture of a snapshot, in pixels.
constexpr QSize PictureSize(320, 240);
/// A picture larger than this was not made by this program.
constexpr int MaxPictureSide = 16384;

/// Reads the picture of a snapshot, scaled to what is shown. The file is untrusted.
QImage readPicture(const QString &file)
{
    QImageReader reader(file, "PNG");
    const QSize size = reader.size();
    if (!size.isValid() || size.width() > MaxPictureSide || size.height() > MaxPictureSide) {
        return {};
    }
    if (size.width() > PictureSize.width() || size.height() > PictureSize.height()) {
        reader.setScaledSize(size.scaled(PictureSize, Qt::KeepAspectRatio));
    }
    return reader.read();
}

/// All known VMs, for the checks of a start.
Result<QStringList> notesOf(const Result<Snapshots::Outcome> &outcome)
{
    if (!outcome) {
        return fail(outcome.error());
    }
    return outcome->notes;
}

} // namespace

SnapshotDialog::SnapshotDialog(const KnownVm &vm, SnapshotIndex index, QWidget *parent)
    : QDialog(parent)
    , m_index(std::move(index))
{
    setWindowTitle(i18nc("@title:window", "Take Snapshot"));
    build();
    qsizetype number = m_index.snapshots.size();
    QString name;
    do {
        name = i18nc("name for a new snapshot", "Snapshot %1", ++number);
    } while (!m_index.checkName(name));
    m_name->setText(name);
    m_name->selectAll();

    m_state = new QCheckBox(i18nc("@option:check", "Keep the running state"), this);
    m_state->setObjectName("state"_L1);
    m_state->setToolTip(i18nc("@info:tooltip",
                              "Restoring then goes on at this very moment, with every program open. Without it, the guest starts from its disks, as after a "
                              "power cut. It takes about as much disk space as the guest uses memory."));
    m_state->setEnabled(false);
    m_note = new QLabel(i18n("Looking up what is possible…"), this);
    m_note->setObjectName("statenote"_L1);
    m_note->setTextFormat(Qt::PlainText);
    m_note->setWordWrap(true);
    auto *form = findChild<QFormLayout *>();
    form->addRow(QString(), m_state);
    form->addRow(QString(), m_note);
    runInBackground(
        this,
        [vm] {
            return Snapshots::ability(vm);
        },
        [this](const Snapshots::Ability &ability) {
            showAbility(ability);
        });
    check();
}

SnapshotDialog::SnapshotDialog(const Snapshot &snapshot, SnapshotIndex index, QWidget *parent)
    : QDialog(parent)
    , m_index(std::move(index))
    , m_id(snapshot.id)
{
    setWindowTitle(i18nc("@title:window", "Edit Snapshot"));
    build();
    m_name->setText(snapshot.name);
    m_description->setPlainText(snapshot.description);
    check();
}

void SnapshotDialog::build()
{
    auto *layout = new QVBoxLayout(this);
    m_message = new KMessageWidget(this);
    m_message->setObjectName("message"_L1);
    m_message->setMessageType(KMessageWidget::Error);
    m_message->setCloseButtonVisible(false);
    m_message->setWordWrap(true);
    m_message->hide();
    layout->addWidget(m_message);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    m_name = new QLineEdit(this);
    m_name->setObjectName("name"_L1);
    m_name->setMaxLength(SnapshotIndex::MaxNameLength);
    form->addRow(i18nc("@label:textbox", "Name:"), m_name);
    m_description = new QPlainTextEdit(this);
    m_description->setObjectName("description"_L1);
    m_description->setTabChangesFocus(true);
    form->addRow(i18nc("@label:textbox", "Description:"), m_description);
    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_name, &QLineEdit::textChanged, this, &SnapshotDialog::check);
    connect(m_description, &QPlainTextEdit::textChanged, this, &SnapshotDialog::check);
    m_name->setFocus();
    resize(520, 320);
}

Snapshots::Request SnapshotDialog::request() const
{
    return {m_name->text().trimmed(), m_description->toPlainText(), m_state != nullptr && m_state->isChecked()};
}

void SnapshotDialog::showAbility(const Snapshots::Ability &ability)
{
    m_obstacle = ability.obstacle;
    const bool state = ability.active && ability.stateObstacle.isEmpty();
    m_state->setEnabled(state);
    m_state->setChecked(state);
    m_note->setText(ability.active ? ability.stateObstacle : i18n("The virtual machine is off, so there is no running state."));
    m_note->setVisible(!m_note->text().isEmpty());
    check();
}

void SnapshotDialog::check()
{
    QString problem = m_obstacle;
    const Snapshots::Request now = request();
    // An empty field needs no explanation.
    if (problem.isEmpty() && !now.name.isEmpty()) {
        if (const Status name = m_index.checkName(now.name, m_id); !name) {
            problem = name.error().fullText();
        } else if (const Status description = SnapshotIndex::checkDescription(now.description); !description) {
            problem = description.error().fullText();
        }
    }
    m_message->setText(Messages::asRichText(problem));
    m_message->setVisible(!problem.isEmpty());
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(problem.isEmpty() && !now.name.isEmpty());
}

SnapshotsTab::SnapshotsTab(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    m_message = new KMessageWidget(this);
    m_message->setObjectName("snapshotmessage"_L1);
    m_message->setWordWrap(true);
    m_message->hide();
    layout->addWidget(m_message);

    auto *buttons = new QHBoxLayout;
    const auto addButton = [&](const QString &name, const QString &icon, const QString &text, void (SnapshotsTab::*slot)()) {
        auto *button = new QPushButton(QIcon::fromTheme(icon), text, this);
        button->setObjectName(name);
        connect(button, &QPushButton::clicked, this, slot);
        buttons->addWidget(button);
        return button;
    };
    m_take = addButton(u"take"_s, u"camera-photo"_s, i18nc("@action:button", "Take Snapshot…"), &SnapshotsTab::take);
    m_restore = addButton(u"restore"_s, u"edit-undo"_s, i18nc("@action:button", "Restore…"), &SnapshotsTab::restore);
    m_edit = addButton(u"edit"_s, u"document-edit"_s, i18nc("@action:button", "Edit…"), &SnapshotsTab::edit);
    m_delete = addButton(u"delete"_s, u"edit-delete"_s, i18nc("@action:button", "Delete…"), &SnapshotsTab::remove);
    buttons->addStretch();
    layout->addLayout(buttons);

    auto *splitter = new QSplitter(this);
    splitter->setChildrenCollapsible(false);
    m_tree = new QTreeWidget(splitter);
    m_tree->setObjectName("snapshots"_L1);
    m_tree->setAccessibleName(i18nc("@title", "Snapshots"));
    m_tree->setHeaderLabels({i18nc("@title:column", "Name"), i18nc("@title:column", "Taken"), i18nc("@title:column", "Contents")});
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_tree->setItemsExpandable(false);
    m_tree->setExpandsOnDoubleClick(false);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &SnapshotsTab::showDetails);
    splitter->addWidget(m_tree);

    auto *area = new QScrollArea(splitter);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto *details = new QWidget(area);
    auto *detailsLayout = new QVBoxLayout(details);
    m_picture = new QLabel(details);
    m_picture->setObjectName("picture"_L1);
    m_picture->setAlignment(Qt::AlignCenter);
    m_title = new QLabel(details);
    m_title->setObjectName("title"_L1);
    m_title->setTextFormat(Qt::PlainText);
    m_title->setWordWrap(true);
    QFont bold = m_title->font();
    bold.setBold(true);
    m_title->setFont(bold);
    m_details = new QLabel(details);
    m_details->setObjectName("details"_L1);
    m_details->setTextFormat(Qt::PlainText);
    m_details->setWordWrap(true);
    m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    detailsLayout->addWidget(m_picture);
    detailsLayout->addWidget(m_title);
    detailsLayout->addWidget(m_details);
    detailsLayout->addStretch();
    area->setWidget(details);
    splitter->addWidget(area);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes({440, 360});
    layout->addWidget(splitter, 1);
    showDetails();
}

void SnapshotsTab::setVm(const VmEntry *entry, bool idle)
{
    const KnownVm vm = entry != nullptr && entry->vm.usable() ? entry->vm : KnownVm();
    const bool other = vm.folder != m_vm.folder;
    if (other) {
        m_message->hide();
        m_readable = false;
        m_index = {};
        m_tree->clear();
    }
    m_vm = vm;
    m_active = entry != nullptr && (entry->state() == VmState::Running || entry->state() == VmState::Paused);
    m_idle = idle && entry != nullptr && entry->status.has_value();
    if (other) {
        showDetails();
        reload();
    } else {
        updateButtons();
    }
}

void SnapshotsTab::reload()
{
    const int request = ++m_request;
    if (m_vm.folder.isEmpty()) {
        return;
    }
    runInBackground(
        this,
        [folder = m_vm.folder] {
            return Snapshots::list(folder);
        },
        [this, request](const Result<SnapshotIndex> &index) {
            if (request == m_request) {
                showIndex(index);
            }
        });
}

void SnapshotsTab::showNotes(const QStringList &notes)
{
    m_message->setMessageType(KMessageWidget::Warning);
    m_message->setCloseButtonVisible(true);
    m_message->setText(Messages::asRichText(notes.join(u'\n')));
    m_message->setVisible(!notes.isEmpty());
}

void SnapshotsTab::showIndex(const Result<SnapshotIndex> &index)
{
    if (!index) {
        m_readable = false;
        m_index = {};
        m_tree->clear();
        m_message->setMessageType(KMessageWidget::Error);
        m_message->setCloseButtonVisible(false);
        m_message->setText(Messages::asRichText(index.error().fullText()));
        m_message->show();
        showDetails();
        return;
    }
    if (m_readable && *index == m_index) {
        return;
    }
    if (!m_readable && m_message->messageType() == KMessageWidget::Error) {
        m_message->hide();
    }
    const Snapshot *before = selected();
    const QString wanted = before != nullptr ? before->id : QString();
    m_readable = true;
    m_index = *index;
    {
        const QSignalBlocker blocker(m_tree);
        m_tree->clear();
        QHash<QString, QTreeWidgetItem *> items;
        // A snapshot comes after the one that it was made from only as long as nobody edits the file,
        // so the items are made first and then put in their place.
        for (const Snapshot &snapshot : std::as_const(m_index.snapshots)) {
            auto *item = new QTreeWidgetItem;
            item->setText(0, snapshot.name);
            item->setText(1, QLocale().toString(snapshot.created.toLocalTime(), QLocale::ShortFormat));
            item->setText(2, snapshot.hasState ? i18nc("contents of a snapshot", "Disks and running state") : i18nc("contents of a snapshot", "Disks"));
            item->setIcon(0, QIcon::fromTheme(snapshot.hasState ? u"media-playback-start"_s : u"drive-harddisk"_s));
            item->setData(0, IdRole, snapshot.id);
            items.insert(snapshot.id, item);
        }
        const auto place = [&](QTreeWidgetItem *item, const QString &parent) {
            if (QTreeWidgetItem *above = items.value(parent)) {
                above->addChild(item);
            } else {
                m_tree->addTopLevelItem(item);
            }
        };
        for (const Snapshot &snapshot : std::as_const(m_index.snapshots)) {
            place(items.value(snapshot.id), snapshot.parent);
        }
        if (!m_index.snapshots.isEmpty()) {
            auto *present = new QTreeWidgetItem;
            present->setText(0, i18nc("@item the virtual machine as it is, below the snapshot that it comes from", "Present state"));
            present->setIcon(0, QIcon::fromTheme(u"computer"_s));
            QFont italic = m_tree->font();
            italic.setItalic(true);
            present->setFont(0, italic);
            place(present, m_index.current);
            m_tree->setCurrentItem(items.value(wanted, present));
        }
        m_tree->expandAll();
    }
    showDetails();
}

const Snapshot *SnapshotsTab::selected() const
{
    const QTreeWidgetItem *item = m_tree->currentItem();
    return item != nullptr ? m_index.find(item->data(0, IdRole).toString()) : nullptr;
}

void SnapshotsTab::updateButtons()
{
    const bool possible = m_idle && m_readable;
    const bool chosen = possible && selected() != nullptr;
    m_take->setEnabled(possible);
    m_restore->setEnabled(chosen);
    m_edit->setEnabled(chosen);
    m_delete->setEnabled(chosen);
}

void SnapshotsTab::showDetails()
{
    updateButtons();
    const Snapshot *snapshot = selected();
    m_picture->clear();
    m_picture->hide();
    if (snapshot == nullptr) {
        m_title->setText(m_index.snapshots.isEmpty() ? i18n("There are no snapshots") : i18n("Present state"));
        m_details->setText(
            m_index.snapshots.isEmpty()
                ? i18n("A snapshot keeps the virtual machine as it is now, so that you can go back to it. It is stored in the disk images, so it is no backup.")
                : i18n("The virtual machine as it is. Take a snapshot to be able to return to it."));
        return;
    }
    m_title->setText(snapshot->name);
    QStringList lines{QLocale().toString(snapshot->created.toLocalTime(), QLocale::LongFormat)};
    if (snapshot->hasState) {
        lines.append(snapshot->wasRunning ? i18n("With the running state") : i18n("With the running state, paused"));
    }
    if (snapshot->automatic) {
        lines.append(i18n("Made automatically. Give it another name to keep it."));
    }
    if (!snapshot->description.isEmpty()) {
        lines += {QString(), snapshot->description};
    }
    m_details->setText(lines.join(u'\n'));
    runInBackground(
        this,
        [file = Snapshots::pictureFile(m_vm.folder, snapshot->id)] {
            return readPicture(file);
        },
        [this, id = snapshot->id, folder = m_vm.folder](const QImage &picture) {
            const Snapshot *now = selected();
            if (!picture.isNull() && now != nullptr && now->id == id && m_vm.folder == folder) {
                m_picture->setPixmap(QPixmap::fromImage(picture));
                m_picture->setAccessibleName(i18nc("@info", "Picture of the screen of %1", now->name));
                m_picture->show();
            }
        });
}

void SnapshotsTab::take()
{
    auto *dialog = new SnapshotDialog(m_vm, m_index, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog, vm = m_vm] {
        Q_EMIT requested(vm.folder, i18nc("state of a virtual machine", "Taking a snapshot"), [vm, request = dialog->request()] {
            return notesOf(Snapshots::take(vm, request));
        });
    });
    dialog->open();
}

void SnapshotsTab::restore()
{
    const Snapshot *snapshot = selected();
    if (snapshot == nullptr) {
        return;
    }
    QString text = i18n("Restore %1? Everything that changed since then is lost: files on the disks, and settings of the virtual machine.", snapshot->name);
    if (m_active) {
        text += u"\n\n"_s + i18n("The virtual machine is running. It is turned off first, without the chance to save anything.");
    }
    text += u"\n\n"_s + i18n("To be able to return to the present state, take a snapshot of it first.");
    auto *dialog = new KMessageDialog(KMessageDialog::WarningContinueCancel, Messages::asRichText(text), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setCaption(i18nc("@title:window", "Restore Snapshot"));
    dialog->setButtons(KGuiItem(i18nc("@action:button", "Restore"), u"edit-undo"_s), KGuiItem(), KStandardGuiItem::cancel());
    if (snapshot->hasState) {
        dialog->setDontAskAgainText(i18nc("@option:check", "Only the disks, without the running state"));
        dialog->setDontAskAgainChecked(false);
    }
    connect(dialog, &QDialog::finished, this, [this, dialog, vm = m_vm, id = snapshot->id, active = m_active](int result) {
        if (result != KMessageDialog::PrimaryAction) {
            return;
        }
        const Snapshots::RestoreOptions options{!dialog->isDontAskAgainChecked(), active};
        if (!options.useState) {
            restoreNow(vm, id, options);
            return;
        }
        // The running state can use things of this computer that came with a copy (CFG-36).
        runInBackground(
            this,
            [vm, id] {
                return Snapshots::openThings(vm, id);
            },
            [this, vm, id, options](const Result<QStringList> &things) {
                if (!things) {
                    Messages::showError(this, things.error());
                } else if (things->isEmpty()) {
                    restoreNow(vm, id, options);
                } else {
                    Messages::askDangerous(this,
                                           i18nc("@title:window", "Things of This Computer"),
                                           LocalAccess::question(vm.validConfig().name, *things),
                                           i18nc("@action:button", "Agree and Restore"),
                                           u"edit-undo"_s,
                                           [this, vm, id, options] {
                                               if (const Status agreed = Snapshots::agree(vm, id); !agreed) {
                                                   Messages::showError(this, agreed.error());
                                                   return;
                                               }
                                               restoreNow(vm, id, options);
                                           });
                }
            });
    });
    dialog->open();
}

void SnapshotsTab::restoreNow(const KnownVm &vm, const QString &id, const Snapshots::RestoreOptions &options)
{
    Q_EMIT requested(vm.folder, i18nc("state of a virtual machine", "Restoring"), [vm, id, options]() -> Result<QStringList> {
        // Without the other VMs it is unknown whether one of them uses an image of the snapshot.
        const Result<Inventory> inventory = Inventory::load();
        if (!inventory) {
            return fail(inventory.error());
        }
        return notesOf(Snapshots::restore(vm, inventory->discovery.vms, id, options));
    });
}

void SnapshotsTab::edit()
{
    const Snapshot *snapshot = selected();
    if (snapshot == nullptr) {
        return;
    }
    auto *dialog = new SnapshotDialog(*snapshot, m_index, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog, folder = m_vm.folder, id = snapshot->id] {
        Q_EMIT requested(folder, i18nc("state of a virtual machine", "Changing"), [folder, id, request = dialog->request()]() -> Result<QStringList> {
            if (const Status changed = Snapshots::edit(folder, id, request.name, request.description); !changed) {
                return fail(changed.error());
            }
            return QStringList();
        });
    });
    dialog->open();
}

void SnapshotsTab::remove()
{
    const Snapshot *snapshot = selected();
    if (snapshot == nullptr) {
        return;
    }
    Messages::askDangerous(this,
                           i18nc("@title:window", "Delete Snapshot"),
                           i18n("Delete %1? You cannot go back to it any more. The present state and the other snapshots stay.", snapshot->name),
                           i18nc("@action:button", "Delete"),
                           u"edit-delete"_s,
                           [this, vm = m_vm, id = snapshot->id] {
                               Q_EMIT requested(vm.folder, i18nc("state of a virtual machine", "Deleting a snapshot"), [vm, id] {
                                   return notesOf(Snapshots::remove(vm, id));
                               });
                           });
}

} // namespace PlasmaVm
