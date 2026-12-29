// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "browsedialog.h"

#include "wrappedlabel.h"

#include <KLocalizedString>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLocale>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <iterator>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

BrowseDialog::BrowseDialog(const VmConfig &config, const SnapshotIndex &snapshots, QWidget *parent)
    : QDialog(parent)
    , m_disk(new QComboBox(this))
    , m_moment(new QComboBox(this))
{
    setWindowTitle(i18nc("@title:window %1 is the name of a virtual machine", "Browse Files of %1", config.name));
    auto *layout = new QVBoxLayout(this);
    auto *note = new WrappedLabel(i18n("The files on the disk open in the file manager, to look at and to copy. Nothing on the disk changes."), this);
    note->setMinimumWidth(fontMetrics().averageCharWidth() * 60);
    layout->addWidget(note);

    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_disk->setObjectName("disk"_L1);
    const QList<DiskConfig> disks = disksOf(config);
    for (const DiskConfig &disk : disks) {
        m_disk->addItem(QIcon::fromTheme(u"drive-harddisk"_s), disk.id, disk.id);
    }
    form->addRow(i18nc("@label:listbox", "Disk:"), m_disk);
    m_moment->setObjectName("moment"_L1);
    m_moment->addItem(QIcon::fromTheme(u"computer"_s), i18nc("@item:inlistbox the disk of a virtual machine", "As it is now"), QString());
    // The newest first.
    for (auto snapshot = snapshots.snapshots.crbegin(); snapshot != snapshots.snapshots.crend(); ++snapshot) {
        m_moment->addItem(QIcon::fromTheme(u"camera-photo"_s),
                          i18nc("@item:inlistbox a snapshot and when it was made",
                                "%1 (%2)",
                                snapshot->name,
                                QLocale().toString(snapshot->created.toLocalTime(), QLocale::ShortFormat)),
                          snapshot->id);
    }
    m_moment->setEnabled(m_moment->count() > 1);
    form->addRow(i18nc("@label:listbox how the disk was at a moment", "State:"), m_moment);
    layout->addLayout(form);
    layout->addStretch();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    QPushButton *open = buttons->addButton(i18nc("@action:button", "Browse"), QDialogButtonBox::AcceptRole);
    open->setObjectName("browse"_L1);
    open->setIcon(QIcon::fromTheme(u"document-open-folder"_s));
    open->setDefault(true);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

QList<DiskConfig> BrowseDialog::disksOf(const VmConfig &config)
{
    QList<DiskConfig> disks;
    std::ranges::copy_if(config.disks, std::back_inserter(disks), [](const DiskConfig &disk) {
        return !disk.physical;
    });
    return disks;
}

QString BrowseDialog::disk() const
{
    return m_disk->currentData().toString();
}

QString BrowseDialog::snapshot() const
{
    return m_moment->currentData().toString();
}

} // namespace PlasmaVm
