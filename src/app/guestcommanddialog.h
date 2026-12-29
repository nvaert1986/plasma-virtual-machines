// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/guestcommand.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QDialog>

#include <functional>

class KMessageWidget;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;

namespace PlasmaVm
{

class TaskHandle;

/// Runs commands in a guest and shows what they say (GCM-1).
class GuestCommandDialog : public QDialog
{
    Q_OBJECT

public:
    /// It is called in another thread.
    using Runner = std::function<Result<GuestCommand::Outcome>(const QString &line, const TaskControl &control)>;

    GuestCommandDialog(const QString &vmName, Runner runner, QWidget *parent = nullptr);
    ~GuestCommandDialog() override;

private:
    void run();
    void showOutcome(const QString &line, const Result<GuestCommand::Outcome> &outcome);
    void setRunning(bool running);

    Runner m_runner;
    QLineEdit *m_line;
    QPlainTextEdit *m_output;
    KMessageWidget *m_message;
    QProgressBar *m_progress;
    QPushButton *m_run;
    TaskHandle *m_task = nullptr;
};

} // namespace PlasmaVm
