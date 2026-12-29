// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "profile/appliances.h"

#include <QDialog>

class KMessageWidget;
class KUrlRequester;
class QPushButton;

namespace PlasmaVm
{

/// The configuration and the licence that a FortiGate-VM reads at its first start (APL-2).
class FortiGateStartDialog : public QDialog
{
    Q_OBJECT

public:
    /// @p pending: a disc is in the VM already, which this one replaces.
    FortiGateStartDialog(const QString &vmName, bool pending, QWidget *parent = nullptr);

    [[nodiscard]] FortiGateStart data() const;

Q_SIGNALS:
    /// The user wants the disc that is there out of the VM.
    void takeOutRequested();

private:
    void read();

    KUrlRequester *m_config;
    KUrlRequester *m_licence;
    KMessageWidget *m_problem;
    QPushButton *m_ok = nullptr;
    FortiGateStart m_data;
};

} // namespace PlasmaVm
