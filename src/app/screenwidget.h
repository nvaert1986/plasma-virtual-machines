// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "screenpreferences.h"

#include <QCursor>
#include <QImage>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QWidget>

namespace PlasmaVm
{

class DisplayClient;
class InputCapture;

/// Shows the guest's screen and passes keyboard and mouse to the guest.
class ScreenWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ScreenWidget(QWidget *parent = nullptr);

    /// Null for no screen. The client must outlive its use here.
    void setClient(DisplayClient *client);

    /// Where a picture of @p image pixels is drawn in @p area, on a monitor with @p ratio pixels for
    /// each point of the desktop (SCR-15).
    [[nodiscard]] static QRectF place(Scaling scaling, const QSize &image, const QSizeF &area, double ratio);
    /// Where the picture is drawn, in widget coordinates (SCR-3).
    [[nodiscard]] QRectF pictureRect() const;
    /// The guest pixel under a point of the widget; the nearest one outside the picture.
    [[nodiscard]] QPoint toGuest(const QPointF &point) const;

    [[nodiscard]] QSize sizeHint() const override;

    void setScaling(Scaling scaling);
    /// Shortcuts of the desktop go to the guest while the widget has the focus (SCR-18).
    void setShortcutsToGuest(bool on);
    /// The mouse belongs to the guest (SCR-21).
    [[nodiscard]] bool isCaptured() const;

Q_SIGNALS:
    /// The user pressed the combination that takes the keyboard back (Ctrl+Alt+G).
    void leaveRequested();
    /// The user pressed the combination for full screen (Ctrl+Alt+F).
    void fullScreenRequested();
    void capturedChanged(bool captured);

protected:
    bool event(QEvent *event) override;
    bool focusNextPrevChild(bool next) override;
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    void updateArea(const QRect &guestArea);
    /// With the real size of the guest the widget can need more room than there is.
    void updateMinimumSize();
    void setCaptured(bool captured);
    void sendMovement(const QPointF &distance);
    void setGuestCursor(const QImage &cursor, const QPoint &hotSpot);

    QPointer<DisplayClient> m_client;
    /// Wheel movement that did not make a full step yet.
    QPoint m_wheel;
    /// Movement of less than a whole step.
    QPointF m_movement;
    QCursor m_guestCursor;
    InputCapture *m_capture;
    Scaling m_scaling = Scaling::ShrinkToFit;
    bool m_shortcutsToGuest = false;
};

} // namespace PlasmaVm
