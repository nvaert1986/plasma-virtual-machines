// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "unattended/answerfile.h"
#include "unattended/windowsmedia.h"

#include <QList>
#include <QWidget>

#include <optional>

class KMessageWidget;
class KPasswordLineEdit;
class KUrlRequester;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLineEdit;
class QPushButton;

namespace PlasmaVm
{

/// What Microsoft Windows needs to know to install itself, with a proposal for everything but the account (UNA-1, UNA-3).
class UnattendedEdit : public QWidget
{
    Q_OBJECT

public:
    explicit UnattendedEdit(QWidget *parent = nullptr);

    /// The editions in the ISO file. Those that cannot be installed this way are left out.
    void setEditions(const QList<WindowsEdition> &editions);
    [[nodiscard]] bool hasEditions() const;
    /// The name of the VM, from which the name of the computer is made until the user gives another.
    void setVmName(const QString &name);

    /// Nothing when the user installs by hand.
    [[nodiscard]] std::optional<WindowsAnswers> answers() const;
    /// Whether the user can go on: by hand, or with answers that Windows accepts.
    [[nodiscard]] bool isComplete() const;

Q_SIGNALS:
    void changed();
    /// The user wants to see the answers as a file, without the password (UNA-13).
    void saveRequested();

private:
    void follow();
    void readScript();

    QCheckBox *m_on;
    QWidget *m_details;
    QComboBox *m_edition;
    QLineEdit *m_computer;
    QLineEdit *m_user;
    KPasswordLineEdit *m_password;
    KPasswordLineEdit *m_again;
    QComboBox *m_keyboard;
    QComboBox *m_region;
    QComboBox *m_timeZone;
    QLineEdit *m_key;
    KUrlRequester *m_script;
    QPushButton *m_save;
    KMessageWidget *m_problem;

    QList<WindowsEdition> m_editions;
    QString m_vmName;
    QByteArray m_scriptText;
    QString m_scriptProblem;
    bool m_computerEdited = false;
};

} // namespace PlasmaVm
