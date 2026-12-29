// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "typetextdialog.h"

#include "keyboard/keyboardlayouts.h"
#include "lifecycle/guestcontrol.h"
#include "messages.h"
#include "taskhandle.h"
#include "util/background.h"
#include "wrappedlabel.h"

#include <KLocalizedString>
#include <KMessageWidget>

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QFormLayout>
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

/// A text that takes longer than some seconds is worth a question (KEY-5).
constexpr qsizetype LongText = 500;

} // namespace

TypeTextDialog::TypeTextDialog(const QString &vmName, const QString &layoutId, Typer typer, QWidget *parent)
    : QDialog(parent)
    , m_typer(std::move(typer))
    , m_text(new QPlainTextEdit(this))
    , m_hiddenText(new QLineEdit(this))
    , m_hide(new QCheckBox(i18nc("@option:check", "Hide the text"), this))
    , m_enter(new QCheckBox(i18nc("@option:check", "Press Enter at the end"), this))
    , m_layouts(new QComboBox(this))
    , m_message(new KMessageWidget(this))
    , m_progress(new QProgressBar(this))
{
    setWindowTitle(i18nc("@title:window %1 is the name of a virtual machine", "Type a Text into %1", vmName));
    auto *layout = new QVBoxLayout(this);
    auto *note = new WrappedLabel(
        i18n("The text arrives as if somebody types it on the keyboard of the guest. Click in the guest first on the place where it has to go."),
        this);
    note->setMinimumWidth(fontMetrics().averageCharWidth() * 60);
    layout->addWidget(note);

    m_text->setObjectName("text"_L1);
    m_text->setAccessibleName(i18nc("@label:textbox", "Text"));
    m_text->setTabChangesFocus(true);
    layout->addWidget(m_text, 1);
    m_hiddenText->setObjectName("hiddentext"_L1);
    m_hiddenText->setAccessibleName(i18nc("@label:textbox", "Text"));
    m_hiddenText->setEchoMode(QLineEdit::Password);
    m_hiddenText->hide();
    layout->addWidget(m_hiddenText);

    m_hide->setObjectName("hide"_L1);
    m_hide->setToolTip(i18nc("@info:tooltip", "For a password. The text is never saved, also when it is visible."));
    m_enter->setObjectName("enter"_L1);
    layout->addWidget(m_hide);
    layout->addWidget(m_enter);

    auto *form = new QFormLayout;
    m_layouts->setObjectName("layout"_L1);
    m_layouts->setToolTip(
        i18nc("@info:tooltip", "The layout that is set in the guest, which can be another one than here. With a wrong one other characters arrive."));
    m_layouts->setEditable(true);
    m_layouts->setInsertPolicy(QComboBox::NoInsert);
    m_layouts->completer()->setCompletionMode(QCompleter::PopupCompletion);
    m_layouts->completer()->setFilterMode(Qt::MatchContains);
    m_layouts->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_layouts->setMinimumContentsLength(30);
    const QList<KeyboardLayout> layouts = KeyboardLayouts::all();
    for (const KeyboardLayout &known : layouts) {
        m_layouts->addItem(known.name, known.id);
    }
    const QString wanted = layoutId.isEmpty() ? KeyboardLayouts::ofThisComputer() : layoutId;
    if (m_layouts->findData(wanted) < 0) {
        m_layouts->addItem(wanted, wanted);
    }
    m_layouts->setCurrentIndex(m_layouts->findData(wanted));
    form->addRow(i18nc("@label:listbox", "Keyboard layout of the guest:"), m_layouts);
    layout->addLayout(form);

    m_message->setObjectName("message"_L1);
    m_message->setMessageType(KMessageWidget::Warning);
    m_message->setWordWrap(true);
    m_message->setCloseButtonVisible(false);
    m_message->hide();
    layout->addWidget(m_message);
    m_progress->hide();
    layout->addWidget(m_progress);

    // Takes the space that the larger field leaves when the text is hidden.
    layout->addStretch();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_type = buttons->addButton(i18nc("@action:button", "Type"), QDialogButtonBox::AcceptRole);
    m_type->setObjectName("type"_L1);
    m_type->setIcon(QIcon::fromTheme(u"input-keyboard"_s));
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &TypeTextDialog::startTyping);
    connect(buttons, &QDialogButtonBox::rejected, this, &TypeTextDialog::reject);
    connect(m_hide, &QCheckBox::toggled, this, &TypeTextDialog::showHidden);
    connect(m_text, &QPlainTextEdit::textChanged, this, &TypeTextDialog::check);
    connect(m_hiddenText, &QLineEdit::textChanged, this, &TypeTextDialog::check);
    const auto takeLayout = [this] {
        const Result<TextTyper> chosen = TextTyper::forLayout(this->layoutId());
        m_layout = chosen ? std::optional(*chosen) : std::nullopt;
        check();
    };
    connect(m_layouts, &QComboBox::currentIndexChanged, this, takeLayout);
    takeLayout();
    m_text->setFocus();
}

TypeTextDialog::~TypeTextDialog() = default;

QString TypeTextDialog::text() const
{
    return m_hide->isChecked() ? m_hiddenText->text() : m_text->toPlainText();
}

QString TypeTextDialog::layoutId() const
{
    return m_layouts->currentData().toString();
}

void TypeTextDialog::showHidden(bool hidden)
{
    // One line only: the field for passwords has no more.
    if (hidden) {
        m_hiddenText->setText(m_text->toPlainText());
        m_text->clear();
    } else {
        m_text->setPlainText(m_hiddenText->text());
        m_hiddenText->clear();
    }
    m_text->setVisible(!hidden);
    m_hiddenText->setVisible(hidden);
    (hidden ? static_cast<QWidget *>(m_hiddenText) : m_text)->setFocus();
    check();
}

void TypeTextDialog::check()
{
    const QString wanted = text();
    m_keys = m_layout ? m_layout->keysFor(wanted) : TextTyper::Keys{};
    QString problem;
    if (!m_layout) {
        problem = i18n("This computer does not have the keyboard layout of the guest. Choose another one.");
    } else if (wanted.size() > GuestControl::MaxTypedCharacters) {
        problem = i18n("The text is too long. At most %1 characters can be typed at once.", GuestControl::MaxTypedCharacters);
    } else if (!m_keys.missing.isEmpty()) {
        // Characters of a hidden text stay hidden.
        problem = m_hide->isChecked() ? i18np("A character of the text has no key in this keyboard layout.",
                                              "%1 characters of the text have no key in this keyboard layout.",
                                              m_keys.missing.size())
                                      : i18n("This keyboard layout has no keys for: %1", m_keys.missing.mid(0, 20).join(u' ').toHtmlEscaped());
    }
    m_message->setText(problem);
    m_message->setVisible(!problem.isEmpty());
    m_type->setEnabled(problem.isEmpty() && !m_keys.presses.isEmpty() && m_task == nullptr);
}

void TypeTextDialog::startTyping()
{
    if (!m_type->isEnabled()) {
        return;
    }
    const QString wanted = text();
    const qsizetype lines = wanted.count(u'\n') + 1;
    if (lines == 1 && wanted.size() <= LongText) {
        type();
        return;
    }
    const QString question = lines > 1 ? i18np("The text has %1 line. Enter is pressed after each line, which can start commands in the guest.",
                                               "The text has %1 lines. Enter is pressed after each line, which can start commands in the guest.",
                                               lines)
                                       : i18n("The text has %1 characters. Typing it takes a while.", wanted.size());
    Messages::ask(this, i18nc("@title:window", "Type a Text"), question, i18nc("@action:button", "Type"), u"input-keyboard"_s, [this] {
        type();
    });
}

void TypeTextDialog::type()
{
    QList<KeyPress> presses = m_keys.presses;
    if (m_layout && m_enter->isChecked()) {
        presses += m_layout->keysFor(u"\n"_s).presses;
    }
    m_task = new TaskHandle(this);
    connect(m_task, &TaskHandle::progressed, m_progress, &QProgressBar::setValue);
    setTyping(true);
    Q_EMIT layoutUsed(layoutId());
    runInBackground(
        this,
        [typer = m_typer, presses, control = m_task->control()] {
            return typer(presses, control);
        },
        [this](const Status &typed) {
            m_task->deleteLater();
            m_task = nullptr;
            setTyping(false);
            if (typed) {
                accept();
            } else if (typed.error().code != ErrorCode::Cancelled) {
                Messages::showError(this, typed.error());
            }
        });
}

void TypeTextDialog::setTyping(bool typing)
{
    m_progress->setValue(0);
    m_progress->setVisible(typing);
    for (QWidget *field : std::initializer_list<QWidget *>{m_text, m_hiddenText, m_hide, m_enter, m_layouts}) {
        field->setEnabled(!typing);
    }
    m_type->setEnabled(!typing);
}

void TypeTextDialog::reject()
{
    // The first time it stops the typing, and the text is still there.
    if (m_task != nullptr) {
        m_task->cancel();
        return;
    }
    QDialog::reject();
}

} // namespace PlasmaVm
