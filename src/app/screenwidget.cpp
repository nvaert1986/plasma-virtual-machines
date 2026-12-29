// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "screenwidget.h"

#include "display/displayclient.h"
#include "inputcapture.h"
#include "keyboard/keycodes.h"

#include <QCursor>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <optional>

namespace PlasmaVm
{

namespace
{

constexpr int WheelStep = 120;

std::optional<MouseButton> guestButton(Qt::MouseButton button)
{
    switch (button) {
    case Qt::LeftButton:
        return MouseButton::Left;
    case Qt::MiddleButton:
        return MouseButton::Middle;
    case Qt::RightButton:
        return MouseButton::Right;
    case Qt::BackButton:
        return MouseButton::Side;
    case Qt::ForwardButton:
        return MouseButton::Extra;
    default:
        return std::nullopt;
    }
}

/// Ctrl+Alt with @p key.
bool isCombination(const QKeyEvent &event, Qt::Key key)
{
    return event.key() == key && event.modifiers() == (Qt::ControlModifier | Qt::AltModifier);
}

constexpr QSize SmallestSize(160, 120);

} // namespace

ScreenWidget::ScreenWidget(QWidget *parent)
    : QWidget(parent)
    , m_capture(new InputCapture(this))
{
    connect(m_capture, &InputCapture::moved, this, &ScreenWidget::sendMovement);
    connect(m_capture, &InputCapture::lost, this, [this] {
        setCursor(m_guestCursor);
        Q_EMIT capturedChanged(false);
    });
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    // Keys go to the guest by position; an input method would swallow them.
    setAttribute(Qt::WA_InputMethodEnabled, false);
    setMinimumSize(SmallestSize);
}

QSize ScreenWidget::sizeHint() const
{
    return {800, 600};
}

void ScreenWidget::setClient(DisplayClient *client)
{
    if (m_client) {
        m_client->releaseAll();
        m_client->disconnect(this);
    }
    setCaptured(false);
    m_client = client;
    m_wheel = {};
    m_guestCursor = QCursor();
    unsetCursor();
    if (client != nullptr) {
        connect(client, &DisplayClient::frameReplaced, this, [this] {
            updateMinimumSize();
            update();
        });
        connect(client, &DisplayClient::pointerModeChanged, this, [this] {
            // The other way of moving the mouse starts with a click.
            setCaptured(false);
        });
        connect(client, &DisplayClient::frameUpdated, this, &ScreenWidget::updateArea);
        connect(client, &DisplayClient::cursorChanged, this, &ScreenWidget::setGuestCursor);
    }
    updateMinimumSize();
    update();
}

void ScreenWidget::setScaling(Scaling scaling)
{
    m_scaling = scaling;
    updateMinimumSize();
    update();
}

void ScreenWidget::updateMinimumSize()
{
    QSize needed = SmallestSize;
    if (m_scaling == Scaling::RealSize && m_client) {
        const QSizeF picture = QSizeF(m_client->image().size()) / devicePixelRatioF();
        needed = needed.expandedTo({static_cast<int>(std::ceil(picture.width())), static_cast<int>(std::ceil(picture.height()))});
    }
    setMinimumSize(needed);
}

void ScreenWidget::setShortcutsToGuest(bool on)
{
    m_shortcutsToGuest = on;
    m_capture->setKeyboard(on && m_client && hasFocus());
}

bool ScreenWidget::isCaptured() const
{
    return m_capture->hasMouse();
}

void ScreenWidget::setCaptured(bool captured)
{
    if (captured == isCaptured()) {
        return;
    }
    m_movement = {};
    m_capture->setMouse(captured);
    if (isCaptured()) {
        setCursor(Qt::BlankCursor);
    } else {
        setCursor(m_guestCursor);
    }
    Q_EMIT capturedChanged(isCaptured());
}

void ScreenWidget::sendMovement(const QPointF &distance)
{
    if (!m_client || !isCaptured()) {
        return;
    }
    m_movement += distance;
    const QPoint whole(static_cast<int>(m_movement.x()), static_cast<int>(m_movement.y()));
    m_movement -= whole;
    m_client->moveRelative(whole);
}

QRectF ScreenWidget::pictureRect() const
{
    return place(m_scaling, m_client ? m_client->image().size() : QSize(), size(), devicePixelRatioF());
}

QRectF ScreenWidget::place(Scaling scaling, const QSize &image, const QSizeF &area, double ratio)
{
    if (image.isEmpty()) {
        return {};
    }
    // Counted in pixels of the monitor. Where the picture fits, and unless it has to fill the window,
    // one guest pixel covers a whole number of them, which keeps it sharp at every scale of the desktop.
    const QSizeF available = area * ratio;
    double factor = std::min(available.width() / image.width(), available.height() / image.height());
    switch (scaling) {
    case Scaling::ShrinkToFit:
        if (factor >= 1.0) {
            factor = std::min(std::floor(factor), std::max(1.0, std::floor(ratio)));
        }
        break;
    case Scaling::Fit:
        break;
    case Scaling::WholeSteps:
        if (factor >= 1.0) {
            factor = std::floor(factor);
        }
        break;
    case Scaling::RealSize:
        factor = 1.0;
        break;
    }
    const QSizeF scaled(std::round(image.width() * factor), std::round(image.height() * factor));
    const QPointF corner(std::floor((available.width() - scaled.width()) / 2), std::floor((available.height() - scaled.height()) / 2));
    return {corner / ratio, scaled / ratio};
}

QPoint ScreenWidget::toGuest(const QPointF &point) const
{
    const QRectF rect = pictureRect();
    if (rect.isEmpty()) {
        return {-1, -1};
    }
    const QSize image = m_client->image().size();
    const double x = (point.x() - rect.x()) * image.width() / rect.width();
    const double y = (point.y() - rect.y()) * image.height() / rect.height();
    return {static_cast<int>(std::clamp(std::floor(x), 0.0, image.width() - 1.0)), static_cast<int>(std::clamp(std::floor(y), 0.0, image.height() - 1.0))};
}

void ScreenWidget::updateArea(const QRect &guestArea)
{
    const QRectF rect = pictureRect();
    if (rect.isEmpty()) {
        return;
    }
    const QSize image = m_client->image().size();
    const double scaleX = rect.width() / image.width();
    const double scaleY = rect.height() / image.height();
    const QRectF area(rect.x() + guestArea.x() * scaleX, rect.y() + guestArea.y() * scaleY, guestArea.width() * scaleX, guestArea.height() * scaleY);
    // Smooth scaling mixes neighbouring pixels.
    const int margin = 2 + static_cast<int>(std::ceil(std::max(scaleX, scaleY)));
    update(area.toAlignedRect().adjusted(-margin, -margin, margin, margin));
}

void ScreenWidget::setGuestCursor(const QImage &cursor, const QPoint &hotSpot)
{
    m_guestCursor = cursor.isNull() ? QCursor(Qt::BlankCursor) : QCursor(QPixmap::fromImage(cursor), hotSpot.x(), hotSpot.y());
    if (!isCaptured()) {
        setCursor(m_guestCursor);
    }
}

void ScreenWidget::paintEvent(QPaintEvent *event)
{
    QPainter painter(this);
    painter.fillRect(event->rect(), Qt::black);
    const QRectF rect = pictureRect();
    if (rect.isEmpty()) {
        return;
    }
    const QImage image = m_client->image();
    // Whole steps stay sharp.
    const double factor = rect.width() * devicePixelRatioF() / image.width();
    painter.setRenderHint(QPainter::SmoothPixmapTransform, std::abs(factor - std::round(factor)) > 0.001);
    painter.drawImage(rect, image);
}

bool ScreenWidget::event(QEvent *event)
{
    if (event->type() == QEvent::ShortcutOverride) {
        // Claims the key before the application's shortcuts see it (SCR-4).
        event->accept();
        return true;
    }
    if (event->type() == QEvent::DevicePixelRatioChange) {
        updateMinimumSize();
    }
    return QWidget::event(event);
}

bool ScreenWidget::focusNextPrevChild(bool next)
{
    // Tab belongs to the guest. Without a guest it moves on as usual.
    return m_client ? false : QWidget::focusNextPrevChild(next);
}

void ScreenWidget::keyPressEvent(QKeyEvent *event)
{
    const bool leave = isCombination(*event, Qt::Key_G);
    if (leave || isCombination(*event, Qt::Key_F)) {
        if (m_client) {
            m_client->releaseAll();
        }
        if (event->isAutoRepeat()) {
            return;
        }
        if (leave) {
            setCaptured(false);
            Q_EMIT leaveRequested();
        } else {
            Q_EMIT fullScreenRequested();
        }
        return;
    }
    // Repeats are passed on: the emulated keyboard does not repeat by itself.
    if (const std::optional<uint> code = KeyCodes::linuxFromNative(event->nativeScanCode()); code && m_client) {
        m_client->pressKey(*code);
    }
}

void ScreenWidget::keyReleaseEvent(QKeyEvent *event)
{
    if (const std::optional<uint> code = KeyCodes::linuxFromNative(event->nativeScanCode()); code && m_client && !event->isAutoRepeat()) {
        m_client->releaseKey(*code);
    }
}

void ScreenWidget::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    m_capture->setKeyboard(m_shortcutsToGuest && m_client);
}

void ScreenWidget::focusOutEvent(QFocusEvent *event)
{
    setCaptured(false);
    m_capture->setKeyboard(false);
    if (m_client) {
        m_client->releaseAll();
    }
    QWidget::focusOutEvent(event);
}

void ScreenWidget::mouseMoveEvent(QMouseEvent *event)
{
    if (m_client) {
        m_client->movePointer(toGuest(event->position()));
    }
}

void ScreenWidget::mousePressEvent(QMouseEvent *event)
{
    const std::optional<MouseButton> button = guestButton(event->button());
    if (!m_client || !button) {
        return;
    }
    if (m_client->isPointerAbsolute()) {
        m_client->movePointer(toGuest(event->position()));
        m_client->pressButton(*button);
    } else if (isCaptured()) {
        m_client->pressButton(*button);
    } else {
        // This click only gives the mouse to the guest.
        setCaptured(true);
    }
}

void ScreenWidget::mouseReleaseEvent(QMouseEvent *event)
{
    if (const std::optional<MouseButton> button = guestButton(event->button()); m_client && button) {
        m_client->releaseButton(*button);
    }
}

void ScreenWidget::wheelEvent(QWheelEvent *event)
{
    event->accept();
    if (!m_client || (!m_client->isPointerAbsolute() && !isCaptured())) {
        return;
    }
    m_wheel += event->angleDelta();
    const auto turn = [this](int &rest, MouseButton positive, MouseButton negative) {
        while (std::abs(rest) >= WheelStep) {
            const MouseButton button = rest > 0 ? positive : negative;
            m_client->pressButton(button);
            m_client->releaseButton(button);
            rest -= rest > 0 ? WheelStep : -WheelStep;
        }
    };
    turn(m_wheel.ry(), MouseButton::WheelUp, MouseButton::WheelDown);
    turn(m_wheel.rx(), MouseButton::WheelLeft, MouseButton::WheelRight);
}

} // namespace PlasmaVm
