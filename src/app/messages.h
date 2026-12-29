// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QString>

#include <functional>

class QWidget;

/// Message dialogs that do not block: they open and return at once.
namespace PlasmaVm::Messages
{

/// Turns text that may hold anything, such as names the user chose, into text for a label
/// that reads rich text.
[[nodiscard]] QString asRichText(const QString &text);

/// Shows @p error with all its details.
void showError(QWidget *parent, const Error &error);

/// Tells something that is no error.
void showInformation(QWidget *parent, const QString &title, const QString &text);

/// Asks before something that cannot be undone. @p confirmed is called when the user agrees.
/// For something that is no danger, but that the user has to want.
void ask(QWidget *parent, const QString &title, const QString &text, const QString &buttonText, const QString &iconName, std::function<void()> confirmed);

void askDangerous(QWidget *parent, const QString &title, const QString &text, const QString &buttonText, const QString &iconName, std::function<void()> confirmed);

} // namespace PlasmaVm::Messages
