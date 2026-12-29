// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "firststartedit.h"

#include "formgroups.h"
#include "messages.h"
#include "unattended/passwordhash.h"
#include "util/fileio.h"
#include "wrappedlabel.h"

#include <KLineEdit>
#include <KLocalizedString>
#include <KMessageWidget>
#include <KPasswordLineEdit>
#include <KUrlRequester>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

FirstStartEdit::FirstStartEdit(bool optional, QWidget *parent)
    : QWidget(parent)
    , m_details(new QWidget(this))
    , m_computer(new QLineEdit(m_details))
    , m_user(new QLineEdit(m_details))
    , m_password(new KPasswordLineEdit(m_details))
    , m_again(new KPasswordLineEdit(m_details))
    , m_key(new KUrlRequester(m_details))
    , m_address(new QLineEdit(m_details))
    , m_gateway(new QLineEdit(m_details))
    , m_dns(new QLineEdit(m_details))
    , m_config(new KUrlRequester(m_details))
    , m_problem(new KMessageWidget(this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    if (optional) {
        m_on = new QCheckBox(i18nc("@option:check", "Set up the guest at its first start"), this);
        m_on->setObjectName("firststart"_L1);
        layout->addWidget(m_on);
        connect(m_on, &QCheckBox::toggled, this, &FirstStartEdit::follow);
    }
    auto *note = new WrappedLabel(
        i18n("This works for a system with cloud-init, such as the cloud image of a Linux distribution. It reads a CD with these settings, which "
             "is taken out after some minutes. Another system does nothing with it."),
        this);
    note->setObjectName("firststartnote"_L1);
    note->setMinimumWidth(fontMetrics().averageCharWidth() * 60);
    layout->addWidget(note);
    layout->addWidget(m_details);
    m_problem->setObjectName("firststartproblem"_L1);
    m_problem->setMessageType(KMessageWidget::Warning);
    m_problem->setCloseButtonVisible(false);
    m_problem->setWordWrap(true);
    m_problem->hide();
    layout->addWidget(m_problem);

    auto *form = new QFormLayout(m_details);
    form->setContentsMargins(0, 0, 0, 0);
    FormGroups::add(form, u"user-identity"_s, i18nc("@title:group", "Computer and Account"));
    m_computer->setObjectName("firststartcomputer"_L1);
    m_computer->setMaxLength(253);
    form->addRow(i18nc("@label:textbox", "Name of the computer:"), m_computer);
    m_user->setObjectName("firststartuser"_L1);
    m_user->setMaxLength(32);
    m_user->setPlaceholderText(i18nc("@info:placeholder", "None: the system has only its own accounts"));
    form->addRow(i18nc("@label:textbox", "Account:"), m_user);
    m_password->setObjectName("firststartpassword"_L1);
    form->addRow(i18nc("@label:textbox", "Password:"), m_password);
    m_again->setObjectName("firststartpasswordagain"_L1);
    form->addRow(i18nc("@label:textbox the password once more", "Again:"), m_again);
    for (KPasswordLineEdit *edit : {m_password, m_again}) {
        edit->lineEdit()->setMaxLength(static_cast<int>(PasswordHash::MaxPasswordLength));
        connect(edit, &KPasswordLineEdit::passwordChanged, this, &FirstStartEdit::follow);
    }
    m_key->setObjectName("firststartkey"_L1);
    m_key->setMode(KFile::File | KFile::ExistingOnly | KFile::LocalOnly);
    m_key->setNameFilters({i18nc("@item:inlistbox file filter", "Public keys") + u" (*.pub)"_s, i18nc("@item:inlistbox file filter", "All files") + u" (*)"_s});
    m_key->setStartDir(QUrl::fromLocalFile(QDir::home().filePath(u".ssh"_s)));
    m_key->setPlaceholderText(i18nc("@info:placeholder", "None"));
    m_key->lineEdit()->setAccessibleName(i18nc("@label:chooser", "Public SSH key"));
    form->addRow(i18nc("@label:chooser", "Public SSH key:"), m_key);
    FormGroups::add(form, u"network-wired"_s, i18nc("@title:group", "First Network Card"));
    m_address->setObjectName("firststartaddress"_L1);
    m_address->setPlaceholderText(i18nc("@info:placeholder", "From the network. Or such as: 192.0.2.5/24"));
    form->addRow(i18nc("@label:textbox", "Address:"), m_address);
    m_gateway->setObjectName("firststartgateway"_L1);
    form->addRow(i18nc("@label:textbox", "Gateway:"), m_gateway);
    m_dns->setObjectName("firststartdns"_L1);
    m_dns->setPlaceholderText(i18nc("@info:placeholder", "With spaces between them"));
    form->addRow(i18nc("@label:textbox", "Name servers:"), m_dns);
    FormGroups::add(form, u"application-x-shellscript"_s, i18nc("@title:group", "More"));
    m_config->setObjectName("firststartconfig"_L1);
    m_config->setMode(KFile::File | KFile::ExistingOnly | KFile::LocalOnly);
    m_config->setPlaceholderText(i18nc("@info:placeholder", "None"));
    m_config->setToolTip(
        i18nc("@info:tooltip", "A file for cloud-init that begins with \"#cloud-config\", or a script. It is added to what is filled in above."));
    m_config->lineEdit()->setAccessibleName(i18nc("@label:chooser", "Own configuration"));
    form->addRow(i18nc("@label:chooser", "Own configuration:"), m_config);

    connect(m_computer, &QLineEdit::textEdited, this, [this] {
        m_computerEdited = true;
    });
    for (QLineEdit *edit : {m_computer, m_user, m_address, m_gateway, m_dns}) {
        connect(edit, &QLineEdit::textChanged, this, &FirstStartEdit::follow);
    }
    for (KUrlRequester *file : {m_key, m_config}) {
        connect(file, &KUrlRequester::textChanged, this, [this] {
            readFiles();
            follow();
        });
    }
    follow();
}

void FirstStartEdit::setVmName(const QString &name)
{
    if (!m_computerEdited) {
        m_computer->setText(name.isEmpty() ? QString() : CloudInit::hostNameFor(name));
    }
}

bool FirstStartEdit::isOn() const
{
    return m_on == nullptr || m_on->isChecked();
}

void FirstStartEdit::readFiles()
{
    m_keys.clear();
    m_own.clear();
    m_keyProblem.clear();
    m_ownProblem.clear();
    if (const QString file = m_key->url().toLocalFile(); !file.isEmpty()) {
        const Result<QByteArray> text = readFileLimited(file, CloudInit::MaxOwnBytes);
        if (const Result<QStringList> keys = text ? CloudInit::keysFrom(*text) : fail(text.error())) {
            m_keys = *keys;
        } else {
            m_keyProblem = keys.error().fullText();
        }
    }
    if (const QString file = m_config->url().toLocalFile(); !file.isEmpty()) {
        Result<QByteArray> text = readFileLimited(file, CloudInit::MaxOwnBytes);
        if (!text) {
            m_ownProblem = text.error().fullText();
        } else if (const Status valid = CloudInit::checkOwn(*text); !valid) {
            m_ownProblem = i18nc("%1 is a file name, %2 what is wrong with it", "%1: %2", QFileInfo(file).fileName(), valid.error().message);
        } else {
            m_own = std::move(*text);
        }
    }
}

FirstStartData FirstStartEdit::fields() const
{
    static const QRegularExpression between(u"[\\s,;]+"_s);
    FirstStartData data;
    data.hostName = m_computer->text().trimmed();
    data.userName = m_user->text().trimmed();
    if (!m_password->password().isEmpty()) {
        data.passwordHash = u"$6$abcdefgh$"_s + QString(86, u'a');
    }
    data.sshKeys = m_keys;
    data.address = m_address->text().trimmed();
    data.gateway = m_gateway->text().trimmed();
    data.dnsServers = m_dns->text().split(between, Qt::SkipEmptyParts);
    data.ownConfig = m_own;
    return data;
}

bool FirstStartEdit::isComplete() const
{
    return !isOn() || (m_keyProblem.isEmpty() && m_ownProblem.isEmpty() && m_password->password() == m_again->password() && fields().check().has_value());
}

Result<FirstStartData> FirstStartEdit::data() const
{
    FirstStartData data = fields();
    if (!data.passwordHash.isEmpty()) {
        const Result<QString> hash = PasswordHash::make(m_password->password());
        if (!hash) {
            return fail(hash.error());
        }
        data.passwordHash = *hash;
    }
    return data;
}

void FirstStartEdit::follow()
{
    const bool on = isOn();
    m_details->setVisible(on);
    QString problem;
    if (on) {
        const FirstStartData data = fields();
        // What is not filled in yet is no mistake.
        const bool half = (!data.userName.isEmpty() && data.passwordHash.isEmpty() && data.sshKeys.isEmpty()) || data.hostName.endsWith(u'-')
            || (!data.address.isEmpty() && !data.address.contains(u'/')) || (m_gateway->hasFocus() && !data.gateway.isEmpty());
        if (!m_keyProblem.isEmpty()) {
            problem = m_keyProblem;
        } else if (!m_ownProblem.isEmpty()) {
            problem = m_ownProblem;
        } else if (!m_again->password().isEmpty() && !m_password->password().startsWith(m_again->password())) {
            problem = i18n("The two passwords are not the same.");
        } else if (const Status valid = data.check(); !valid && !half && data != FirstStartData{}) {
            problem = valid.error().message;
        }
    }
    m_problem->setText(Messages::asRichText(problem));
    m_problem->setVisible(!problem.isEmpty());
    Q_EMIT changed();
}

FirstStartDialog::FirstStartDialog(const QString &vmName, bool pending, QWidget *parent)
    : QDialog(parent)
    , m_edit(new FirstStartEdit(false, this))
{
    setObjectName("firststartdialog"_L1);
    setWindowTitle(i18nc("@title:window %1 is the name of a virtual machine", "First Start of %1", vmName));
    auto *layout = new QVBoxLayout(this);
    if (pending) {
        auto *message = new KMessageWidget(i18n("The settings for a first start are in the virtual machine already. New ones take their place."), this);
        message->setObjectName("firststartpending"_L1);
        message->setMessageType(KMessageWidget::Information);
        message->setCloseButtonVisible(false);
        message->setWordWrap(true);
        layout->addWidget(message);
    }
    layout->addWidget(m_edit);
    layout->addStretch();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);
    if (pending) {
        QPushButton *takeOut = buttons->addButton(i18nc("@action:button", "Take Out"), QDialogButtonBox::ResetRole);
        takeOut->setObjectName("firststarttakeout"_L1);
        takeOut->setIcon(QIcon::fromTheme(u"media-eject"_s));
        takeOut->setToolTip(i18nc("@info:tooltip", "The virtual machine starts as if nothing was filled in here"));
        connect(takeOut, &QPushButton::clicked, this, [this] {
            Q_EMIT takeOutRequested();
            reject();
        });
    }
    QPushButton *ok = buttons->button(QDialogButtonBox::Ok);
    connect(m_edit, &FirstStartEdit::changed, ok, [this, ok] {
        ok->setEnabled(m_edit->isComplete());
    });
    m_edit->setVmName(vmName);
    ok->setEnabled(m_edit->isComplete());
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

Result<FirstStartData> FirstStartDialog::data() const
{
    return m_edit->data();
}

} // namespace PlasmaVm
