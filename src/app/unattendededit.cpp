// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattendededit.h"

#include "dropdown.h"
#include "formgroups.h"
#include "messages.h"
#include "util/fileio.h"

#include <KLineEdit>
#include <KLocalizedString>
#include <KMessageWidget>
#include <KPasswordLineEdit>
#include <KUrlRequester>

#include <QCheckBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int MaxPasswordCharacters = 127;
constexpr qint64 MaxScriptBytes = 1024LL * 1024;

void fill(QComboBox *list, const QList<WindowsRegional::Choice> &choices, const QString &chosen)
{
    for (const WindowsRegional::Choice &choice : choices) {
        list->addItem(choice.name, choice.id);
    }
    list->setCurrentIndex(list->findData(chosen));
}

} // namespace

UnattendedEdit::UnattendedEdit(QWidget *parent)
    : QWidget(parent)
    , m_on(new QCheckBox(i18nc("@option:check", "Microsoft Windows installs itself, without questions"), this))
    , m_details(new QWidget(this))
    , m_edition(new DropDown(m_details))
    , m_computer(new QLineEdit(m_details))
    , m_user(new QLineEdit(m_details))
    , m_password(new KPasswordLineEdit(m_details))
    , m_again(new KPasswordLineEdit(m_details))
    , m_keyboard(new DropDown(m_details))
    , m_region(new DropDown(m_details))
    , m_timeZone(new DropDown(m_details))
    , m_key(new QLineEdit(m_details))
    , m_script(new KUrlRequester(m_details))
    , m_save(new QPushButton(QIcon::fromTheme(u"document-save-as"_s), i18nc("@action:button", "Save the Answers Without the Password…"), m_details))
    , m_problem(new KMessageWidget(this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_on->setObjectName("unattended"_L1);
    layout->addWidget(m_on);
    layout->addWidget(m_details);
    m_problem->setObjectName("unattendedproblem"_L1);
    m_problem->setCloseButtonVisible(false);
    m_problem->setWordWrap(true);
    m_problem->hide();
    layout->addWidget(m_problem);

    auto *form = new QFormLayout(m_details);
    form->setContentsMargins(0, 0, 0, 0);
    FormGroups::add(form, u"system-software-install"_s, i18nc("@title:group", "Microsoft Windows"));
    m_edition->setObjectName("edition"_L1);
    form->addRow(i18nc("@label:listbox", "Edition:"), m_edition);
    m_key->setObjectName("productkey"_L1);
    m_key->setPlaceholderText(i18nc("@info:placeholder", "None: Microsoft Windows is not activated"));
    form->addRow(i18nc("@label:textbox", "Product key:"), m_key);
    m_computer->setObjectName("computername"_L1);
    m_computer->setMaxLength(15);
    form->addRow(i18nc("@label:textbox", "Name of the computer:"), m_computer);
    FormGroups::add(form, u"user-identity"_s, i18nc("@title:group", "Account"));
    m_user->setObjectName("username"_L1);
    m_user->setMaxLength(20);
    form->addRow(i18nc("@label:textbox", "Name:"), m_user);
    m_password->setObjectName("accountpassword"_L1);
    m_password->lineEdit()->setMaxLength(MaxPasswordCharacters);
    form->addRow(i18nc("@label:textbox", "Password:"), m_password);
    m_again->setObjectName("accountpasswordagain"_L1);
    m_again->lineEdit()->setMaxLength(MaxPasswordCharacters);
    form->addRow(i18nc("@label:textbox the password once more", "Again:"), m_again);
    auto *note = new QLabel(i18n("The account can manage the computer. Its password is in a file in the folder of the virtual machine that only you can read, until the "
                                       "installation is ready."),
                                  m_details);
    note->setObjectName("accountnote"_L1);
    note->setWordWrap(true);
    // Below the fields, so that it is as wide as they are.
    form->addRow(QString(), note);
    FormGroups::add(form, u"preferences-desktop-locale"_s, i18nc("@title:group", "Region"));
    m_keyboard->setObjectName("keyboard"_L1);
    form->addRow(i18nc("@label:listbox", "Keyboard:"), m_keyboard);
    m_region->setObjectName("region"_L1);
    form->addRow(i18nc("@label:listbox", "Dates and numbers:"), m_region);
    m_timeZone->setObjectName("timezone"_L1);
    form->addRow(i18nc("@label:listbox", "Time zone:"), m_timeZone);
    FormGroups::add(form, u"application-x-shellscript"_s, i18nc("@title:group", "More"));
    m_script->setObjectName("ownscript"_L1);
    m_script->setMode(KFile::File | KFile::ExistingOnly | KFile::LocalOnly);
    m_script->setNameFilters({i18nc("@item:inlistbox file filter", "PowerShell scripts") + u" (*.ps1 *.PS1)"_s, i18nc("@item:inlistbox file filter", "All files") + u" (*)"_s});
    m_script->setPlaceholderText(i18nc("@info:placeholder", "None"));
    m_script->lineEdit()->setAccessibleName(i18nc("@label:chooser", "Own script"));
    m_script->setToolTip(i18nc("@info:tooltip", "A PowerShell script that runs once, at the end of the installation"));
    form->addRow(i18nc("@label:chooser", "Own script:"), m_script);
    m_save->setObjectName("saveanswers"_L1);
    auto *saveRow = new QHBoxLayout;
    saveRow->addWidget(m_save);
    saveRow->addStretch();
    form->addRow(QString(), saveRow);

    const WindowsAnswers proposal = AnswerFile::proposal({}, {});
    fill(m_keyboard, WindowsRegional::keyboards(), proposal.keyboard);
    fill(m_region, WindowsRegional::regions(), proposal.region);
    fill(m_timeZone, WindowsRegional::timeZones(), proposal.timeZone);
    DropDown::alignWidths({m_edition, m_keyboard, m_region, m_timeZone});

    connect(m_on, &QCheckBox::toggled, this, &UnattendedEdit::follow);
    for (QComboBox *list : {m_edition, m_keyboard, m_region, m_timeZone}) {
        connect(list, &QComboBox::currentIndexChanged, this, &UnattendedEdit::follow);
    }
    for (QLineEdit *edit : {m_user, m_key}) {
        connect(edit, &QLineEdit::textChanged, this, &UnattendedEdit::follow);
    }
    connect(m_computer, &QLineEdit::textEdited, this, [this] {
        m_computerEdited = true;
        follow();
    });
    for (KPasswordLineEdit *edit : {m_password, m_again}) {
        connect(edit, &KPasswordLineEdit::passwordChanged, this, &UnattendedEdit::follow);
    }
    connect(m_script, &KUrlRequester::textChanged, this, [this] {
        readScript();
        follow();
    });
    connect(m_save, &QPushButton::clicked, this, &UnattendedEdit::saveRequested);
    follow();
}

void UnattendedEdit::setEditions(const QList<WindowsEdition> &editions)
{
    QList<WindowsEdition> usable;
    for (const WindowsEdition &edition : editions) {
        if (edition.isSupported() && !edition.language.isEmpty()) {
            usable.append(edition);
        }
    }
    if (usable == m_editions) {
        return;
    }
    m_editions = usable;
    const QString before = m_edition->currentText();
    {
        const QSignalBlocker blocker(m_edition);
        m_edition->clear();
        for (const WindowsEdition &edition : std::as_const(m_editions)) {
            m_edition->addItem(edition.displayName.isEmpty() ? edition.name : edition.displayName);
        }
        m_edition->setCurrentIndex(std::max(0, m_edition->findText(before)));
    }
    DropDown::alignWidths({m_edition, m_keyboard, m_region, m_timeZone});
    follow();
}

bool UnattendedEdit::hasEditions() const
{
    return !m_editions.isEmpty();
}

void UnattendedEdit::setVmName(const QString &name)
{
    if (!m_computerEdited && name != m_vmName) {
        m_vmName = name;
        m_computer->setText(AnswerFile::computerNameFor(name));
        follow();
    }
}

void UnattendedEdit::readScript()
{
    m_scriptText.clear();
    m_scriptProblem.clear();
    const QString file = m_script->url().toLocalFile();
    if (file.isEmpty()) {
        return;
    }
    if (Result<QByteArray> text = readFileLimited(file, MaxScriptBytes)) {
        m_scriptText = std::move(*text);
    } else {
        m_scriptProblem = text.error().fullText();
    }
}

std::optional<WindowsAnswers> UnattendedEdit::answers() const
{
    if (!m_on->isChecked() || m_edition->currentIndex() < 0 || m_edition->currentIndex() >= m_editions.size()) {
        return std::nullopt;
    }
    return WindowsAnswers{
        .edition = m_editions.at(m_edition->currentIndex()),
        .computerName = m_computer->text().trimmed(),
        .userName = m_user->text(),
        .password = m_password->password(),
        .keyboard = m_keyboard->currentData().toString(),
        .region = m_region->currentData().toString(),
        .timeZone = m_timeZone->currentData().toString(),
        .productKey = m_key->text().trimmed(),
        .ownScript = m_scriptText,
    };
}

bool UnattendedEdit::isComplete() const
{
    const std::optional<WindowsAnswers> given = answers();
    if (!given) {
        return true;
    }
    const bool typed = !given->password.isEmpty() && m_again->password() == given->password;
    return typed && m_scriptProblem.isEmpty() && given->check().has_value();
}

void UnattendedEdit::follow()
{
    const bool on = m_on->isChecked();
    m_details->setVisible(on);
    QString problem;
    // What is not filled in yet is no mistake.
    if (const std::optional<WindowsAnswers> given = answers(); given && !given->userName.isEmpty() && !given->password.isEmpty()) {
        if (const Status valid = given->check(); !valid) {
            problem = valid.error().message;
        } else if (!m_again->password().isEmpty() && !given->password.startsWith(m_again->password())) {
            problem = i18n("The two passwords are not the same.");
        }
    }
    if (on && !m_scriptProblem.isEmpty()) {
        problem = m_scriptProblem;
    }
    m_problem->setMessageType(KMessageWidget::Warning);
    m_problem->setText(Messages::asRichText(problem));
    m_problem->setVisible(!problem.isEmpty());
    m_save->setEnabled(isComplete());
    Q_EMIT changed();
}

} // namespace PlasmaVm
