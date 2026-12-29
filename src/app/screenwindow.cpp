// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "screenwindow.h"

#include "lifecycle/vmmonitor.h"
#include "screenbar.h"
#include "screenpreferences.h"
#include "screentab.h"
#include "screenwidget.h"

#include <KLocalizedString>

#include <QCloseEvent>
#include <QCursor>
#include <QLabel>
#include <QMouseEvent>
#include <QScreen>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int HideDelayMs = 700;
constexpr int FirstLookMs = 2500;
constexpr int HintMs = 6000;

} // namespace

ScreenWindow::ScreenWindow(const QUuid &vm, int console)
    : m_vm(vm)
    , m_console(console)
    , m_layout(new QVBoxLayout(this))
    , m_bar(new ScreenBar(this, console))
    , m_tab(new ScreenTab(this, console))
    , m_hint(new QLabel(this))
{
    setAttribute(Qt::WA_DeleteOnClose);
    // The application ends with its main window.
    setAttribute(Qt::WA_QuitOnClose, false);
    setWindowIcon(QIcon::fromTheme(u"video-display"_s));
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);
    m_layout->addWidget(m_bar);
    m_layout->addWidget(m_tab, 1);
    m_hint->setObjectName("fullscreenhint"_L1);
    m_hint->setText(i18n("Ctrl+Alt+F leaves full screen. For more, move the mouse to the middle of the top edge, or press Ctrl+Alt+G."));
    m_hint->setAutoFillBackground(true);
    m_hint->setMargin(12);
    m_hint->setFrameShape(QFrame::StyledPanel);
    m_hint->hide();
    m_hideTimer.setSingleShot(true);
    connect(&m_hideTimer, &QTimer::timeout, this, &ScreenWindow::hideBar);

    connect(m_bar, &ScreenBar::combinationChosen, m_tab, &ScreenTab::sendCombination);
    connect(m_bar, &ScreenBar::typeTextChosen, this, &ScreenWindow::typeTextRequested);
    connect(m_bar, &ScreenBar::scalingChosen, m_tab, &ScreenTab::setScaling);
    connect(m_bar, &ScreenBar::shortcutsToGuestChosen, m_tab, &ScreenTab::setShortcutsToGuest);
    connect(m_bar, &ScreenBar::clipboardChosen, m_tab, &ScreenTab::setClipboard);
    connect(m_bar, &ScreenBar::followWindowChosen, m_tab, &ScreenTab::setFollowWindow);
    connect(m_bar, &ScreenBar::muteChosen, this, &ScreenWindow::muteRequested);
    connect(m_bar, &ScreenBar::shutDownRequested, this, &ScreenWindow::shutDownRequested);
    connect(m_bar, &ScreenBar::fullScreenRequested, this, &ScreenWindow::toggleFullScreen);
    connect(m_bar, &ScreenBar::returnRequested, this, &QWidget::close);
    connect(m_tab, &ScreenTab::fullScreenRequested, this, &ScreenWindow::toggleFullScreen);
    connect(m_tab, &ScreenTab::tabletRequested, this, &ScreenWindow::tabletRequested);
    connect(m_tab, &ScreenTab::capturedChanged, this, &ScreenWindow::updateTitle);
    connect(m_tab, &ScreenTab::leaveRequested, this, [this] {
        showBar();
        m_bar->setFocus(Qt::ShortcutFocusReason);
    });
    connect(m_tab, &ScreenTab::pictureChanged, this, &ScreenWindow::updateBar);
    m_tab->screenWidget()->installEventFilter(this);
    m_bar->installEventFilter(this);
}

ScreenWindow::~ScreenWindow()
{
    m_tab->disconnect(this);
}

void ScreenWindow::updateBar()
{
    m_bar->setRunning(m_running, !m_tab->picture().isNull());
    m_bar->setScaling(m_tab->preferences().scaling);
    m_bar->setShortcutsToGuest(m_tab->preferences().shortcutsToGuest);
    m_bar->setFollowWindow(m_tab->preferences().followWindow);
    // Another window of the VM may have changed it.
    m_bar->setClipboard(m_tab->clipboard());
}

void ScreenWindow::setSound(bool available, bool muted)
{
    m_bar->setSound(available, muted);
}

void ScreenWindow::open()
{
    const QByteArray geometry = ScreenPreferences::load(m_vm, m_console).geometry;
    if (geometry.isEmpty() || !restoreGeometry(geometry)) {
        resize(1024, 800);
    }
    show();
    m_tab->focusScreen();
}

void ScreenWindow::openFullScreen(const QWidget *origin, bool andClose)
{
    if (isFullScreen()) {
        // Asked for twice, such as by a key that was held. What happens afterwards stays the same.
        m_tab->focusScreen();
        return;
    }
    m_closeAfterFullScreen = andClose;
    if (origin->screen() != nullptr) {
        setScreen(origin->screen());
        setGeometry(origin->screen()->geometry());
    }
    showFullScreen();
    m_tab->focusScreen();
}

void ScreenWindow::setVm(const VmEntry *entry, QmpSession *session)
{
    if (entry != nullptr && entry->vm.config) {
        const QString &name = entry->vm.config->name;
        m_name = m_console == 0 ? name : i18nc("@title:window %1 is a virtual machine", "%1, screen %2", name, m_console + 1);
    }
    const bool stopped = entry == nullptr || entry->state() == VmState::Stopped;
    m_running = entry != nullptr && entry->state() == VmState::Running;
    m_bar->setName(m_name);
    m_tab->setVm(entry, session);
    updateBar();
    updateTitle();
    if (stopped && m_console > 0) {
        // Its start gives the guest one screen again.
        close();
        return;
    }
    // SCR-14.
    if (stopped && isFullScreen()) {
        leaveFullScreen();
    }
}

void ScreenWindow::release()
{
    m_tab->release();
}

void ScreenWindow::toggleFullScreen()
{
    if (isFullScreen()) {
        leaveFullScreen();
    } else {
        m_closeAfterFullScreen = false;
        showFullScreen();
        m_tab->focusScreen();
    }
}

void ScreenWindow::leaveFullScreen()
{
    if (m_closeAfterFullScreen) {
        close();
        return;
    }
    showNormal();
}

void ScreenWindow::placeBar()
{
    const bool loose = isFullScreen();
    if (loose == m_barIsLoose) {
        return;
    }
    m_barIsLoose = loose;
    m_bar->setFullScreen(loose);
    m_tab->setFullScreen(loose);
    m_hideTimer.stop();
    if (loose) {
        m_layout->removeWidget(m_bar);
        showBar();
        m_hideTimer.start(FirstLookMs);
        if (!ScreenPreferences::knowsFullScreen()) {
            showHint();
        }
    } else {
        m_layout->insertWidget(0, m_bar);
        m_bar->show();
        m_hint->hide();
    }
}

void ScreenWindow::showBar()
{
    if (!m_barIsLoose) {
        return;
    }
    const QSize size = m_bar->sizeHint().boundedTo(QSize(width(), height()));
    m_bar->setGeometry((width() - size.width()) / 2, 0, size.width(), size.height());
    m_bar->show();
    m_bar->raise();
    m_hideTimer.start(HideDelayMs);
}

void ScreenWindow::hideBar()
{
    if (!m_barIsLoose) {
        return;
    }
    // Not underMouse(): that is still what it was before the bar moved.
    const bool pointed = m_bar->rect().contains(m_bar->mapFromGlobal(QCursor::pos()));
    if (m_bar->isMenuOpen() || pointed || m_bar->hasFocus()) {
        m_hideTimer.start(HideDelayMs);
        return;
    }
    m_bar->hide();
}

void ScreenWindow::showHint()
{
    m_hint->adjustSize();
    m_hint->move((width() - m_hint->width()) / 2, height() / 4);
    m_hint->show();
    m_hint->raise();
    QTimer::singleShot(HintMs, m_hint, &QWidget::hide);
    ScreenPreferences::setKnowsFullScreen();
}

void ScreenWindow::updateTitle()
{
    // SCR-20. The last part is the name of the application, added by Qt.
    setWindowTitle(m_tab->isCaptured() ? i18nc("@title:window %1 is a virtual machine", "%1 (Ctrl+Alt+G gives the mouse back)", m_name) : m_name);
}

void ScreenWindow::closeEvent(QCloseEvent *event)
{
    if (!isFullScreen()) {
        ScreenPreferences preferences = m_tab->preferences();
        preferences.geometry = saveGeometry();
        preferences.save(m_vm, m_console);
    }
    // Before the main window connects to the same screen.
    m_tab->release();
    Q_EMIT closing();
    QWidget::closeEvent(event);
}

void ScreenWindow::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
        // Also when the desktop did it.
        placeBar();
    }
}

void ScreenWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_barIsLoose && m_bar->isVisible()) {
        m_bar->move((width() - m_bar->width()) / 2, 0);
    }
    if (m_hint->isVisible()) {
        m_hint->move((width() - m_hint->width()) / 2, height() / 4);
    }
}

bool ScreenWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (m_barIsLoose && watched == m_tab->screenWidget() && event->type() == QEvent::MouseMove) {
        const QPointF position = m_tab->screenWidget()->mapTo(this, dynamic_cast<const QMouseEvent *>(event)->position());
        const bool middle = position.x() > width() / 3.0 && position.x() < width() * 2 / 3.0;
        if (position.y() < 2 && middle && !m_tab->isCaptured()) {
            showBar();
        }
    }
    if (m_barIsLoose && watched == m_bar && event->type() == QEvent::Leave) {
        m_hideTimer.start(HideDelayMs);
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace PlasmaVm
