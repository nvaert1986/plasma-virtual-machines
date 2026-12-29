// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "diskfilesdialog.h"

#include "wrappedlabel.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

DiskFilesDialog::DiskFilesDialog(const QString &vmName, const QList<Row> &rows, const QString &result, QWidget *parent)
    : QDialog(parent)
    , m_rows(rows)
    , m_list(new QTreeWidget(this))
    , m_note(new WrappedLabel(QString(), this))
    , m_compact(new QPushButton(QIcon::fromTheme(u"zoom-out"_s), i18nc("@action:button makes a disk image take less space", "Make Smaller"), this))
    , m_move(new QPushButton(QIcon::fromTheme(u"folder-move"_s), i18nc("@action:button", "Move…"), this))
{
    setWindowTitle(i18nc("@title:window", "Disk Images of %1", vmName));
    auto *layout = new QVBoxLayout(this);
    if (!result.isEmpty()) {
        auto *done = new WrappedLabel(result, this);
        done->setTextFormat(Qt::PlainText);
        done->setObjectName("diskresult"_L1);
        layout->addWidget(done);
    }
    m_list->setObjectName("diskfiles"_L1);
    m_list->setAccessibleName(i18nc("@label", "Disk images"));
    m_list->setRootIsDecorated(false);
    m_list->setHeaderLabels({i18nc("@title:column", "Disk"),
                             i18nc("@title:column size of a disk as the guest sees it", "Size"),
                             i18nc("@title:column space that a file takes", "Takes"),
                             i18nc("@title:column", "File")});
    const KFormat format;
    for (const Row &row : std::as_const(m_rows)) {
        const bool known = row.usage.sizeBytes > 0;
        auto *item = new QTreeWidgetItem(m_list,
                                         {row.id,
                                          known ? format.formatByteSize(static_cast<double>(row.usage.sizeBytes)) : QString(),
                                          known ? format.formatByteSize(static_cast<double>(row.usage.usedBytes)) : QString(),
                                          row.usage.file});
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        item->setToolTip(3, row.usage.file);
    }
    for (int column = 0; column < 3; ++column) {
        m_list->resizeColumnToContents(column);
    }
    m_list->setTextElideMode(Qt::ElideMiddle);
    m_list->setMinimumSize(fontMetrics().averageCharWidth() * 85, fontMetrics().height() * 7);
    layout->addWidget(m_list, 1);
    m_note->setObjectName("disknote"_L1);
    m_note->setTextFormat(Qt::PlainText);
    layout->addWidget(m_note);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_compact->setObjectName("diskcompact"_L1);
    m_move->setObjectName("diskmove"_L1);
    buttons->addButton(m_compact, QDialogButtonBox::ActionRole);
    buttons->addButton(m_move, QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_list, &QTreeWidget::currentItemChanged, this, &DiskFilesDialog::update);
    connect(m_compact, &QPushButton::clicked, this, [this] {
        if (const Row *row = current()) {
            const QString id = row->id;
            accept();
            Q_EMIT compactWanted(id);
        }
    });
    connect(m_move, &QPushButton::clicked, this, &DiskFilesDialog::chooseFolder);
    if (m_list->topLevelItemCount() > 0) {
        m_list->setCurrentItem(m_list->topLevelItem(0));
    }
    update();
}

const DiskFilesDialog::Row *DiskFilesDialog::current() const
{
    const int index = m_list->indexOfTopLevelItem(m_list->currentItem());
    return index >= 0 && index < m_rows.size() ? &m_rows.at(index) : nullptr;
}

void DiskFilesDialog::update()
{
    const Row *row = current();
    m_compact->setEnabled(row != nullptr && row->usage.compactObstacle.isEmpty());
    m_move->setEnabled(row != nullptr && row->usage.moveObstacle.isEmpty());
    QString note;
    if (row != nullptr) {
        note = !row->usage.compactObstacle.isEmpty() ? row->usage.compactObstacle
            : row->usage.isLinked                    ? i18n(
                                                           "This is the disk of a linked clone. When it is made smaller or moved, it gets the whole content and no longer needs "
                                        "the original. It then takes more space.")
                                                     : i18n(
                                                           "A smaller image is a copy without the space that is empty. Both are compared before the old one goes, so there has to "
                                        "be room for the copy.");
    }
    m_note->setText(note);
}

void DiskFilesDialog::chooseFolder()
{
    const Row *row = current();
    if (row == nullptr) {
        return;
    }
    const QString id = row->id;
    const QString folder = QFileDialog::getExistingDirectory(this, i18nc("@title:window", "Move %1 To", id), QFileInfo(row->usage.file).path());
    if (!folder.isEmpty()) {
        accept();
        Q_EMIT moveWanted(id, folder);
    }
}

} // namespace PlasmaVm
