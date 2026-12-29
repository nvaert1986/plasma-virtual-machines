// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "manage/networkmap.h"

#include <QGraphicsView>
#include <QHash>
#include <QImage>

namespace PlasmaVm
{

/// How a VM looks in the drawing now.
struct MapState {
    QString text;
    QString icon;
    bool isRunning = false;
    /// Cards whose traffic is captured.
    QStringList captured;

    friend bool operator==(const MapState &, const MapState &) = default;
};

/// Draws the virtual machines and their networks (MAP-1). With the keyboard: the arrows go from one thing to the
/// next, Enter opens its menu, and Ctrl with an arrow moves it.
class NetworkMapView : public QGraphicsView
{
    Q_OBJECT

public:
    explicit NetworkMapView(QWidget *parent = nullptr);

    void setMap(const NetworkMap &map, const QHash<QUuid, MapState> &states, const QHash<QString, QPointF> &places);
    /// All present places, for the file.
    [[nodiscard]] QHash<QString, QPointF> places() const;
    void fit();
    void zoom(double factor);
    /// The whole drawing, whatever part of it is visible.
    [[nodiscard]] QImage picture() const;

    /// For tests and for the keyboard: the thing with this key gets the focus.
    bool select(const QString &key);
    [[nodiscard]] static QString keyOfCard(const QUuid &vm, const QString &nic);

Q_SIGNALS:
    void machineOpened(const QUuid &vm);
    void machineMenuRequested(const QUuid &vm, const QPoint &position);
    void cardMenuRequested(const QUuid &vm, const QString &nic, const QPoint &position);
    /// The user dragged the plug of a VM to a network (MAP-3).
    void connectRequested(const QUuid &vm, const QString &network);
    void placesChanged();
    /// The user no longer holds anything. Changes that came meanwhile can be shown.
    void letGo();

protected:
    void contextMenuEvent(QContextMenuEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    /// Asks for the menu of @p item, at @p position on the screen.
    void openMenu(const QGraphicsItem *item, const QPoint &position);
    void step(int by);
    [[nodiscard]] QUuid machineOf(const QGraphicsItem *item) const;

    NetworkMap m_map;
    QHash<QUuid, MapState> m_states;
    /// While a plug is dragged.
    QUuid m_plug;
    QGraphicsLineItem *m_rubber = nullptr;
    QHash<QString, QPointF> m_before;
    /// The user chose what is visible. Until then everything is.
    bool m_isTouched = false;
};

} // namespace PlasmaVm
