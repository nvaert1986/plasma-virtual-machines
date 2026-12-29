// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "diskoptionsedit.h"

#include "dropdown.h"

#include "config/hardware.h"

#include <KLocalizedString>

#include <QCheckBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QSpinBox>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

enum LimitKind {
    NoLimit,
    Together,
    Apart
};

constexpr double KiBPerMiB = 1024.0;

} // namespace

DiskOptionsEdit::DiskOptionsEdit(QWidget *parent)
    : QGroupBox(parent)
{
    setObjectName("diskoptions"_L1);
    auto *form = new QFormLayout(this);
    m_cache = new DropDown(this);
    m_cache->setObjectName("diskcache"_L1);
    m_cache->setToolTip(
        i18nc("@info:tooltip",
              "How writes of the guest reach the disk of this computer. Standard suits nearly every use. None saves memory for a large or busy disk. "
              "Unsafe is only for a system that can be installed again."));
    const QList<DiskCache> modes = Hardware::diskCaches();
    for (const DiskCache mode : modes) {
        m_cache->addItem(Hardware::label(mode), static_cast<int>(mode));
    }
    form->addRow(i18nc("@label:listbox", "Cache:"), m_cache);
    const auto addCheck = [this, form](QLatin1StringView name, const QString &text, const QString &hint) {
        auto *check = new QCheckBox(text, this);
        check->setObjectName(name);
        check->setToolTip(hint);
        form->addRow(QString(), check);
        connect(check, &QCheckBox::clicked, this, &DiskOptionsEdit::changed);
        return check;
    };
    m_discard = addCheck("diskdiscard"_L1,
                         i18nc("@option:check", "Give freed space back (discard)"),
                         i18nc("@info:tooltip", "The image becomes smaller when the guest deletes files"));
    m_ssd =
        addCheck("diskssd"_L1,
                 i18nc("@option:check", "Show it as an SSD"),
                 i18nc("@info:tooltip", "Microsoft Windows then gives freed space back in place of defragmenting. VirtIO and NVMe disks have no such mark."));
    m_ioThread =
        addCheck("diskiothread"_L1,
                 i18nc("@option:check", "A thread of its own"),
                 i18nc("@info:tooltip",
                       "For a busy disk in a virtual machine with several processors. Only for VirtIO; disks on one VirtIO SCSI controller share a thread."));
    connect(m_cache, &QComboBox::activated, this, &DiskOptionsEdit::changed);

    m_limitKind = new DropDown(this);
    m_limitKind->setObjectName("disklimit"_L1);
    m_limitKind->setToolTip(
        i18nc("@info:tooltip", "Keeps a busy disk from slowing down the rest of this computer, or shows how the guest does with a slow disk"));
    m_limitKind->addItem(i18nc("@item:inlistbox speed limit", "None"), NoLimit);
    m_limitKind->addItem(i18nc("@item:inlistbox speed limit", "Reading and writing together"), Together);
    m_limitKind->addItem(i18nc("@item:inlistbox speed limit", "Reading and writing apart"), Apart);
    form->addRow(i18nc("@label:listbox", "Speed limit:"), m_limitKind);
    m_together = addLimitRow(form, i18nc("@label:spinbox a speed limit", "Together:"), u"limit"_s);
    m_reading = addLimitRow(form, i18nc("@label:spinbox a speed limit", "Reading:"), u"limitread"_s);
    m_writing = addLimitRow(form, i18nc("@label:spinbox a speed limit", "Writing:"), u"limitwrite"_s);
    connect(m_limitKind, &QComboBox::activated, this, [this] {
        // What was typed for the one says nothing about the other.
        for (LimitRow *row : {&m_together, &m_reading, &m_writing}) {
            showLimit(*row, 0, 0);
        }
        followLimitKind();
        Q_EMIT changed();
    });
    followLimitKind();
}

DiskOptionsEdit::LimitRow DiskOptionsEdit::addLimitRow(QFormLayout *form, const QString &label, const QString &name)
{
    LimitRow row;
    row.box = new QWidget(this);
    auto *layout = new QHBoxLayout(row.box);
    layout->setContentsMargins(0, 0, 0, 0);
    row.speed = new QDoubleSpinBox(row.box);
    row.speed->setObjectName(name + u"speed"_s);
    row.speed->setRange(0, static_cast<double>(Limits::MaxDiskKiB) / KiBPerMiB);
    row.speed->setDecimals(2);
    row.speed->setSingleStep(10);
    row.speed->setSuffix(i18nc("@label:spinbox speed", " MiB/s"));
    row.speed->setSpecialValueText(i18nc("@label:spinbox speed of a disk", "Any speed"));
    row.speed->setAccessibleName(label);
    row.operations = new QSpinBox(row.box);
    row.operations->setObjectName(name + u"operations"_s);
    row.operations->setRange(0, static_cast<int>(Limits::MaxDiskOperations));
    row.operations->setSingleStep(100);
    row.operations->setSuffix(i18nc("@label:spinbox how often a disk is used", " per second"));
    row.operations->setSpecialValueText(i18nc("@label:spinbox operations of a disk", "Any number of operations"));
    row.operations->setToolTip(i18nc("@info:tooltip", "Operations in a second. A hard disk can do about 100, an SSD many thousands."));
    row.operations->setAccessibleName(label);
    layout->addWidget(row.speed);
    layout->addWidget(row.operations);
    layout->addStretch();
    form->addRow(label, row.box);
    connect(row.speed, &QDoubleSpinBox::valueChanged, this, &DiskOptionsEdit::changed);
    connect(row.operations, &QSpinBox::valueChanged, this, &DiskOptionsEdit::changed);
    return row;
}

void DiskOptionsEdit::showLimit(LimitRow &row, qint64 kib, qint64 operations)
{
    const QSignalBlocker speedBlocker(row.speed);
    const QSignalBlocker operationsBlocker(row.operations);
    row.shownKiB = kib;
    row.speed->setValue(static_cast<double>(kib) / KiBPerMiB);
    row.operations->setValue(static_cast<int>(operations));
}

qint64 DiskOptionsEdit::kibOf(const LimitRow &row)
{
    const double shown = QString::number(static_cast<double>(row.shownKiB) / KiBPerMiB, 'f', row.speed->decimals()).toDouble();
    return qFuzzyCompare(1.0 + shown, 1.0 + row.speed->value()) ? row.shownKiB : qRound64(row.speed->value() * KiBPerMiB);
}

void DiskOptionsEdit::followLimitKind()
{
    auto *form = qobject_cast<QFormLayout *>(layout());
    const int kind = m_limitKind->currentData().toInt();
    // The command line tool can also limit the one together and the other apart.
    form->setRowVisible(m_together.box, kind == Together || (kind == Apart && (m_together.shownKiB != 0 || m_together.operations->value() != 0)));
    form->setRowVisible(m_reading.box, kind == Apart);
    form->setRowVisible(m_writing.box, kind == Apart);
}

void DiskOptionsEdit::show(const DiskConfig &disk)
{
    const QSignalBlocker blocker(this);
    setTitle(disk.id);
    m_cache->setCurrentIndex(m_cache->findData(static_cast<int>(disk.cache)));
    m_discard->setChecked(disk.discard);
    m_ssd->setEnabled(Hardware::canBeSsd(disk.bus));
    m_ssd->setChecked(disk.ssd && Hardware::canBeSsd(disk.bus));
    m_ioThread->setEnabled(Hardware::canHaveIoThread(disk.bus));
    m_ioThread->setChecked(disk.ioThread);
    const DiskLimits &limits = disk.limits;
    const bool apart = limits.readKiB != 0 || limits.writeKiB != 0 || limits.readOperations != 0 || limits.writeOperations != 0;
    // The kind that was chosen stays while its fields are still empty.
    if (limits != DiskLimits{} || disk.id != m_disk) {
        m_limitKind->setCurrentIndex(m_limitKind->findData(limits == DiskLimits{} ? NoLimit : apart ? Apart : Together));
    }
    m_disk = disk.id;
    showLimit(m_together, limits.totalKiB, limits.totalOperations);
    showLimit(m_reading, limits.readKiB, limits.readOperations);
    showLimit(m_writing, limits.writeKiB, limits.writeOperations);
    followLimitKind();
}

void DiskOptionsEdit::apply(DiskConfig &disk) const
{
    disk.cache = static_cast<DiskCache>(m_cache->currentData().toInt());
    disk.discard = m_discard->isChecked();
    if (m_ssd->isEnabled()) {
        disk.ssd = m_ssd->isChecked();
    }
    disk.ioThread = m_ioThread->isChecked();
    disk.limits = DiskLimits{
        .totalKiB = kibOf(m_together),
        .readKiB = kibOf(m_reading),
        .writeKiB = kibOf(m_writing),
        .totalOperations = m_together.operations->value(),
        .readOperations = m_reading.operations->value(),
        .writeOperations = m_writing.operations->value(),
    };
}

} // namespace PlasmaVm
