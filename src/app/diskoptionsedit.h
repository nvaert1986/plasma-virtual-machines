// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"

#include <QGroupBox>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QSpinBox;

namespace PlasmaVm
{

/// How the file of one disk is used, and what the guest is told about it (STO-8, STO-9).
class DiskOptionsEdit : public QGroupBox
{
    Q_OBJECT

public:
    explicit DiskOptionsEdit(QWidget *parent = nullptr);

    void show(const DiskConfig &disk);
    void apply(DiskConfig &disk) const;

Q_SIGNALS:
    /// The user changed something.
    void changed();

private:
    QComboBox *m_cache;
    QCheckBox *m_discard;
    QCheckBox *m_ssd;
    QCheckBox *m_ioThread;

    /// The fields for one direction, or for both together.
    struct LimitRow {
        QWidget *box = nullptr;
        QDoubleSpinBox *speed = nullptr;
        QSpinBox *operations = nullptr;
        /// What was shown last, so that a value with more digits than the field has does not change by itself.
        qint64 shownKiB = 0;
    };
    LimitRow addLimitRow(QFormLayout *form, const QString &label, const QString &name);
    static void showLimit(LimitRow &row, qint64 kib, qint64 operations);
    [[nodiscard]] static qint64 kibOf(const LimitRow &row);
    void followLimitKind();

    /// The one that is shown.
    QString m_disk;
    QComboBox *m_limitKind;
    LimitRow m_together;
    LimitRow m_reading;
    LimitRow m_writing;
};

} // namespace PlasmaVm
