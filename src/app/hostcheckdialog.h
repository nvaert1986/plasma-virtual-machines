// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "host/hostcheck.h"

#include <QDialog>

class QPushButton;
class QScrollArea;

namespace PlasmaVm
{

/// What this computer has and lacks for running virtual machines (POL-1).
class HostCheckDialog : public QDialog
{
    Q_OBJECT

public:
    explicit HostCheckDialog(QWidget *parent = nullptr);

    void showResults(const QList<CheckResult> &results);
    /// Runs all checks and shows them.
    void check();

Q_SIGNALS:
    /// All checks were done again.
    void checked(const QList<PlasmaVm::CheckResult> &results);

private:
    QScrollArea *m_area;
    QPushButton *m_again;
};

} // namespace PlasmaVm
