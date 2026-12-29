// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "screentab.h"

#include "clipboardbridge.h"
#include "display/displayclient.h"
#include "display/filetransfer.h"
#include "display/guestagent.h"
#include "hints.h"
#include "inputcapture.h"
#include "messages.h"
#include "qemu/commandline.h"
#include "qmp/qmpsession.h"
#include "screenfollower.h"
#include "screenwidget.h"
#include "util/paths.h"

#include <KFormat>
#include <KLocalizedString>
#include <KMessageWidget>

#include <QAction>
#include <QDropEvent>
#include <QEvent>
#include <QFileInfo>
#include <QLabel>
#include <QMimeData>
#include <QProgressDialog>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// What the guest starts with on another screen; it can choose any other size.
constexpr QSize FirstSize(1280, 800);
constexpr int NoticeMs = 8000;

} // namespace

ScreenTab::ScreenTab(QWidget *parent, int console)
    : QWidget(parent)
    , m_console(console)
    , m_follower(new ScreenFollower(this))
    , m_notice(new QLabel(this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    // SCR-23: on X11 there is no way to give the mouse to the guest.
    const QString mouse = InputCapture::canCaptureMouse()
        ? i18n(
              "Click in the screen to use the mouse, and press Ctrl+Alt+G to get it back. With a tablet, which most systems since Microsoft Windows 2000 know, "
              "the mouse moves freely in and out.")
        : i18n("The mouse only works in this screen when the virtual machine has a tablet. Without one, this desktop has to run on Wayland.");
    m_message = new KMessageWidget(mouse, this);
    m_message->setObjectName("tablet"_L1);
    m_message->setMessageType(KMessageWidget::Information);
    m_message->setWordWrap(true);
    m_message->hide();
    connect(m_message, &KMessageWidget::hideAnimationFinished, this, [this] {
        // The user closed it: not again for this VM (SCR-22).
        m_preferences.tabletHint = false;
        m_preferences.save(m_uuid, m_console);
    });
    auto *add = new QAction(QIcon::fromTheme(u"list-add"_s), i18nc("@action:button", "Add Tablet"), m_message);
    connect(add, &QAction::triggered, this, &ScreenTab::tabletRequested);
    m_message->addAction(add);
    m_stack = new QStackedWidget(this);
    m_empty = new QWidget(m_stack);
    auto *emptyLayout = new QVBoxLayout(m_empty);
    m_placeholder = new QLabel(m_empty);
    m_placeholder->setObjectName("placeholder"_L1);
    m_placeholder->setTextFormat(Qt::PlainText);
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);
    m_return = new QPushButton(QIcon::fromTheme(u"view-restore"_s), i18nc("@action:button", "Show It Here Again"), m_empty);
    m_return->setObjectName("return"_L1);
    connect(m_return, &QPushButton::clicked, this, &ScreenTab::returnRequested);
    emptyLayout->addStretch();
    emptyLayout->addWidget(m_placeholder);
    emptyLayout->addWidget(m_return, 0, Qt::AlignHCenter);
    emptyLayout->addStretch();
    // For the real size of a guest that is larger than the window.
    m_area = new QScrollArea(m_stack);
    m_area->setFrameShape(QFrame::NoFrame);
    m_area->setWidgetResizable(true);
    m_area->setFocusPolicy(Qt::NoFocus);
    m_screen = new ScreenWidget(m_area);
    m_area->setWidget(m_screen);
    m_stack->addWidget(m_empty);
    m_stack->addWidget(m_area);
    layout->addWidget(m_message);
    layout->addWidget(m_stack, 1);
    connect(m_screen, &ScreenWidget::leaveRequested, this, &ScreenTab::leaveRequested);
    connect(m_screen, &ScreenWidget::fullScreenRequested, this, &ScreenTab::fullScreenRequested);
    connect(m_screen, &ScreenWidget::capturedChanged, this, &ScreenTab::capturedChanged);
    // On the picture: a message that takes room would make the guest change its resolution.
    m_notice->setObjectName("notice"_L1);
    m_notice->setTextFormat(Qt::PlainText);
    m_notice->setWordWrap(true);
    m_notice->setAutoFillBackground(true);
    m_notice->setMargin(12);
    m_notice->setFrameShape(QFrame::StyledPanel);
    m_notice->hide();
    m_noticeTimer.setSingleShot(true);
    m_noticeTimer.setInterval(NoticeMs);
    connect(&m_noticeTimer, &QTimer::timeout, m_notice, &QWidget::hide);
    m_screen->setAcceptDrops(true);
    m_screen->installEventFilter(this);
    m_stack->installEventFilter(this);
    updateView();
}

ScreenTab::~ScreenTab()
{
    letGo();
    setAgentOf(nullptr);
}

void ScreenTab::setAgentOf(QmpSession *session)
{
    if (m_clipboard) {
        m_clipboard->setFocused(m_screen, false);
        m_clipboard->disconnect(this);
        m_clipboard->agent()->disconnect(this);
        m_clipboard.reset();
    }
    m_agentSession = session;
    const Result<QString> runtimeDir = Paths::runtimeDir(m_uuid);
    // The VM as it was started, which the settings need not say any more.
    if (session != nullptr && runtimeDir && QFileInfo::exists(CommandLine::spiceAgentSocket(*runtimeDir))) {
        m_clipboard = ClipboardBridge::shared(GuestAgent::shared(session, *runtimeDir));
        connect(m_clipboard->agent().get(), &GuestAgent::readyChanged, this, &ScreenTab::agentChanged);
        connect(m_clipboard.get(), &ClipboardBridge::refused, this, [this](const QString &reason) {
            if (m_screen->hasFocus()) {
                showNotice(reason);
            }
        });
        m_clipboard->setMode(clipboard());
        m_clipboard->setFocused(m_screen, m_screen->hasFocus());
    }
    Q_EMIT agentChanged();
}

AgentState ScreenTab::agentState() const
{
    if (!m_running) {
        return AgentState::None;
    }
    if (!m_clipboard) {
        return AgentState::NoChannel;
    }
    return m_clipboard->agent()->isReady() ? AgentState::Answers : AgentState::Silent;
}

void ScreenTab::letGo()
{
    m_screen->setClient(nullptr);
    m_follower->setGuest(nullptr, nullptr, m_console);
    if (!m_client) {
        return;
    }
    // Another window may go on with it.
    m_client->disconnect(this);
    if (m_console > 0) {
        m_client->unplug();
    }
    m_client->setListening(false);
    m_client.reset();
}

void ScreenTab::release()
{
    letGo();
    setAgentOf(nullptr);
    m_session = nullptr;
    m_failure.clear();
    updateView();
}

void ScreenTab::setVm(const VmEntry *entry, QmpSession *session)
{
    const QUuid uuid = entry != nullptr && entry->vm.config ? entry->vm.config->uuid : QUuid();
    QmpSession *const running = session;
    m_running = session != nullptr;
    m_name = entry != nullptr && entry->vm.config ? entry->vm.config->name : QString();
    if (uuid != m_uuid || session != m_started) {
        // A setting that is changed later counts from the next start.
        m_started = session;
        m_hasDisplay = entry == nullptr || !entry->vm.config || entry->vm.config->video.model != VideoModel::None;
    }
    m_tablet = entry != nullptr && entry->vm.config && entry->vm.config->input.tablet;
    if (uuid != m_uuid) {
        m_message->hide();
    }
    if (uuid != m_uuid) {
        loadPreferences(uuid);
    }
    if (m_elsewhere || !m_hasDisplay) {
        session = nullptr;
    }
    const bool other = std::exchange(m_uuid, uuid) != uuid;
    if (other || running != m_agentSession) {
        setAgentOf(running);
    }
    if (other || session != m_session) {
        letGo();
        m_failure.clear();
        m_session = session;
        if (const Result<QString> runtimeDir = Paths::runtimeDir(uuid); runtimeDir && session != nullptr) {
            m_client = DisplayClient::shared(session, *runtimeDir, m_console);
            connect(m_client.get(), &DisplayClient::connectedChanged, this, [this](bool connected) {
                if (connected) {
                    m_failure.clear();
                }
                updateView();
            });
            connect(m_client.get(), &DisplayClient::frameReplaced, this, &ScreenTab::updateView);
            connect(m_client.get(), &DisplayClient::pointerModeChanged, this, &ScreenTab::updateView);
            connect(m_client.get(), &DisplayClient::failed, this, [this](const QString &reason) {
                m_failure = reason;
                updateView();
            });
            m_screen->setClient(m_client.get());
            if (m_console > 0) {
                m_client->plugIn(FirstSize);
            }
            m_client->setListening(isVisible());
            m_follower->setGuest(m_client, m_clipboard ? m_clipboard->agent() : nullptr, m_console);
            updateRoom();
        }
    }
    updateView();
}

void ScreenTab::updateView()
{
    const bool picture = m_client && !m_client->image().isNull();
    if (picture) {
        m_stack->setCurrentWidget(m_area);
    } else {
        if (m_elsewhere) {
            m_placeholder->setText(i18n("The screen is in a window of its own."));
        } else if (!m_running) {
            m_placeholder->setText(i18n("The virtual machine is not running."));
        } else if (!m_failure.isEmpty()) {
            m_placeholder->setText(m_failure + u"\n\n"_s + i18n("The virtual machine itself is not affected."));
        } else if (!m_hasDisplay) {
            m_placeholder->setText(i18n("The virtual machine has no display adapter. It speaks through its serial port, on the Serial Console tab."));
        } else {
            m_placeholder->setText(i18n("Waiting for the screen…"));
        }
        m_return->setVisible(m_elsewhere);
        m_stack->setCurrentWidget(m_empty);
    }
    // With a tablet the pointer becomes absolute once the guest's driver has started.
    if (!picture || m_console > 0 || m_tablet || !m_preferences.tabletHint || m_client->isPointerAbsolute()) {
        m_message->hide();
    } else if (m_message->isHidden()) {
        m_message->show();
    }
    Q_EMIT pictureChanged();
}

void ScreenTab::sendCombination(const QList<uint> &codes)
{
    if (m_client) {
        m_client->sendCombination(codes);
    }
}

QImage ScreenTab::picture() const
{
    return m_client ? m_client->image() : QImage();
}

void ScreenTab::focusScreen()
{
    m_screen->setFocus(Qt::OtherFocusReason);
}

QWidget *ScreenTab::screenWidget() const
{
    return m_screen;
}

void ScreenTab::setScaling(Scaling scaling)
{
    m_preferences.scaling = scaling;
    m_preferences.save(m_uuid, m_console);
    m_screen->setScaling(scaling);
}

void ScreenTab::setShortcutsToGuest(bool on)
{
    m_preferences.shortcutsToGuest = on;
    m_preferences.save(m_uuid, m_console);
    applyShortcuts();
}

void ScreenTab::setFollowWindow(bool on)
{
    m_preferences.followWindow = on;
    m_preferences.save(m_uuid, m_console);
    m_follower->setEnabled(on);
}

ClipboardMode ScreenTab::clipboard() const
{
    return ScreenPreferences::loadClipboard(m_uuid);
}

void ScreenTab::setClipboard(ClipboardMode mode)
{
    ScreenPreferences::saveClipboard(m_uuid, mode);
    if (m_clipboard) {
        m_clipboard->setMode(mode);
    }
    if (mode != ClipboardMode::Off) {
        if (const AgentState state = agentState(); state == AgentState::NoChannel) {
            showNotice(Hints::noAgentChannel());
        } else if (state == AgentState::Silent) {
            showNotice(Hints::agentIsSilent());
        }
    }
}

void ScreenTab::showNotice(const QString &text)
{
    m_notice->setText(text);
    placeNotice();
    m_notice->show();
    m_notice->raise();
    m_noticeTimer.start();
}

QStringList ScreenTab::filesOf(const QMimeData *data)
{
    QStringList files;
    const QList<QUrl> urls = data->urls();
    for (const QUrl &url : urls) {
        if (!url.isLocalFile()) {
            return {};
        }
        files.append(url.toLocalFile());
    }
    return files;
}

void ScreenTab::offerFiles(const QStringList &files)
{
    switch (agentState()) {
    case AgentState::None:
        return;
    case AgentState::NoChannel:
        showNotice(Hints::noAgentChannel());
        return;
    case AgentState::Silent:
        showNotice(Hints::agentIsSilent());
        return;
    case AgentState::Answers:
        break;
    }
    if (!m_clipboard->agent()->hasFiles()) {
        showNotice(i18n("The guest does not take files. That is switched off in the settings of its agent, or the user there has no folder for downloads."));
        return;
    }
    if (m_transfer != nullptr) {
        showNotice(i18n("Wait until the other files are sent."));
        return;
    }
    const Result<qint64> total = FileTransfer::check(files);
    if (!total) {
        showNotice(total.error().fullText());
        return;
    }
    const QString size = KFormat().formatByteSize(static_cast<double>(*total));
    const QString what = files.size() == 1 ? i18nc("name of a file, its size", "%1 (%2)", QFileInfo(files.constFirst()).fileName(), size)
                                           : i18ncp("number of files, their size", "%1 file (%2)", "%1 files (%2)", files.size(), size);
    Messages::ask(this,
                  i18nc("@title:window", "Send Files"),
                  i18n("Send %1 to %2?\nWhat you send ends up in the folder for downloads or on the desktop of the user who is logged in there.", what, m_name),
                  i18nc("@action:button", "Send"),
                  u"document-send"_s,
                  [this, files, total = *total, vm = m_uuid] {
                      // The question can stay open for a long time.
                      if (vm == m_uuid && agentState() == AgentState::Answers && m_transfer == nullptr) {
                          sendFiles(files, total);
                      }
                  });
}

void ScreenTab::sendFiles(const QStringList &files, qint64 total)
{
    m_transfer = new FileTransfer(m_clipboard->agent(), files, total, this);
    auto *progress = new QProgressDialog(this);
    progress->setObjectName("files"_L1);
    progress->setWindowTitle(i18nc("@title:window", "Send Files"));
    progress->setMinimumDuration(400);
    progress->setAutoReset(false);
    progress->setAutoClose(false);
    progress->setRange(0, 100);
    progress->setValue(0);
    connect(m_transfer, &FileTransfer::progressed, progress, [progress, vm = m_name](int percent, const QString &name) {
        progress->setLabelText(i18n("Sending %1 to %2…", name, vm));
        progress->setValue(percent);
    });
    connect(progress, &QProgressDialog::canceled, m_transfer, &FileTransfer::cancel);
    connect(m_transfer, &FileTransfer::finished, this, [this, transfer = m_transfer.data(), progress, count = files.size()](const Status &status) {
        progress->deleteLater();
        transfer->deleteLater();
        m_transfer = nullptr;
        if (status) {
            showNotice(i18np("The guest has the file.", "The guest has all %1 files.", count));
        } else if (status.error().code != ErrorCode::Cancelled) {
            Messages::showError(this, status.error());
        }
    });
    m_transfer->start();
}

void ScreenTab::placeNotice()
{
    constexpr int Widest = 640;
    constexpr int Distance = 24;
    const int wide = std::min(Widest, width() - Distance);
    const int high = m_notice->heightForWidth(wide);
    m_notice->setGeometry((width() - wide) / 2, height() - high - Distance, wide, high);
}

void ScreenTab::updateRoom()
{
    m_follower->setRoom(isVisible() ? (QSizeF(m_stack->size()) * devicePixelRatioF()).toSize() : QSize());
}

void ScreenTab::setFullScreen(bool on)
{
    m_fullScreen = on;
    applyShortcuts();
}

void ScreenTab::loadPreferences(const QUuid &vm)
{
    m_preferences = ScreenPreferences::load(vm, m_console);
    m_screen->setScaling(m_preferences.scaling);
    m_follower->setEnabled(m_preferences.followWindow);
    applyShortcuts();
}

void ScreenTab::applyShortcuts()
{
    m_screen->setShortcutsToGuest(m_fullScreen || m_preferences.shortcutsToGuest);
}

bool ScreenTab::isCaptured() const
{
    return m_screen->isCaptured();
}

void ScreenTab::setElsewhere(bool elsewhere)
{
    if (std::exchange(m_elsewhere, elsewhere) && !elsewhere) {
        // The user may have changed them in the other window.
        loadPreferences(m_uuid);
    }
}

void ScreenTab::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_client) {
        m_client->setListening(true);
    }
    updateRoom();
}

void ScreenTab::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    // Also when the window is minimized: a hidden screen costs nothing.
    if (m_client) {
        m_client->setListening(false);
    }
    updateRoom();
}

void ScreenTab::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_notice->isVisible()) {
        placeNotice();
    }
}

bool ScreenTab::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_stack && (event->type() == QEvent::Resize || event->type() == QEvent::DevicePixelRatioChange)) {
        updateRoom();
    }
    if (watched == m_screen && m_clipboard && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
        m_clipboard->setFocused(m_screen, event->type() == QEvent::FocusIn);
    }
    if (watched == m_screen && m_running && (event->type() == QEvent::DragEnter || event->type() == QEvent::Drop)) {
        auto *drop = static_cast<QDropEvent *>(event);
        const QStringList files = filesOf(drop->mimeData());
        if (files.isEmpty() || !drop->possibleActions().testFlag(Qt::CopyAction)) {
            return false;
        }
        // Never as a move, after which the file manager would delete them.
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        if (event->type() == QEvent::Drop) {
            // The other program waits until the drop is done.
            QMetaObject::invokeMethod(
                this,
                [this, files] {
                    offerFiles(files);
                },
                Qt::QueuedConnection);
        }
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace PlasmaVm
