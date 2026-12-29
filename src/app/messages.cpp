// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "messages.h"

#include <KGuiItem>
#include <KLocalizedString>
#include <KMessageDialog>
#include <KStandardGuiItem>

#include <QTextDocument>

namespace PlasmaVm::Messages
{

QString asRichText(const QString &text)
{
    // The default would make every space unbreakable, so that nothing wraps.
    return Qt::convertFromPlainText(text, Qt::WhiteSpaceNormal);
}

void showError(QWidget *parent, const Error &error)
{
    // The text may contain names chosen by the user, so it must not be read as rich text.
    auto *dialog = new KMessageDialog(KMessageDialog::Error, asRichText(error.fullText()), parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setCaption(i18nc("@title:window", "Error"));
    dialog->setButtons(KStandardGuiItem::ok());
    dialog->open();
}

void showInformation(QWidget *parent, const QString &title, const QString &text)
{
    auto *dialog = new KMessageDialog(KMessageDialog::Information, asRichText(text), parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setCaption(title);
    dialog->setButtons(KStandardGuiItem::ok());
    dialog->open();
}

namespace
{

void askWith(KMessageDialog::Type type, QWidget *parent, const QString &title, const QString &text, const QString &buttonText, const QString &iconName, std::function<void()> confirmed)
{
    auto *dialog = new KMessageDialog(type, asRichText(text), parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setCaption(title);
    const KGuiItem button(buttonText, iconName);
    if (type == KMessageDialog::QuestionTwoActions) {
        dialog->setButtons(button, KStandardGuiItem::cancel());
    } else {
        dialog->setButtons(button, KGuiItem(), KStandardGuiItem::cancel());
    }
    QObject::connect(dialog, &QDialog::finished, parent, [confirmed = std::move(confirmed)](int result) {
        if (result == KMessageDialog::PrimaryAction) {
            confirmed();
        }
    });
    dialog->open();
}

} // namespace

void ask(QWidget *parent, const QString &title, const QString &text, const QString &buttonText, const QString &iconName, std::function<void()> confirmed)
{
    askWith(KMessageDialog::QuestionTwoActions, parent, title, text, buttonText, iconName, std::move(confirmed));
}

void askDangerous(QWidget *parent, const QString &title, const QString &text, const QString &buttonText, const QString &iconName, std::function<void()> confirmed)
{
    askWith(KMessageDialog::WarningContinueCancel, parent, title, text, buttonText, iconName, std::move(confirmed));
}

} // namespace PlasmaVm::Messages
