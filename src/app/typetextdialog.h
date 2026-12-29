// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "keyboard/texttyper.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QDialog>
#include <QTimer>

#include <functional>
#include <optional>

class KMessageWidget;
class QCheckBox;
class QComboBox;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;

namespace PlasmaVm
{

class TaskHandle;

/// Types a text into the guest as key presses (KEY-1). For a guest that shares no clipboard: at a login, in an
/// installer, in the firmware.
class TypeTextDialog : public QDialog
{
    Q_OBJECT

public:
    /// Sends the keys. It is called in another thread.
    using Typer = std::function<Status(const QList<KeyPress> &, const TaskControl &)>;

    /// @p layoutId is what is known about the guest, or empty.
    TypeTextDialog(const QString &vmName, const QString &layoutId, Typer typer, QWidget *parent = nullptr);
    ~TypeTextDialog() override;

    void reject() override;

Q_SIGNALS:
    /// Something was typed with this layout, which is worth remembering (KEY-2).
    void layoutUsed(const QString &layoutId);

private:
    [[nodiscard]] QString text() const;
    [[nodiscard]] QString layoutId() const;
    void showHidden(bool hidden);
    /// Reads the text again and says what cannot be typed (KEY-3).
    void check();
    void startTyping();
    void type();
    void setTyping(bool typing);

    Typer m_typer;
    std::optional<TextTyper> m_layout;
    TextTyper::Keys m_keys;
    QPlainTextEdit *m_text;
    QLineEdit *m_hiddenText;
    QCheckBox *m_hide;
    QCheckBox *m_enter;
    QComboBox *m_layouts;
    KMessageWidget *m_message;
    QProgressBar *m_progress;
    QPushButton *m_type = nullptr;
    TaskHandle *m_task = nullptr;
};

} // namespace PlasmaVm
