// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "sharedfoldersedit.h"

#include "dropdown.h"
#include "messages.h"

#include "config/hardware.h"
#include "manage/inventory.h"
#include "manage/sharedfolders.h"
#include "util/background.h"

#include <KLocalizedString>

#include <QCheckBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

QStringList columns(const SharedFolderConfig &folder)
{
    return {folder.name, folder.path, folder.readOnly ? i18nc("access to a folder", "Read only") : i18nc("access to a folder", "Read and write")};
}

} // namespace

SharedFoldersEdit::SharedFoldersEdit(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    auto *text = new QLabel(i18n("The guest can use these folders of this computer. What it writes there belongs to you."), this);
    text->setWordWrap(true);
    layout->addWidget(text);
    auto *row = new QHBoxLayout;
    layout->addLayout(row, 1);
    m_list = new QTreeWidget(this);
    m_list->setObjectName("folders"_L1);
    m_list->setAccessibleName(i18nc("@title", "Shared Folders"));
    m_list->setRootIsDecorated(false);
    m_list->setHeaderLabels({i18nc("@title:column", "Name"), i18nc("@title:column", "Folder"), i18nc("@title:column", "Access")});
    row->addWidget(m_list, 1);
    auto *buttons = new QVBoxLayout;
    row->addLayout(buttons);
    m_add = new QPushButton(QIcon::fromTheme(u"list-add"_s), i18nc("@action:button", "Add…"), this);
    m_add->setObjectName("addfolder"_L1);
    m_remove = new QPushButton(QIcon::fromTheme(u"list-remove"_s), i18nc("@action:button", "Remove"), this);
    m_remove->setObjectName("removefolder"_L1);
    m_remove->setToolTip(i18nc("@info:tooltip", "The guest cannot use the folder any more. The folder and everything in it stay."));
    buttons->addWidget(m_add);
    buttons->addWidget(m_remove);
    buttons->addStretch();

    m_box = new QGroupBox(this);
    m_box->setObjectName("folderbox"_L1);
    layout->addWidget(m_box);
    auto *form = new QFormLayout(m_box);
    m_name = new QLineEdit(m_box);
    m_name->setObjectName("foldername"_L1);
    m_name->setToolTip(i18nc("@info:tooltip", "The name by which the guest finds the folder: letters, digits, and - _ ."));
    form->addRow(i18nc("@label:textbox", "Name for the guest:"), m_name);
    m_way = new DropDown(m_box);
    m_way->setObjectName("folderway"_L1);
    for (const ShareWay way : {ShareWay::Virtiofs, ShareWay::NineP}) {
        m_way->addItem(Hardware::label(way), static_cast<int>(way));
    }
    m_way->setToolTip(i18nc("@info:tooltip", "virtiofs is fast, and suits Linux since 5.4 and Microsoft Windows since 8. 9p is for older Linux systems."));
    form->addRow(i18nc("@label:listbox how a folder is shared", "Shared with:"), m_way);
    m_readOnly = new QCheckBox(i18nc("@option:check", "Read only"), m_box);
    m_readOnly->setObjectName("folderreadonly"_L1);
    form->addRow(QString(), m_readOnly);
    m_help = new QLabel(m_box);
    m_help->setObjectName("folderhelp"_L1);
    m_help->setTextFormat(Qt::RichText);
    m_help->setWordWrap(true);
    m_help->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    form->addRow(m_help);

    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &SharedFoldersEdit::showSelected);
    connect(m_add, &QPushButton::clicked, this, &SharedFoldersEdit::askFolder);
    connect(m_remove, &QPushButton::clicked, this, [this] {
        if (const qsizetype current = selected(); current >= 0) {
            Q_EMIT removeRequested(m_folders.at(current).id);
        }
    });
    connect(m_name, &QLineEdit::textEdited, this, &SharedFoldersEdit::applySelected);
    connect(m_readOnly, &QCheckBox::clicked, this, &SharedFoldersEdit::applySelected);
    connect(m_way, &QComboBox::currentIndexChanged, this, &SharedFoldersEdit::applySelected);
}

void SharedFoldersEdit::setFolders(const QList<SharedFolderConfig> &folders)
{
    const bool added = folders.size() > m_folders.size() && !m_folders.isEmpty();
    m_folders = folders;
    refresh();
    if (added) {
        m_list->setCurrentItem(m_list->topLevelItem(m_list->topLevelItemCount() - 1));
    }
}

QList<SharedFolderConfig> SharedFoldersEdit::folders() const
{
    return m_folders;
}

void SharedFoldersEdit::askFolder()
{
    auto *dialog = new QFileDialog(this, i18nc("@title:window", "Share a Folder"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::Directory);
    dialog->setOption(QFileDialog::ShowDirsOnly);
    connect(dialog, &QFileDialog::fileSelected, this, &SharedFoldersEdit::chooseFolder);
    dialog->open();
}

void SharedFoldersEdit::chooseFolder(const QString &path)
{
    runInBackground(
        this,
        [path] {
            const Result<Inventory> inventory = Inventory::load();
            return SharedFolders::question(path, inventory.value_or(Inventory{}));
        },
        [this, path](const QString &question) {
            if (question.isEmpty()) {
                Q_EMIT addRequested(path);
                return;
            }
            Messages::askDangerous(this,
                                   i18nc("@title:window", "Share a Folder"),
                                   question,
                                   i18nc("@action:button", "Share"),
                                   u"folder-publicshare"_s,
                                   [this, path] {
                                       Q_EMIT addRequested(path);
                                   });
        });
}

qsizetype SharedFoldersEdit::selected() const
{
    return m_list->indexOfTopLevelItem(m_list->currentItem());
}

void SharedFoldersEdit::refresh()
{
    const qsizetype row = std::clamp<qsizetype>(selected(), 0, std::max<qsizetype>(m_folders.size() - 1, 0));
    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        for (qsizetype i = 0; i < m_folders.size(); ++i) {
            auto *item = new QTreeWidgetItem(m_list, columns(m_folders.at(i)));
            item->setIcon(0, QIcon::fromTheme(u"folder-publicshare"_s, QIcon::fromTheme(u"folder"_s)));
            if (i == row) {
                m_list->setCurrentItem(item);
            }
        }
        for (int column = 0; column < 2; ++column) {
            m_list->resizeColumnToContents(column);
        }
    }
    m_add->setEnabled(m_folders.size() < Limits::MaxSharedFolders);
    showSelected();
}

void SharedFoldersEdit::showSelected()
{
    const qsizetype row = selected();
    m_remove->setEnabled(row >= 0);
    m_box->setVisible(row >= 0);
    if (row < 0) {
        return;
    }
    const SharedFolderConfig &folder = m_folders.at(row);
    const QSignalBlocker blocker(m_way);
    m_box->setTitle(folder.path);
    if (m_name->text() != folder.name) {
        m_name->setText(folder.name);
    }
    m_readOnly->setChecked(folder.readOnly);
    m_way->setCurrentIndex(m_way->findData(static_cast<int>(folder.way)));
    showHelp();
}

void SharedFoldersEdit::showHelp()
{
    const SharedFolderConfig &folder = m_folders.at(selected());
    if (!isShareName(folder.name)) {
        m_help->setText(i18n("This name is not possible. Use letters, digits, and - _ .").toHtmlEscaped());
        return;
    }
    const auto line = [](const QString &text) -> QString {
        return u"<br/><code>"_s + text.toHtmlEscaped() + u"</code>"_s;
    };
    m_help->setText(u"<p>"_s + i18n("Linux, for now:").toHtmlEscaped() + line(SharedFolders::mountCommand(folder)) + u"</p><p>"_s
                    + i18n("Linux, at every start, as a line in /etc/fstab:").toHtmlEscaped() + line(SharedFolders::fstabLine(folder)) + u"</p><p>"_s
                    + i18n("Microsoft Windows:").toHtmlEscaped() + u"<br/>"_s + SharedFolders::windowsText(folder).toHtmlEscaped() + u"</p>"_s);
}

void SharedFoldersEdit::applySelected()
{
    const qsizetype row = selected();
    if (row < 0) {
        return;
    }
    SharedFolderConfig &folder = m_folders[row];
    folder.name = m_name->text().trimmed();
    folder.readOnly = m_readOnly->isChecked();
    folder.way = static_cast<ShareWay>(m_way->currentData().toInt());
    const QStringList texts = columns(folder);
    for (int column = 0; column < texts.size(); ++column) {
        m_list->topLevelItem(static_cast<int>(row))->setText(column, texts.at(column));
    }
    showHelp();
    Q_EMIT changed();
}

} // namespace PlasmaVm
