// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "grouporderdialog.h"

#include "wrappedlabel.h"

#include <KLocalizedString>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

enum Wait {
    Nothing,
    Time,
    Agent
};

constexpr int UsualWaitSec = 30;

} // namespace

GroupOrderDialog::GroupOrderDialog(const QString &group, const QList<KnownVm> &members, const Groups &groups, QWidget *parent)
    : QDialog(parent)
    , m_group(group)
    , m_table(new QTableWidget(this))
    , m_up(new QPushButton(QIcon::fromTheme(u"go-up"_s), i18nc("@action:button", "Up"), this))
    , m_down(new QPushButton(QIcon::fromTheme(u"go-down"_s), i18nc("@action:button", "Down"), this))
{
    setObjectName("grouporder"_L1);
    setWindowTitle(i18nc("@title:window %1 is a group", "Order of %1", group));
    for (const KnownVm &vm : members) {
        const VmConfig &config = vm.validConfig();
        if (!config.isTemplate) {
            m_rows.append(Row{config.uuid, config.name, config.agents.qemu, groups.stepOf(config.uuid)});
        }
    }

    auto *layout = new QVBoxLayout(this);
    auto *note = new WrappedLabel(i18n("The group starts from top to bottom and shuts down from bottom to top. When one fails, the rest is left alone."), this);
    layout->addWidget(note);

    auto *middle = new QHBoxLayout;
    layout->addLayout(middle, 1);
    m_table->setObjectName("order"_L1);
    m_table->setAccessibleName(i18nc("@label", "Order of starting"));
    m_table->setColumnCount(3);
    m_table->setHorizontalHeaderLabels(
        {i18nc("@title:column", "Virtual machine"), i18nc("@title:column", "Before the next one"), i18nc("@title:column", "Time")});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setMinimumSize(fontMetrics().averageCharWidth() * 80, fontMetrics().height() * 14);
    middle->addWidget(m_table, 1);
    auto *side = new QVBoxLayout;
    middle->addLayout(side);
    m_up->setObjectName("up"_L1);
    m_down->setObjectName("down"_L1);
    side->addWidget(m_up);
    side->addWidget(m_down);
    side->addStretch();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QPushButton *forget = buttons->addButton(i18nc("@action:button", "No Order"), QDialogButtonBox::ResetRole);
    forget->setObjectName("noorder"_L1);
    forget->setToolTip(i18nc("@info:tooltip", "All of them start and shut down together"));
    layout->addWidget(buttons);

    connect(m_up, &QPushButton::clicked, this, [this] {
        move(-1);
    });
    connect(m_down, &QPushButton::clicked, this, [this] {
        move(1);
    });
    connect(m_table, &QTableWidget::currentCellChanged, this, &GroupOrderDialog::updateButtons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(forget, &QPushButton::clicked, this, [this] {
        m_forget = true;
        accept();
    });
    fill(0);
}

void GroupOrderDialog::fill(int selected)
{
    m_table->setRowCount(0);
    m_table->setRowCount(static_cast<int>(m_rows.size()));
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const Row &vm = m_rows.at(row);
        m_table->setItem(row, 0, new QTableWidgetItem(vm.name));
        auto *wait = new QComboBox(m_table);
        wait->setObjectName(u"wait%1"_s.arg(row));
        wait->setAccessibleName(i18nc("@label:listbox %1 is a virtual machine", "Wait after %1", vm.name));
        wait->addItem(i18nc("@item:inlistbox", "Do not wait"));
        wait->addItem(i18nc("@item:inlistbox", "Wait a time"));
        // Only for one that has the channel, or that has it chosen already.
        if (vm.hasAgent || vm.step.waitForAgent) {
            wait->addItem(i18nc("@item:inlistbox", "Wait until its guest agent answers"));
        }
        wait->setCurrentIndex(vm.step.waitForAgent ? Agent : vm.step.waitSec > 0 ? Time : Nothing);
        auto *time = new QSpinBox(m_table);
        time->setObjectName(u"time%1"_s.arg(row));
        time->setAccessibleName(i18nc("@label:spinbox %1 is a virtual machine", "Seconds to wait after %1", vm.name));
        time->setRange(1, GroupStep::MaxWaitSec);
        time->setSuffix(i18nc("unit after a number", " s"));
        time->setValue(vm.step.waitSec > 0 ? vm.step.waitSec : UsualWaitSec);
        time->setEnabled(wait->currentIndex() == Time);
        const auto take = [this, row, wait, time] {
            time->setEnabled(wait->currentIndex() == Time);
            m_rows[row].step.waitSec = wait->currentIndex() == Time ? time->value() : 0;
            m_rows[row].step.waitForAgent = wait->currentIndex() == Agent;
        };
        connect(wait, &QComboBox::currentIndexChanged, this, take);
        connect(time, &QSpinBox::valueChanged, this, take);
        m_table->setCellWidget(row, 1, wait);
        m_table->setCellWidget(row, 2, time);
    }
    m_table->resizeRowsToContents();
    m_table->setCurrentCell(selected, 0);
    updateButtons();
}

void GroupOrderDialog::move(int by)
{
    const int from = m_table->currentRow();
    const int to = from + by;
    if (from < 0 || to < 0 || to >= m_rows.size()) {
        return;
    }
    m_rows.swapItemsAt(from, to);
    fill(to);
}

void GroupOrderDialog::updateButtons()
{
    const int row = m_table->currentRow();
    m_up->setEnabled(row > 0);
    m_down->setEnabled(row >= 0 && row + 1 < m_rows.size());
}

Status GroupOrderDialog::apply(Groups &groups) const
{
    int position = 0;
    for (const Row &row : m_rows) {
        // It can have left the group in the meantime.
        if (groups.groupOf(row.vm) != m_group) {
            continue;
        }
        GroupStep step = m_forget ? GroupStep() : row.step;
        step.position = m_forget ? 0 : ++position;
        if (const Status set = groups.setStep(row.vm, step); !set) {
            return set;
        }
    }
    return {};
}

} // namespace PlasmaVm
