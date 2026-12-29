// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "physicaldiskdialog.h"

#include "messages.h"

#include <KLocalizedString>
#include <KMessageWidget>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

PhysicalDiskDialog::PhysicalDiskDialog(const QList<PhysicalDisks::Disk> &disks, QWidget *parent)
    : QDialog(parent)
    , m_disks(disks)
{
    setWindowTitle(i18nc("@title:window", "Physical Disk"));
    auto *layout = new QVBoxLayout(this);
    auto *text = new QLabel(i18n("The virtual machine uses the whole disk directly. This computer cannot use it meanwhile, and asks for the password at every start. "
                                 "Disks that this computer uses cannot be chosen."),
                            this);
    text->setWordWrap(true);
    layout->addWidget(text);
    m_list = new QTreeWidget(this);
    m_list->setObjectName("physicaldisks"_L1);
    m_list->setAccessibleName(i18nc("@title", "Physical Disks"));
    m_list->setRootIsDecorated(false);
    m_list->setHeaderLabels({i18nc("@title:column", "Disk"), i18nc("@title:column", "Connection"), i18nc("@title:column", "Use"), i18nc("@title:column", "On It")});
    layout->addWidget(m_list, 1);
    for (const PhysicalDisks::Disk &disk : std::as_const(m_disks)) {
        const QString problem = PhysicalDisks::problem(disk);
        const QString use = !disk.uses.isEmpty() ? disk.uses.join(u", "_s)
            : problem.isEmpty()                  ? i18nc("a disk that a VM can have", "Free")
                                                 : i18nc("a disk that a VM cannot have", "Not possible");
        auto *item = new QTreeWidgetItem(m_list, {PhysicalDisks::title(disk), disk.connection, use, disk.contents.join(u", "_s)});
        item->setIcon(0, QIcon::fromTheme(disk.connection == "USB"_L1 ? u"drive-harddisk-usb"_s : u"drive-harddisk"_s, QIcon::fromTheme(u"drive-harddisk"_s)));
        item->setToolTip(0, problem.isEmpty() ? disk.lastingName : problem);
        item->setToolTip(3, disk.contents.join(u'\n'));
        if (!problem.isEmpty()) {
            item->setFlags(Qt::NoItemFlags);
        }
    }
    for (int column = 0; column < 3; ++column) {
        m_list->resizeColumnToContents(column);
    }
    m_readOnly = new QCheckBox(i18nc("@option:check", "Read only: the guest cannot change the disk"), this);
    m_readOnly->setObjectName("physicalreadonly"_L1);
    layout->addWidget(m_readOnly);
    m_consequence = new KMessageWidget(this);
    m_consequence->setObjectName("consequence"_L1);
    m_consequence->setCloseButtonVisible(false);
    m_consequence->setWordWrap(true);
    m_consequence->hide();
    layout->addWidget(m_consequence);
    m_buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    auto *use = m_buttons->addButton(i18nc("@action:button", "Use This Disk"), QDialogButtonBox::AcceptRole);
    use->setObjectName("usedisk"_L1);
    use->setIcon(QIcon::fromTheme(u"list-add"_s));
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_buttons, &QDialogButtonBox::accepted, this, [this] {
        if (const PhysicalDisks::Disk *disk = selected()) {
            Q_EMIT chosen(*disk, m_readOnly->isChecked());
            accept();
        }
    });
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &PhysicalDiskDialog::showSelected);
    connect(m_readOnly, &QCheckBox::toggled, this, &PhysicalDiskDialog::showSelected);
    showSelected();
    resize(820, 420);
}

const PhysicalDisks::Disk *PhysicalDiskDialog::selected() const
{
    const QList<QTreeWidgetItem *> items = m_list->selectedItems();
    return items.isEmpty() ? nullptr : &m_disks.at(m_list->indexOfTopLevelItem(items.constFirst()));
}

void PhysicalDiskDialog::showSelected()
{
    const PhysicalDisks::Disk *disk = selected();
    auto *use = m_buttons->findChild<QPushButton *>(u"usedisk"_s);
    use->setEnabled(disk != nullptr);
    if (disk == nullptr) {
        return;
    }
    if (disk->readOnly) {
        m_readOnly->setChecked(true);
    }
    m_readOnly->setEnabled(!disk->readOnly);
    m_consequence->setMessageType(m_readOnly->isChecked() ? KMessageWidget::Information : KMessageWidget::Warning);
    m_consequence->setText(Messages::asRichText(PhysicalDisks::consequence(*disk, m_readOnly->isChecked())));
    m_consequence->show();
}

} // namespace PlasmaVm
