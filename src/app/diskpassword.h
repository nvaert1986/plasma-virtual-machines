// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "storage/diskkey.h"

#include <QObject>
#include <QPointer>
#include <QWidget>

#include <atomic>
#include <functional>
#include <memory>

class KNewPasswordWidget;
class QCheckBox;
class QLabel;

namespace PlasmaVm
{

/// Asks for the password of encrypted disks when an operation needs it, from KWallet first (STO-12,
/// STO-13). There is one for the whole application. It lives in the thread of the window, and the
/// operation waits for it in a thread of its own.
class DiskPasswordAsker : public QObject
{
    Q_OBJECT

public:
    /// @p parent of the questions when no other dialog is open. It may be hidden.
    explicit DiskPasswordAsker(QWidget *window);
    ~DiskPasswordAsker() override;

private:
    struct Shared;

    static Result<DiskKey::Answer> ask(const std::shared_ptr<Shared> &shared, const DiskKey::Question &question);
    void show(const DiskKey::Question &question, bool canRemember, const std::function<void(const QString &password, bool remember)> &done);

    QPointer<QWidget> m_window;
    std::shared_ptr<Shared> m_shared;
};

/// Whether a new disk is encrypted, and with which password (STO-11, STO-17).
class EncryptionEdit : public QWidget
{
    Q_OBJECT

public:
    /// @p hasPassword: the virtual machine has encrypted disks already, whose password the new one gets.
    explicit EncryptionEdit(bool hasPassword, QWidget *parent = nullptr);

    [[nodiscard]] bool isOn() const;
    /// Empty when no new password is needed.
    [[nodiscard]] QString password() const;
    /// Whether the choice can be used: the password is long enough and was typed twice.
    [[nodiscard]] bool isComplete() const;

Q_SIGNALS:
    void changed();

private:
    void follow();

    QCheckBox *m_on;
    QLabel *m_note;
    KNewPasswordWidget *m_password = nullptr;
};

} // namespace PlasmaVm
