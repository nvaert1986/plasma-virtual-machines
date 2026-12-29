// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "fortigatestartdialog.h"

#include "messages.h"
#include "util/fileio.h"
#include "wrappedlabel.h"

#include <KLineEdit>
#include <KLocalizedString>
#include <KMessageWidget>
#include <KUrlRequester>

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 MaxBytes = 16LL * 1024 * 1024;

} // namespace

FortiGateStartDialog::FortiGateStartDialog(const QString &vmName, bool pending, QWidget *parent)
    : QDialog(parent)
    , m_config(new KUrlRequester(this))
    , m_licence(new KUrlRequester(this))
    , m_problem(new KMessageWidget(this))
{
    setObjectName("fortigatestart"_L1);
    setWindowTitle(i18nc("@title:window %1 is the name of a virtual machine", "First Start of %1", vmName));
    auto *layout = new QVBoxLayout(this);
    if (pending) {
        auto *message = new KMessageWidget(i18n("The settings for a first start are in the virtual machine already. New ones take their place."), this);
        message->setMessageType(KMessageWidget::Information);
        message->setCloseButtonVisible(false);
        message->setWordWrap(true);
        layout->addWidget(message);
    }
    auto *note = new WrappedLabel(
        i18n("A FortiGate-VM reads these files from a CD, only when it starts for the first time or after a factory reset. The CD is taken out "
             "after some minutes. A configuration can have passwords in it: until then it is in the folder of the virtual machine, in a file "
             "that only you can read."),
        this);
    note->setMinimumWidth(fontMetrics().averageCharWidth() * 60);
    layout->addWidget(note);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    m_config->setObjectName("fortigateconfig"_L1);
    m_config->setNameFilters({i18nc("@item:inlistbox file filter", "Configurations of FortiOS") + u" (*.conf *.txt)"_s,
                              i18nc("@item:inlistbox file filter", "All files") + u" (*)"_s});
    m_config->lineEdit()->setAccessibleName(i18nc("@label:chooser", "Configuration"));
    form->addRow(i18nc("@label:chooser", "Configuration:"), m_config);
    m_licence->setObjectName("fortigatelicence"_L1);
    m_licence->setNameFilters(
        {i18nc("@item:inlistbox file filter", "Licences") + u" (*.lic)"_s, i18nc("@item:inlistbox file filter", "All files") + u" (*)"_s});
    m_licence->lineEdit()->setAccessibleName(i18nc("@label:chooser", "Licence"));
    form->addRow(i18nc("@label:chooser", "Licence:"), m_licence);
    for (KUrlRequester *file : {m_config, m_licence}) {
        file->setMode(KFile::File | KFile::ExistingOnly | KFile::LocalOnly);
        file->setPlaceholderText(i18nc("@info:placeholder", "None"));
        connect(file, &KUrlRequester::textChanged, this, &FortiGateStartDialog::read);
    }
    m_problem->setObjectName("fortigateproblem"_L1);
    m_problem->setMessageType(KMessageWidget::Warning);
    m_problem->setCloseButtonVisible(false);
    m_problem->setWordWrap(true);
    m_problem->hide();
    layout->addWidget(m_problem);
    layout->addStretch();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);
    if (pending) {
        QPushButton *takeOut = buttons->addButton(i18nc("@action:button", "Take Out"), QDialogButtonBox::ResetRole);
        takeOut->setIcon(QIcon::fromTheme(u"media-eject"_s));
        connect(takeOut, &QPushButton::clicked, this, [this] {
            Q_EMIT takeOutRequested();
            reject();
        });
    }
    m_ok = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    read();
}

void FortiGateStartDialog::read()
{
    m_data = {};
    QString problem;
    for (const auto &[file, target] : {std::pair{m_config, &m_data.config}, {m_licence, &m_data.licence}}) {
        const QString path = file->url().toLocalFile();
        if (path.isEmpty()) {
            continue;
        }
        if (Result<QByteArray> content = readFileLimited(path, MaxBytes)) {
            *target = std::move(*content);
        } else {
            problem = content.error().fullText();
        }
    }
    const Status valid = m_data.check();
    if (problem.isEmpty() && !valid && (!m_data.config.isEmpty() || !m_data.licence.isEmpty())) {
        problem = valid.error().message;
    }
    m_problem->setText(Messages::asRichText(problem));
    m_problem->setVisible(!problem.isEmpty());
    m_ok->setEnabled(problem.isEmpty() && valid.has_value());
}

FortiGateStart FortiGateStartDialog::data() const
{
    return m_data;
}

} // namespace PlasmaVm
