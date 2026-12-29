// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "diskpassword.h"

#include "storage/wallet.h"

#include <KLocalizedString>
#include <KNewPasswordWidget>
#include <KPasswordDialog>

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QIcon>
#include <QLabel>
#include <QMutex>
#include <QSemaphore>
#include <QThread>
#include <QVBoxLayout>

#include <algorithm>
#include <optional>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

/// Outlives the window, because an operation may still wait when the application ends.
struct DiskPasswordAsker::Shared {
    QMutex mutex;
    /// Null as soon as nobody can be asked any more.
    DiskPasswordAsker *asker = nullptr;
    std::atomic_bool ended = false;
};

DiskPasswordAsker::DiskPasswordAsker(QWidget *window)
    : QObject(window)
    , m_window(window)
    , m_shared(std::make_shared<Shared>())
{
    m_shared->asker = this;
    connect(qApp, &QCoreApplication::aboutToQuit, this, [shared = m_shared] {
        shared->ended = true;
    });
    DiskKey::setAsker([shared = m_shared](const DiskKey::Question &question) {
        return ask(shared, question);
    });
}

DiskPasswordAsker::~DiskPasswordAsker()
{
    const QMutexLocker locker(&m_shared->mutex);
    m_shared->asker = nullptr;
    m_shared->ended = true;
}

Result<DiskKey::Answer> DiskPasswordAsker::ask(const std::shared_ptr<Shared> &shared, const DiskKey::Question &question)
{
    const auto none = [] {
        return fail(ErrorCode::Cancelled, i18n("The disks are encrypted, and their password was not given."));
    };
    if (QThread::isMainThread()) {
        // Waiting for an answer here would keep the question itself from being shown.
        return none();
    }
    if (!question.again) {
        if (const std::optional<QString> remembered = Wallet::read(question.vm)) {
            return DiskKey::Answer{*remembered, {}};
        }
    }
    struct Reply {
        QSemaphore ready;
        QString password;
        bool remember = false;
    };
    const auto reply = std::make_shared<Reply>();
    const bool canRemember = Wallet::isAvailable();
    {
        const QMutexLocker locker(&shared->mutex);
        if (shared->asker == nullptr) {
            return none();
        }
        DiskPasswordAsker *asker = shared->asker;
        QMetaObject::invokeMethod(
            asker,
            [asker, question, canRemember, reply] {
                asker->show(question, canRemember, [reply](const QString &password, bool remember) {
                    reply->password = password;
                    reply->remember = remember;
                    reply->ready.release();
                });
            },
            Qt::QueuedConnection);
    }
    constexpr int LookAgainMs = 200;
    while (!reply->ready.tryAcquire(1, LookAgainMs)) {
        if (shared->ended) {
            return none();
        }
    }
    if (reply->password.isEmpty()) {
        return none();
    }
    std::function<void()> accepted;
    if (reply->remember) {
        accepted = [vm = question.vm, password = reply->password] {
            // Without it, the question comes back at the next start.
            (void)Wallet::write(vm, password);
        };
    }
    return DiskKey::Answer{reply->password, accepted};
}

void DiskPasswordAsker::show(const DiskKey::Question &question, bool canRemember, const std::function<void(const QString &password, bool remember)> &done)
{
    QWidget *parent = QApplication::activeModalWidget();
    if (parent == nullptr && m_window && m_window->isVisible()) {
        parent = m_window;
    }
    auto *dialog = new KPasswordDialog(parent, canRemember ? KPasswordDialog::ShowKeepPassword : KPasswordDialog::NoFlags);
    dialog->setObjectName("diskpassword"_L1);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(i18nc("@title:window", "Encrypted Disks"));
    dialog->setIcon(QIcon::fromTheme(u"drive-harddisk-encrypted"_s, QIcon::fromTheme(u"dialog-password"_s)));
    dialog->setPrompt(question.name.isEmpty() ? i18n("Type the password of the encrypted disk.")
                                              : i18n("Type the password of the encrypted disks of %1.", question.name.toHtmlEscaped()));
    if (auto *keep = dialog->findChild<QCheckBox *>(u"keepCheckBox"_s)) {
        keep->setText(i18nc("@option:check", "Remember it in KWallet"));
    }
    if (question.again) {
        dialog->showErrorMessage(i18n("That is not the password. Try again."), KPasswordDialog::PasswordError);
    }
    const auto answered = std::make_shared<bool>(false);
    connect(dialog, &KPasswordDialog::gotPassword, this, [answered, done](const QString &password, bool keep) {
        if (!std::exchange(*answered, true)) {
            done(password, keep);
        }
    });
    // Also when the dialog goes away with the window that it belongs to.
    connect(dialog, &QObject::destroyed, this, [answered, done] {
        if (!std::exchange(*answered, true)) {
            done({}, false);
        }
    });
    dialog->open();
}

EncryptionEdit::EncryptionEdit(bool hasPassword, QWidget *parent)
    : QWidget(parent)
    , m_on(new QCheckBox(i18nc("@option:check", "Encrypt the disk with a password"), this))
    , m_note(new QLabel(this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_on->setObjectName("encrypt"_L1);
    m_on->setToolTip(i18nc("@info:tooltip", "The password is asked at each start of the virtual machine"));
    layout->addWidget(m_on);
    m_note->setWordWrap(true);
    m_note->setObjectName("encryptnote"_L1);
    m_note->setText(hasPassword ? i18n("It gets the password of the other encrypted disks of this virtual machine.")
                                : i18n("Nobody can read the disk without this password, and there is no way to find it again. Keep it in a safe place."));
    layout->addWidget(m_note);
    if (!hasPassword) {
        m_password = new KNewPasswordWidget(this);
        m_password->setObjectName("newpassword"_L1);
        m_password->setAllowEmptyPasswords(false);
        m_password->setMinimumPasswordLength(DiskKey::MinCharacters);
        m_password->setMaximumPasswordLength(DiskKey::MaxCharacters);
        layout->addWidget(m_password);
        connect(m_password, &KNewPasswordWidget::passwordStatusChanged, this, &EncryptionEdit::changed);
    }
    connect(m_on, &QCheckBox::toggled, this, &EncryptionEdit::follow);
    follow();
}

void EncryptionEdit::follow()
{
    m_note->setVisible(m_on->isChecked());
    if (m_password != nullptr) {
        m_password->setVisible(m_on->isChecked());
    }
    if (auto *dialog = qobject_cast<QDialog *>(window()); dialog != nullptr && dialog->layout() != nullptr) {
        // A dialog that is open does not make room by itself.
        dialog->layout()->activate();
        const int width = std::max(dialog->width(), dialog->sizeHint().width());
        const int height = dialog->layout()->hasHeightForWidth() ? dialog->layout()->totalHeightForWidth(width) : dialog->sizeHint().height();
        dialog->resize(width, std::max(dialog->height(), height));
    }
    Q_EMIT changed();
}

bool EncryptionEdit::isOn() const
{
    return isEnabled() && m_on->isChecked();
}

QString EncryptionEdit::password() const
{
    return isOn() && m_password != nullptr ? m_password->password() : QString();
}

bool EncryptionEdit::isComplete() const
{
    if (!isOn() || m_password == nullptr) {
        return true;
    }
    const KNewPasswordWidget::PasswordStatus status = m_password->passwordStatus();
    const bool typed = status == KNewPasswordWidget::StrongPassword || status == KNewPasswordWidget::WeakPassword;
    return typed && DiskKey::checkNew(m_password->password()).has_value();
}

} // namespace PlasmaVm
