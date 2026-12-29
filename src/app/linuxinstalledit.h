// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "unattended/linuxanswers.h"
#include "util/result.h"

#include <QWidget>

#include <optional>

class KMessageWidget;
class KPasswordLineEdit;
class QCheckBox;
class QComboBox;
class QLineEdit;

namespace PlasmaVm
{

/// What Debian and Fedora need to know to install themselves, with a proposal for everything but the account (UNL-1).
class LinuxInstallEdit : public QWidget
{
    Q_OBJECT

public:
    explicit LinuxInstallEdit(QWidget *parent = nullptr);

    /// What is on the ISO file. Nothing when it cannot install itself.
    void setMedium(const std::optional<LinuxMedium> &medium);
    [[nodiscard]] bool hasMedium() const;
    /// The name of the VM, from which the name of the computer is made until the user gives another.
    void setVmName(const QString &name);

    /// False when the user installs by hand.
    [[nodiscard]] bool isOn() const;
    /// Whether the user can go on.
    [[nodiscard]] bool isComplete() const;
    /// Without the password: with something in its place.
    [[nodiscard]] LinuxAnswers fields() const;
    /// With the hash of the password, which takes a moment to make.
    [[nodiscard]] Result<LinuxAnswers> answers() const;

Q_SIGNALS:
    void changed();

private:
    void follow();

    QCheckBox *m_on;
    QWidget *m_details;
    QComboBox *m_desktop;
    QLineEdit *m_computer;
    QLineEdit *m_user;
    KPasswordLineEdit *m_password;
    KPasswordLineEdit *m_again;
    QComboBox *m_language;
    QComboBox *m_keyboard;
    QComboBox *m_timeZone;
    KMessageWidget *m_problem;

    std::optional<LinuxMedium> m_medium;
    bool m_computerEdited = false;
};

} // namespace PlasmaVm
