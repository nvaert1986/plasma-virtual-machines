// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "processorfields.h"

#include "sizeedit.h"

#include <KLocalizedString>

#include <QCheckBox>
#include <QFormLayout>
#include <QLabel>
#include <QLocale>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QThread>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

ProcessorFields::ProcessorFields(QFormLayout *form, Detail detail, QObject *parent)
    : QObject(parent)
{
    m_sockets = addNumber(form,
                          i18nc("@label:spinbox", "Processor sockets:"),
                          u"sockets"_s,
                          Limits::MaxSockets,
                          i18nc("@info:tooltip",
                                "One is right for almost everything. Microsoft Windows for desktops uses at most two, the Home edition one, and leaves the "
                                "rest unused. Some software is licensed for each socket."));
    m_cores = addNumber(form,
                        i18nc("@label:spinbox", "Cores per socket:"),
                        u"cores"_s,
                        Limits::MaxCpus,
                        i18nc("@info:tooltip", "More processors in total than this computer has make the guest slower, not faster."));
    if (detail == Detail::Everything) {
        m_threads = addNumber(form,
                              i18nc("@label:spinbox", "Threads per core:"),
                              u"threads"_s,
                              Limits::MaxThreads,
                              i18nc("@info:tooltip", "Two makes the guest see hyper-threading. It adds processors, but no speed of its own."));
    }
    m_total = new QLabel(form->parentWidget());
    m_total->setObjectName("cpus"_L1);
    m_total->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(i18nc("@label", "Processors in total:"), m_total);
    if (detail == Detail::Everything) {
        m_numa = new QCheckBox(i18nc("@option:check", "NUMA: each socket has memory of its own"), form->parentWidget());
        m_numa->setObjectName("numa"_L1);
        m_numa->setToolTip(i18nc("@info:tooltip",
                                 "The guest sees a node for each socket, with an equal share of the memory. For large servers, and for trying out software "
                                 "that handles NUMA. It does not make a virtual machine on this computer faster."));
        form->addRow(QString(), m_numa);
        connect(m_numa, &QCheckBox::toggled, this, &ProcessorFields::update);
        m_changing = new QCheckBox(i18nc("@option:check", "Change processors while the virtual machine runs"), form->parentWidget());
        m_changing->setObjectName("changing"_L1);
        m_changing->setToolTip(i18nc("@info:tooltip",
                                     "The guest gets the number below, and you can change it while it runs, up to the total above. Linux and Microsoft Windows "
                                     "Server handle this. Microsoft Windows for desktops only notices more, not fewer."));
        form->addRow(QString(), m_changing);
        m_inUse = addNumber(form,
                            i18nc("@label:spinbox", "Processors in use:"),
                            u"inuse"_s,
                            Limits::MaxCpus,
                            i18nc("@info:tooltip", "Whole cores: with two threads per core, an even number."));
        m_inUse->setEnabled(false);
        connect(m_changing, &QCheckBox::toggled, this, [this](bool on) {
            m_inUse->setEnabled(on);
            update();
        });
    }
    update();
}

QSpinBox *ProcessorFields::addNumber(QFormLayout *form, const QString &label, const QString &name, int maximum, const QString &hint)
{
    auto *field = new QSpinBox(form->parentWidget());
    field->setObjectName(name);
    field->setRange(1, maximum);
    field->setToolTip(hint);
    SizeEdit::alignNumber(field);
    form->addRow(label, field);
    connect(field, &QSpinBox::valueChanged, this, &ProcessorFields::update);
    return field;
}

void ProcessorFields::show(const CpuConfig &cpu)
{
    {
        const QSignalBlocker sockets(m_sockets);
        const QSignalBlocker cores(m_cores);
        const QSignalBlocker threads(m_threads);
        const QSignalBlocker numa(m_numa);
        m_sockets->setValue(cpu.sockets);
        m_cores->setValue(cpu.cores);
        if (m_threads != nullptr) {
            m_threads->setValue(cpu.threads);
            m_numa->setChecked(cpu.numa);
            const QSignalBlocker changing(m_changing);
            const QSignalBlocker inUse(m_inUse);
            m_changing->setChecked(cpu.inUse != 0);
            m_inUse->setEnabled(cpu.inUse != 0);
            m_inUse->setMaximum(std::min(cpu.total(), Limits::MaxCpus));
            m_inUse->setSingleStep(cpu.threads);
            m_inUse->setValue(cpu.atStart());
        }
    }
    update();
}

void ProcessorFields::apply(CpuConfig &cpu) const
{
    cpu.sockets = m_sockets->value();
    cpu.cores = m_cores->value();
    if (m_threads != nullptr) {
        cpu.threads = m_threads->value();
        cpu.numa = m_numa->isChecked();
        cpu.inUse = m_changing != nullptr && m_changing->isChecked() ? m_inUse->value() : 0;
    }
}

void ProcessorFields::update()
{
    CpuConfig now;
    apply(now);
    const int available = QThread::idealThreadCount();
    const QString total = QLocale().toString(now.total());
    if (now.total() > Limits::MaxCpus) {
        m_total->setText(i18nc("the number of processors", "%1, more than the %2 that are possible", total, Limits::MaxCpus));
    } else if (now.total() > available) {
        m_total->setText(i18nc("the number of processors", "%1, more than the %2 of this computer", total, available));
    } else {
        m_total->setText(total);
    }
    if (m_inUse != nullptr) {
        const QSignalBlocker blocker(m_inUse);
        m_inUse->setMaximum(std::min(now.total(), Limits::MaxCpus));
        m_inUse->setSingleStep(now.threads);
        if (!m_changing->isChecked()) {
            m_inUse->setValue(m_inUse->maximum());
        }
        apply(now);
    }
    // Enter in a number field reports the same value once more.
    if (now != m_last) {
        m_last = std::move(now);
        Q_EMIT changed();
    }
}

} // namespace PlasmaVm
