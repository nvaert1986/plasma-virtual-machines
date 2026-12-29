// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QObject>
#include <QPointF>

#include <memory>

class QWidget;

namespace PlasmaVm
{

/// Gives the keyboard or the mouse of the computer to one widget, through the Wayland protocols for
/// it (SCR-18, SCR-21). Without them, as on X11, nothing can be captured.
class InputCapture : public QObject
{
    Q_OBJECT

public:
    explicit InputCapture(QWidget *widget);
    ~InputCapture() override;

    [[nodiscard]] static bool canCaptureKeyboard();
    [[nodiscard]] static bool canCaptureMouse();

    /// Shortcuts of the desktop go to the window of the widget, for as long as it has the focus.
    void setKeyboard(bool captured);
    [[nodiscard]] bool hasKeyboard() const;

    /// The pointer stays where it is; its movements come with moved().
    void setMouse(bool captured);
    [[nodiscard]] bool hasMouse() const;

Q_SIGNALS:
    /// A movement, without the acceleration of the desktop.
    /// The compositor ended, and with it what was captured.
    void lost();
    void moved(const QPointF &distance);

private Q_SLOTS:
    void onManagerChanged();

private:
    struct Private;
    std::unique_ptr<Private> d;
    QWidget *m_widget;
};

} // namespace PlasmaVm
