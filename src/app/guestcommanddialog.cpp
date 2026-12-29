// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "guestcommanddialog.h"

#include "messages.h"
#include "taskhandle.h"
#include "util/background.h"
#include "wrappedlabel.h"

#include <KLocalizedString>
#include <KMessageWidget>

#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// More than this is slow to show and nobody reads it. `plasma-vm run` gives all of it.
constexpr qsizetype MostShown = 200'000;
constexpr int MostLines = 20'000;

} // namespace

GuestCommandDialog::GuestCommandDialog(const QString &vmName, Runner runner, QWidget *parent)
    : QDialog(parent)
    , m_runner(std::move(runner))
    , m_line(new QLineEdit(this))
    , m_output(new QPlainTextEdit(this))
    , m_message(new KMessageWidget(this))
    , m_progress(new QProgressBar(this))
    , m_run(new QPushButton(QIcon::fromTheme(u"system-run"_s), i18nc("@action:button", "Run"), this))
{
    setObjectName("guestcommand"_L1);
    setWindowTitle(i18nc("@title:window %1 is the name of a virtual machine", "Run a Command in %1", vmName));
    auto *layout = new QVBoxLayout(this);
    auto *note = new WrappedLabel(
        i18n("The QEMU guest agent runs the command with all rights in the guest, without a terminal. A command that asks something does not work here."),
        this);
    note->setMinimumWidth(fontMetrics().averageCharWidth() * 70);
    layout->addWidget(note);
    auto *row = new QHBoxLayout;
    layout->addLayout(row);
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_line->setObjectName("commandline"_L1);
    m_line->setAccessibleName(i18nc("@label:textbox", "Command"));
    m_line->setPlaceholderText(i18nc("@info:placeholder", "Command, such as: ip address"));
    m_line->setFont(fixed);
    m_line->setMaxLength(8000);
    row->addWidget(m_line, 1);
    m_run->setObjectName("commandrun"_L1);
    m_run->setDefault(true);
    row->addWidget(m_run);
    m_output->setObjectName("commandoutput"_L1);
    m_output->setAccessibleName(i18nc("@label", "What the command said"));
    m_output->setReadOnly(true);
    m_output->setFont(fixed);
    m_output->setMaximumBlockCount(MostLines);
    m_output->setMinimumHeight(fontMetrics().height() * 18);
    layout->addWidget(m_output, 1);
    m_progress->setRange(0, 0);
    m_progress->hide();
    layout->addWidget(m_progress);
    m_message->setObjectName("message"_L1);
    m_message->setWordWrap(true);
    m_message->setCloseButtonVisible(false);
    m_message->hide();
    layout->addWidget(m_message);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_run, &QPushButton::clicked, this, &GuestCommandDialog::run);
    connect(m_line, &QLineEdit::textChanged, this, [this] {
        m_run->setEnabled(m_task == nullptr && !m_line->text().trimmed().isEmpty());
    });
    m_run->setEnabled(false);
    m_line->setFocus();
}

GuestCommandDialog::~GuestCommandDialog()
{
    if (m_task != nullptr) {
        m_task->cancel();
    }
}

void GuestCommandDialog::setRunning(bool running)
{
    m_line->setReadOnly(running);
    m_run->setEnabled(!running && !m_line->text().trimmed().isEmpty());
    m_progress->setVisible(running);
}

void GuestCommandDialog::run()
{
    if (m_task != nullptr || m_line->text().trimmed().isEmpty()) {
        return;
    }
    m_message->hide();
    m_task = new TaskHandle(this);
    setRunning(true);
    const QString line = m_line->text();
    runInBackground(
        this,
        [runner = m_runner, line, control = m_task->control()] {
            return runner(line, control);
        },
        [this, line](const Result<GuestCommand::Outcome> &outcome) {
            m_task->deleteLater();
            m_task = nullptr;
            setRunning(false);
            showOutcome(line, outcome);
        });
}

void GuestCommandDialog::showOutcome(const QString &line, const Result<GuestCommand::Outcome> &outcome)
{
    if (!outcome) {
        m_message->setMessageType(KMessageWidget::Error);
        m_message->setText(Messages::asRichText(outcome.error().fullText()));
        m_message->animatedShow();
        return;
    }
    QString text = GuestCommand::readable(outcome->output);
    if (const QString errors = GuestCommand::readable(outcome->errors); !errors.isEmpty()) {
        text += (text.isEmpty() || text.endsWith(u'\n') ? QString() : u"\n"_s) + errors;
    }
    const bool isCut = outcome->isCut || text.size() > MostShown;
    text.truncate(MostShown);
    m_output->appendPlainText(u"> "_s + line);
    m_output->appendPlainText(text);
    QStringList notes;
    if (outcome->signal) {
        notes.append(i18n("The command was ended by signal %1.", *outcome->signal));
    } else if (outcome->exitCode != 0) {
        notes.append(i18n("The command ended with exit code %1.", outcome->exitCode));
    }
    if (isCut) {
        notes.append(i18n("There was more output than is shown here."));
    }
    if (!notes.isEmpty()) {
        m_message->setMessageType(KMessageWidget::Information);
        m_message->setText(Messages::asRichText(notes.join(u' ')));
        m_message->animatedShow();
    }
    m_line->selectAll();
    m_line->setFocus();
}

} // namespace PlasmaVm
