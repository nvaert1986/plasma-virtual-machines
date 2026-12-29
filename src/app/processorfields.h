// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"

#include <QObject>

class QCheckBox;
class QFormLayout;
class QLabel;
class QSpinBox;

namespace PlasmaVm
{

/// The rows for processors in a form: sockets, cores, and the total (HW-9). The settings also have
/// threads, NUMA, and the number in use when that can change (PLUG-7); the wizard leaves those out.
class ProcessorFields : public QObject
{
    Q_OBJECT

public:
    enum class Detail { SocketsAndCores, Everything };

    ProcessorFields(QFormLayout *form, Detail detail, QObject *parent);

    void show(const CpuConfig &cpu);
    /// Puts what was chosen into @p cpu, and leaves its model alone.
    void apply(CpuConfig &cpu) const;

Q_SIGNALS:
    /// Not sent when an edit leaves everything as it was.
    void changed();

private:
    QSpinBox *addNumber(QFormLayout *form, const QString &label, const QString &name, int maximum, const QString &hint);
    void update();

    QSpinBox *m_sockets = nullptr;
    QSpinBox *m_cores = nullptr;
    QSpinBox *m_threads = nullptr;
    QLabel *m_total = nullptr;
    QCheckBox *m_numa = nullptr;
    QCheckBox *m_changing = nullptr;
    QSpinBox *m_inUse = nullptr;
    CpuConfig m_last;
};

} // namespace PlasmaVm
