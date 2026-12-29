// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "linuxinstalledit.h"

#include "dropdown.h"
#include "formgroups.h"
#include "keyboard/keyboardlayouts.h"
#include "messages.h"
#include "unattended/cloudinit.h"
#include "unattended/passwordhash.h"
#include "wrappedlabel.h"

#include <KLineEdit>
#include <KLocalizedString>
#include <KMessageWidget>
#include <KPasswordLineEdit>

#include <QCheckBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

LinuxInstallEdit::LinuxInstallEdit(QWidget *parent)
    : QWidget(parent)
    , m_on(new QCheckBox(i18nc("@option:check", "The system installs itself, without questions"), this))
    , m_details(new QWidget(this))
    , m_desktop(new DropDown(m_details))
    , m_computer(new QLineEdit(m_details))
    , m_user(new QLineEdit(m_details))
    , m_password(new KPasswordLineEdit(m_details))
    , m_again(new KPasswordLineEdit(m_details))
    , m_language(new DropDown(m_details))
    , m_keyboard(new DropDown(m_details))
    , m_timeZone(new DropDown(m_details))
    , m_problem(new KMessageWidget(this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_on->setObjectName("linuxinstall"_L1);
    layout->addWidget(m_on);
    layout->addWidget(m_details);
    m_problem->setObjectName("linuxproblem"_L1);
    m_problem->setMessageType(KMessageWidget::Warning);
    m_problem->setCloseButtonVisible(false);
    m_problem->setWordWrap(true);
    m_problem->hide();
    layout->addWidget(m_problem);

    auto *form = new QFormLayout(m_details);
    form->setContentsMargins(0, 0, 0, 0);
    FormGroups::add(form, u"system-software-install"_s, i18nc("@title:group", "System"));
    m_desktop->setObjectName("linuxdesktop"_L1);
    m_desktop->addItem(i18nc("@item:inlistbox a desktop environment", "KDE Plasma"), static_cast<int>(LinuxAnswers::Desktop::Plasma));
    m_desktop->addItem(i18nc("@item:inlistbox a desktop environment", "GNOME"), static_cast<int>(LinuxAnswers::Desktop::Gnome));
    m_desktop->addItem(i18nc("@item:inlistbox no desktop environment", "None, as for a server"), static_cast<int>(LinuxAnswers::Desktop::None));
    form->addRow(i18nc("@label:listbox", "Desktop:"), m_desktop);
    m_computer->setObjectName("linuxcomputer"_L1);
    m_computer->setMaxLength(253);
    form->addRow(i18nc("@label:textbox", "Name of the computer:"), m_computer);
    FormGroups::add(form, u"user-identity"_s, i18nc("@title:group", "Account"));
    m_user->setObjectName("linuxuser"_L1);
    m_user->setMaxLength(32);
    form->addRow(i18nc("@label:textbox", "Name:"), m_user);
    m_password->setObjectName("linuxpassword"_L1);
    form->addRow(i18nc("@label:textbox", "Password:"), m_password);
    m_again->setObjectName("linuxpasswordagain"_L1);
    form->addRow(i18nc("@label:textbox the password once more", "Again:"), m_again);
    for (KPasswordLineEdit *edit : {m_password, m_again}) {
        edit->lineEdit()->setMaxLength(static_cast<int>(PasswordHash::MaxPasswordLength));
        connect(edit, &KPasswordLineEdit::passwordChanged, this, &LinuxInstallEdit::follow);
    }
    auto *note =
        new WrappedLabel(i18n("The account can manage the computer. Only the hash of its password is written down. The packages come from the Internet, so the "
                              "virtual machine needs a network."),
                         m_details);
    note->setObjectName("linuxnote"_L1);
    // Below the fields, so that it is as wide as they are.
    form->addRow(QString(), note);
    FormGroups::add(form, u"preferences-desktop-locale"_s, i18nc("@title:group", "Region"));
    m_language->setObjectName("linuxlanguage"_L1);
    for (const LinuxInstall::Language &language : LinuxInstall::languages()) {
        m_language->addItem(language.name, language.id);
    }
    form->addRow(i18nc("@label:listbox", "Language:"), m_language);
    m_keyboard->setObjectName("linuxkeyboard"_L1);
    const LinuxAnswers proposal = LinuxInstall::proposal({}, {});
    const QList<KeyboardLayout> keyboards = KeyboardLayouts::all();
    for (const KeyboardLayout &keyboard : keyboards) {
        m_keyboard->addItem(keyboard.name, keyboard.id);
    }
    if (m_keyboard->findData(proposal.keyboard) < 0) {
        m_keyboard->addItem(proposal.keyboard, proposal.keyboard);
    }
    form->addRow(i18nc("@label:listbox", "Keyboard:"), m_keyboard);
    m_timeZone->setObjectName("linuxtimezone"_L1);
    const QList<QByteArray> zones = LinuxInstall::timeZones();
    for (const QByteArray &zone : zones) {
        m_timeZone->addItem(QString::fromLatin1(zone).replace(u'_', u' '), QString::fromLatin1(zone));
    }
    form->addRow(i18nc("@label:listbox", "Time zone:"), m_timeZone);
    m_language->setCurrentIndex(m_language->findData(proposal.language));
    m_keyboard->setCurrentIndex(m_keyboard->findData(proposal.keyboard));
    m_timeZone->setCurrentIndex(m_timeZone->findData(proposal.timeZone));
    DropDown::alignWidths({m_desktop, m_language, m_keyboard, m_timeZone});

    connect(m_on, &QCheckBox::toggled, this, &LinuxInstallEdit::follow);
    for (QComboBox *list : {m_desktop, m_language, m_keyboard, m_timeZone}) {
        connect(list, &QComboBox::currentIndexChanged, this, &LinuxInstallEdit::follow);
    }
    connect(m_computer, &QLineEdit::textEdited, this, [this] {
        m_computerEdited = true;
    });
    for (QLineEdit *edit : {m_computer, m_user}) {
        connect(edit, &QLineEdit::textChanged, this, &LinuxInstallEdit::follow);
    }
    follow();
}

void LinuxInstallEdit::setMedium(const std::optional<LinuxMedium> &medium)
{
    m_medium = medium;
    m_on->setText(medium ? i18nc("@option:check %1 is a system, such as Debian 13", "%1 installs itself, without questions", medium->name)
                         : i18nc("@option:check", "The system installs itself, without questions"));
    follow();
}

bool LinuxInstallEdit::hasMedium() const
{
    return m_medium.has_value();
}

void LinuxInstallEdit::setVmName(const QString &name)
{
    if (!m_computerEdited) {
        m_computer->setText(name.isEmpty() ? QString() : CloudInit::hostNameFor(name));
    }
}

bool LinuxInstallEdit::isOn() const
{
    return m_medium && m_on->isChecked();
}

LinuxAnswers LinuxInstallEdit::fields() const
{
    LinuxAnswers answers;
    answers.medium = m_medium.value_or(LinuxMedium{});
    answers.hostName = m_computer->text().trimmed();
    answers.userName = m_user->text().trimmed();
    if (!m_password->password().isEmpty()) {
        answers.passwordHash = u"$6$abcdefgh$"_s + QString(86, u'a');
    }
    answers.language = m_language->currentData().toString();
    answers.keyboard = m_keyboard->currentData().toString();
    answers.timeZone = m_timeZone->currentData().toString();
    answers.desktop = static_cast<LinuxAnswers::Desktop>(m_desktop->currentData().toInt());
    return answers;
}

bool LinuxInstallEdit::isComplete() const
{
    return !isOn() || (m_password->password() == m_again->password() && fields().check().has_value());
}

Result<LinuxAnswers> LinuxInstallEdit::answers() const
{
    LinuxAnswers answers = fields();
    const Result<QString> hash = PasswordHash::make(m_password->password());
    if (!hash) {
        return fail(hash.error());
    }
    answers.passwordHash = *hash;
    return answers;
}

void LinuxInstallEdit::follow()
{
    m_details->setVisible(m_on->isChecked());
    QString problem;
    // What is not filled in yet is no mistake.
    if (const LinuxAnswers given = fields(); m_on->isChecked() && !given.userName.isEmpty() && !given.passwordHash.isEmpty()) {
        if (const Status valid = given.check(); !valid) {
            problem = valid.error().message;
        } else if (!m_password->password().startsWith(m_again->password())) {
            problem = i18n("The two passwords are not the same.");
        }
    }
    m_problem->setText(Messages::asRichText(problem));
    m_problem->setVisible(!problem.isEmpty());
    Q_EMIT changed();
}

} // namespace PlasmaVm
