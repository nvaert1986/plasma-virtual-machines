// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "unattended/cloudinit.h"
#include "util/result.h"

#include <QDialog>
#include <QWidget>

class KMessageWidget;
class KPasswordLineEdit;
class KUrlRequester;
class QCheckBox;
class QLineEdit;
class QPushButton;

namespace PlasmaVm
{

/// What a guest with cloud-init does at its first start (CIN-1 to CIN-3).
class FirstStartEdit : public QWidget
{
    Q_OBJECT

public:
    /// With @p optional there is a checkbox before the fields, which is off.
    explicit FirstStartEdit(bool optional, QWidget *parent = nullptr);

    /// The name of the VM, from which the name of the computer is made until the user gives another.
    void setVmName(const QString &name);

    [[nodiscard]] bool isOn() const;
    /// Whether the user can go on.
    [[nodiscard]] bool isComplete() const;
    /// With the hash of the password, which takes a moment to make.
    [[nodiscard]] Result<FirstStartData> data() const;

Q_SIGNALS:
    void changed();

private:
    void follow();
    void readFiles();
    /// Without the password: with something in its place when there is one.
    [[nodiscard]] FirstStartData fields() const;

    QCheckBox *m_on = nullptr;
    QWidget *m_details;
    QLineEdit *m_computer;
    QLineEdit *m_user;
    KPasswordLineEdit *m_password;
    KPasswordLineEdit *m_again;
    KUrlRequester *m_key;
    QLineEdit *m_address;
    QLineEdit *m_gateway;
    QLineEdit *m_dns;
    KUrlRequester *m_config;
    KMessageWidget *m_problem;

    QStringList m_keys;
    QByteArray m_own;
    QString m_keyProblem;
    QString m_ownProblem;
    bool m_computerEdited = false;
};

/// The same for a VM that is there already.
class FirstStartDialog : public QDialog
{
    Q_OBJECT

public:
    /// @p pending: a disc is in the VM already, which this one replaces.
    FirstStartDialog(const QString &vmName, bool pending, QWidget *parent = nullptr);

    [[nodiscard]] Result<FirstStartData> data() const;

Q_SIGNALS:
    /// The user wants the disc that is there out of the VM.
    void takeOutRequested();

private:
    FirstStartEdit *m_edit;
};

} // namespace PlasmaVm
