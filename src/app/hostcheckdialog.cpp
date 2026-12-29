// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "hostcheckdialog.h"

#include "util/background.h"

#include <KLocalizedString>

#include <QDialogButtonBox>
#include <QGridLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

QString iconOf(CheckLevel level)
{
    switch (level) {
    case CheckLevel::Ok:
        return u"dialog-ok-apply"_s;
    case CheckLevel::Info:
        return u"dialog-information"_s;
    case CheckLevel::Warning:
        return u"dialog-warning"_s;
    case CheckLevel::Error:
        return u"dialog-error"_s;
    }
    return {};
}

QString wordOf(CheckLevel level)
{
    switch (level) {
    case CheckLevel::Ok:
        return i18nc("outcome of a check", "In order");
    case CheckLevel::Info:
        return i18nc("outcome of a check", "To know");
    case CheckLevel::Warning:
        return i18nc("outcome of a check", "Warning");
    case CheckLevel::Error:
        return i18nc("outcome of a check", "Missing");
    }
    return {};
}

} // namespace

HostCheckDialog::HostCheckDialog(QWidget *parent)
    : QDialog(parent)
    , m_area(new QScrollArea(this))
{
    setObjectName("hostcheck"_L1);
    setWindowTitle(i18nc("@title:window", "What This Computer Has"));
    auto *layout = new QVBoxLayout(this);
    m_area->setWidgetResizable(true);
    m_area->setFrameShape(QFrame::NoFrame);
    layout->addWidget(m_area, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_again = buttons->addButton(i18nc("@action:button", "Check Again"), QDialogButtonBox::ActionRole);
    m_again->setIcon(QIcon::fromTheme(u"view-refresh"_s));
    m_again->setObjectName("checkagain"_L1);
    connect(m_again, &QPushButton::clicked, this, &HostCheckDialog::check);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(720, 560);
}

void HostCheckDialog::showResults(const QList<CheckResult> &results)
{
    auto *content = new QWidget;
    auto *grid = new QGridLayout(content);
    grid->setColumnStretch(1, 1);
    grid->setHorizontalSpacing(12);
    int row = 0;
    for (const CheckResult &result : results) {
        auto *icon = new QLabel(content);
        icon->setPixmap(QIcon::fromTheme(iconOf(result.level)).pixmap(22, 22));
        icon->setAccessibleName(wordOf(result.level));
        icon->setToolTip(wordOf(result.level));
        grid->addWidget(icon, row, 0, Qt::AlignTop);
        auto *text = new QLabel(content);
        text->setObjectName(u"check-"_s + result.id);
        text->setTextFormat(Qt::RichText);
        text->setWordWrap(true);
        text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        QString html = u"<b>%1</b><br>%2"_s.arg(result.title.toHtmlEscaped(), result.message.toHtmlEscaped());
        if (!result.fix.isEmpty()) {
            html += u"<br><i>"_s + result.fix.toHtmlEscaped() + u"</i>"_s;
        }
        text->setText(html);
        grid->addWidget(text, row, 1);
        ++row;
    }
    grid->setRowStretch(row, 1);
    m_area->setWidget(content);
}

void HostCheckDialog::check()
{
    m_again->setEnabled(false);
    runInBackground(this, &HostCheck::runAll, [this](const QList<CheckResult> &results) {
        m_again->setEnabled(true);
        showResults(results);
        Q_EMIT checked(results);
    });
}

} // namespace PlasmaVm
