// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "networkmapview.h"

#include <KColorScheme>
#include <KLocalizedString>

#include <QContextMenuEvent>
#include <QGraphicsItem>
#include <QIcon>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr QSizeF NodeSize(176, 66);
constexpr double PlugRadius = 7;
constexpr double Round = 6;
constexpr double Margin = 40;
constexpr int KeyRole = 0;

/// A VM or a network.
class NodeItem : public QGraphicsItem
{
public:
    enum {
        Type = UserType + 1
    };

    NodeItem(const QString &key, bool isMachine)
        : m_isMachine(isMachine)
    {
        setData(KeyRole, key);
        setFlags(ItemIsMovable | ItemIsFocusable | ItemIsSelectable | ItemSendsScenePositionChanges);
        setZValue(1);
    }

    int type() const override
    {
        return Type;
    }
    QRectF boundingRect() const override
    {
        return QRectF(-NodeSize.width() / 2, -NodeSize.height() / 2, NodeSize.width(), NodeSize.height() + PlugRadius).adjusted(-2, -2, 2, 2);
    }
    bool isMachine() const
    {
        return m_isMachine;
    }
    bool isOnPlug(QPointF scenePoint) const
    {
        const QPointF distance = mapFromScene(scenePoint) - plug();
        return m_isMachine && std::hypot(distance.x(), distance.y()) <= PlugRadius + 3;
    }
    static QPointF plug()
    {
        return {0, NodeSize.height() / 2};
    }

    void paint(QPainter *painter, const QStyleOptionGraphicsItem * /*option*/, QWidget *widget) override
    {
        const QPalette palette = widget != nullptr ? widget->palette() : QPalette();
        const QRectF box(-NodeSize.width() / 2, -NodeSize.height() / 2, NodeSize.width(), NodeSize.height());
        painter->setRenderHint(QPainter::Antialiasing);
        const QColor frame = isSelected() ? palette.color(QPalette::Highlight) : palette.color(QPalette::Mid);
        painter->setPen(QPen(frame, isSelected() ? 2.5 : 1));
        painter->setBrush(palette.color(m_isMachine ? QPalette::Base : QPalette::AlternateBase));
        painter->drawRoundedRect(box, m_isMachine ? Round : NodeSize.height() / 2, m_isMachine ? Round : NodeSize.height() / 2);
        if (m_isMachine) {
            // The text says it as well.
            painter->setPen(Qt::NoPen);
            painter->setBrush(m_isOn ? KColorScheme(QPalette::Active).foreground(KColorScheme::PositiveText).color() : palette.color(QPalette::Mid));
            painter->drawRoundedRect(QRectF(box.left(), box.top(), 5, box.height()), 2, 2);
            painter->setPen(QPen(frame, 1));
            painter->setBrush(palette.color(QPalette::Button));
            painter->drawEllipse(plug(), PlugRadius, PlugRadius);
        }
        const double left = box.left() + (m_isMachine ? 14 : 24);
        QIcon::fromTheme(m_icon).paint(painter, QRectF(left, -11, 22, 22).toRect());
        const QRectF text(left + 30, box.top() + 6, box.right() - left - 30 - (m_isMachine ? 6 : 20), box.height() - 12);
        painter->setPen(palette.color(QPalette::Text));
        QFont font = painter->font();
        font.setBold(true);
        painter->setFont(font);
        const QFontMetricsF bold(font);
        painter->drawText(QRectF(text.left(), text.top(), text.width(), text.height() / 2),
                          Qt::AlignLeft | Qt::AlignBottom | Qt::TextSingleLine,
                          bold.elidedText(m_title, Qt::ElideRight, text.width()));
        font.setBold(false);
        font.setPointSizeF(font.pointSizeF() * 0.85);
        painter->setFont(font);
        painter->drawText(QRectF(text.left(), text.center().y() + 1, text.width(), text.height() / 2),
                          Qt::AlignLeft | Qt::AlignTop | Qt::TextSingleLine,
                          QFontMetricsF(font).elidedText(m_text, Qt::ElideRight, text.width()));
    }

    void show(const QString &title, const QString &text, const QString &icon, bool isOn)
    {
        m_title = title;
        m_text = text;
        m_icon = icon;
        m_isOn = isOn;
        setToolTip(QString(title + u'\n' + text).toHtmlEscaped().replace(u'\n', u"<br>"_s));
        update();
    }

private:
    QString m_title;
    QString m_text;
    QString m_icon;
    bool m_isMachine;
    bool m_isOn = false;
};

/// The card of a VM: a line to its network.
class CardItem : public QGraphicsItem
{
public:
    enum {
        Type = UserType + 2
    };

    CardItem(NodeItem *machine, NodeItem *network, const NetworkMap::Card &card, bool captured, double bend)
        : m_machine(machine)
        , m_network(network)
        , m_card(card)
        , m_bend(bend)
        // The texts of lines next to each other are not on the same height.
        , m_labelAt(std::clamp(0.5 + (bend / 260), 0.2, 0.8))
        , m_isCaptured(captured)
    {
        setData(KeyRole, NetworkMapView::keyOfCard(card.vm, card.id));
        setFlags(ItemIsFocusable | ItemIsSelectable);
        setToolTip(lines().join(u'\n').toHtmlEscaped().replace(u'\n', u"<br>"_s));
    }

    int type() const override
    {
        return Type;
    }
    const NetworkMap::Card &card() const
    {
        return m_card;
    }
    QRectF boundingRect() const override
    {
        return line().boundingRect().united(labelBox(QFontMetricsF(QFont()))).adjusted(-30, -12, 30, 12);
    }
    QPainterPath shape() const override
    {
        QPainterPathStroker stroker;
        stroker.setWidth(12);
        QPainterPath path = stroker.createStroke(line());
        path.addRect(labelBox(QFontMetricsF(QFont())));
        return path;
    }
    void paint(QPainter *painter, const QStyleOptionGraphicsItem * /*option*/, QWidget *widget) override
    {
        const QPalette palette = widget != nullptr ? widget->palette() : QPalette();
        const KColorScheme scheme(QPalette::Active);
        QColor color = palette.color(QPalette::Text);
        color.setAlphaF(0.65F);
        if (m_isCaptured) {
            color = scheme.foreground(KColorScheme::NegativeText).color();
        } else if (m_card.isBad) {
            color = scheme.foreground(KColorScheme::NeutralText).color();
        }
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(isSelected() ? palette.color(QPalette::Highlight) : color, isSelected() ? 3.5 : 2, m_card.cable ? Qt::SolidLine : Qt::DotLine));
        painter->drawPath(line());

        QFont font = painter->font();
        font.setPointSizeF(font.pointSizeF() * 0.85);
        painter->setFont(font);
        const QRectF box = labelBox(QFontMetricsF(font));
        QColor back = palette.color(QPalette::Window);
        back.setAlphaF(0.92F);
        painter->fillRect(box, back);
        painter->setPen(palette.color(QPalette::Text));
        painter->drawText(box, Qt::AlignCenter, lines().join(u'\n'));
    }

    QPointF middle() const
    {
        return line().pointAtPercent(m_labelAt);
    }
    void follow()
    {
        prepareGeometryChange();
    }

private:
    QStringList lines() const
    {
        QStringList lines{m_card.id};
        if (const QString port = NetworkMap::portText(m_card.port); !port.isEmpty()) {
            lines.first() += u", "_s + port;
        }
        if (!m_card.cable) {
            lines.append(i18nc("network card in the drawing", "unplugged"));
        }
        if (m_card.isBad) {
            lines.append(i18nc("network card in the drawing", "bad cable"));
        }
        if (m_isCaptured) {
            lines.append(i18nc("network card in the drawing", "captured"));
        }
        return lines;
    }
    QPainterPath line() const
    {
        const QPointF from = m_machine->pos();
        const QPointF to = m_network->pos();
        const QPointF along = to - from;
        const double length = std::max(1.0, std::hypot(along.x(), along.y()));
        const QPointF aside(-along.y() / length, along.x() / length);
        QPainterPath path(from);
        path.quadTo(((from + to) / 2) + (aside * m_bend * 2), to);
        return path;
    }
    QRectF labelBox(const QFontMetricsF &metrics) const
    {
        const QStringList texts = lines();
        double width = 0;
        for (const QString &text : texts) {
            width = std::max(width, metrics.horizontalAdvance(text));
        }
        const QSizeF size(width + 8, (metrics.height() * static_cast<double>(texts.size())) + 2);
        QRectF box(QPointF(), size);
        box.moveCenter(middle());
        return box;
    }

    NodeItem *m_machine;
    NodeItem *m_network;
    NetworkMap::Card m_card;
    double m_bend;
    double m_labelAt;
    bool m_isCaptured;
};

QString networkTitle(const NetworkMap::Network &network)
{
    return network.kind == NetworkMap::Kind::Nat ? i18nc("a network in the drawing", "NAT") : network.name;
}

QString networkText(const NetworkMap::Network &network)
{
    switch (network.kind) {
    case NetworkMap::Kind::Nat:
        return i18nc("NAT in the drawing", "Each on its own");
    case NetworkMap::Kind::Bridge:
        return i18nc("a network in the drawing", "Bridge");
    case NetworkMap::Kind::Internal:
        break;
    }
    const QString vlans = network.vlans.isEmpty() ? QString() : i18nc("a list of VLANs", "VLAN %1", network.vlans.join(u", "_s));
    if (network.hostInterfaces.isEmpty()) {
        return vlans.isEmpty() ? i18nc("a network in the drawing", "Internal") : vlans;
    }
    const QString host = i18nc("a network in the drawing, %1 is an interface", "With this computer (%1)", network.hostInterfaces.join(u", "_s));
    return vlans.isEmpty() ? host : u"%1, %2"_s.arg(host, vlans);
}

QString networkIcon(NetworkMap::Kind kind)
{
    return kind == NetworkMap::Kind::Nat ? u"globe"_s : kind == NetworkMap::Kind::Bridge ? u"network-wired"_s : u"network-workgroup"_s;
}

NodeItem *nodeAt(const QGraphicsScene *scene, const QString &key)
{
    const QList<QGraphicsItem *> items = scene->items();
    for (QGraphicsItem *item : items) {
        if (auto *node = qgraphicsitem_cast<NodeItem *>(item); node != nullptr && node->data(KeyRole).toString() == key) {
            return node;
        }
    }
    return nullptr;
}

void followNodes(const QGraphicsScene *scene)
{
    const QList<QGraphicsItem *> items = scene->items();
    for (QGraphicsItem *item : items) {
        if (auto *card = qgraphicsitem_cast<CardItem *>(item)) {
            card->follow();
        }
    }
}

} // namespace

QString NetworkMapView::keyOfCard(const QUuid &vm, const QString &nic)
{
    return NetworkMap::keyOf(vm) + u'/' + nic;
}

NetworkMapView::NetworkMapView(QWidget *parent)
    : QGraphicsView(parent)
{
    setScene(new QGraphicsScene(this));
    setObjectName("map"_L1);
    setAccessibleName(i18nc("@label", "Drawing of the network"));
    setAccessibleDescription(i18n("The list shows the same as text."));
    setFrameShape(QFrame::NoFrame);
    setBackgroundRole(QPalette::Window);
    setBackgroundBrush(palette().color(QPalette::Window));
    setDragMode(QGraphicsView::ScrollHandDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    setMouseTracking(true);
}

void NetworkMapView::setMap(const NetworkMap &map, const QHash<QUuid, MapState> &states, const QHash<QString, QPointF> &places)
{
    // Not under the hand of the user. The next change shows it.
    if (m_rubber != nullptr || scene()->mouseGrabberItem() != nullptr || (m_map == map && m_states == states && places == this->places())) {
        return;
    }
    const QGraphicsItem *selected = scene()->selectedItems().value(0);
    const QString key = selected != nullptr ? selected->data(KeyRole).toString() : QString();
    m_map = map;
    m_states = states;
    scene()->clear();
    const QHash<QString, QPointF> proposed = map.arrange();
    const auto place = [&](NodeItem *node, const QString &name) {
        QPointF position = places.value(name, proposed.value(name));
        // Something new does not land on what the user put there.
        const auto isTaken = [&places](QPointF point) {
            return std::ranges::any_of(places, [&point](QPointF other) {
                return std::abs(other.x() - point.x()) < NodeSize.width() && std::abs(other.y() - point.y()) < NodeSize.height() + PlugRadius;
            });
        };
        while (!places.contains(name) && isTaken(position) && position.y() < MapPlaces::Furthest) {
            position.ry() += NodeSize.height() + Margin;
        }
        node->setPos(position);
        scene()->addItem(node);
    };
    QHash<QUuid, int> loose;
    for (const NetworkMap::Card &card : map.cards) {
        if (card.network.isEmpty()) {
            ++loose[card.vm];
        }
    }
    for (const NetworkMap::Machine &machine : map.machines) {
        const QString name = NetworkMap::keyOf(machine.uuid);
        auto *node = new NodeItem(name, true);
        const MapState state = states.value(machine.uuid);
        const int notConnected = loose.value(machine.uuid);
        node->show(machine.name,
                   notConnected == 0
                       ? state.text
                       : i18ncp("%2 is the state of a virtual machine", "%2, 1 card not connected", "%2, %1 cards not connected", notConnected, state.text),
                   state.icon,
                   state.isRunning);
        place(node, name);
    }
    for (const NetworkMap::Network &network : map.networks) {
        auto *node = new NodeItem(network.key, false);
        node->show(networkTitle(network), networkText(network), networkIcon(network.kind), false);
        place(node, network.key);
    }
    for (const NetworkMap::Machine &machine : map.machines) {
        // Cards of one VM in one network get lines next to each other.
        QHash<QString, QList<NetworkMap::Card>> together;
        for (const NetworkMap::Card &card : map.cards) {
            if (card.vm == machine.uuid && !card.network.isEmpty()) {
                together[card.network].append(card);
            }
        }
        for (const auto &[network, cards] : together.asKeyValueRange()) {
            for (qsizetype i = 0; i < cards.size(); ++i) {
                const double bend = (static_cast<double>(i) - (static_cast<double>(cards.size() - 1) / 2)) * 46;
                scene()->addItem(new CardItem(nodeAt(scene(), NetworkMap::keyOf(machine.uuid)),
                                              nodeAt(scene(), network),
                                              cards.at(i),
                                              states.value(machine.uuid).captured.contains(cards.at(i).id),
                                              bend));
            }
        }
    }
    scene()->setSceneRect(scene()->itemsBoundingRect().adjusted(-Margin, -Margin, Margin, Margin));
    if (!key.isEmpty()) {
        select(key);
    }
}

QHash<QString, QPointF> NetworkMapView::places() const
{
    QHash<QString, QPointF> places;
    const QList<QGraphicsItem *> items = scene()->items();
    for (const QGraphicsItem *item : items) {
        if (item->type() == NodeItem::Type) {
            places.insert(item->data(KeyRole).toString(), item->pos());
        }
    }
    return places;
}

void NetworkMapView::resizeEvent(QResizeEvent *event)
{
    QGraphicsView::resizeEvent(event);
    if (!m_isTouched && isVisible()) {
        fit();
    }
}

void NetworkMapView::fit()
{
    scene()->setSceneRect(scene()->itemsBoundingRect().adjusted(-Margin, -Margin, Margin, Margin));
    fitInView(sceneRect(), Qt::KeepAspectRatio);
    // A few things need no magnifying glass.
    if (transform().m11() > 1) {
        resetTransform();
        centerOn(sceneRect().center());
    }
}

void NetworkMapView::zoom(double factor)
{
    const double next = transform().m11() * factor;
    if (next >= 0.1 && next <= 4) {
        m_isTouched = true;
        scale(factor, factor);
    }
}

QImage NetworkMapView::picture() const
{
    const QRectF area = scene()->itemsBoundingRect().adjusted(-Margin, -Margin, Margin, Margin);
    // Sharp enough to print, and never larger than a picture can be.
    const double factor = std::min(2.0, 16000 / std::max(area.width(), area.height()));
    QImage image((area.size() * factor).toSize(), QImage::Format_ARGB32_Premultiplied);
    image.fill(palette().color(QPalette::Window));
    QPainter painter(&image);
    scene()->render(&painter, QRectF(), area);
    return image;
}

bool NetworkMapView::select(const QString &key)
{
    const QList<QGraphicsItem *> items = scene()->items();
    for (QGraphicsItem *item : items) {
        if (item->data(KeyRole).toString() == key) {
            scene()->clearSelection();
            item->setSelected(true);
            item->setFocus();
            return true;
        }
    }
    return false;
}

QUuid NetworkMapView::machineOf(const QGraphicsItem *item) const
{
    const auto *node = qgraphicsitem_cast<const NodeItem *>(item);
    if (node == nullptr || !node->isMachine()) {
        return {};
    }
    const auto machine = std::ranges::find(m_map.machines, node->data(KeyRole).toString(), [](const NetworkMap::Machine &one) {
        return NetworkMap::keyOf(one.uuid);
    });
    return machine != m_map.machines.end() ? machine->uuid : QUuid();
}

void NetworkMapView::openMenu(const QGraphicsItem *item, const QPoint &position)
{
    if (const auto *card = qgraphicsitem_cast<const CardItem *>(item)) {
        Q_EMIT cardMenuRequested(card->card().vm, card->card().id, position);
    } else if (const QUuid vm = machineOf(item); !vm.isNull()) {
        Q_EMIT machineMenuRequested(vm, position);
    }
}

void NetworkMapView::contextMenuEvent(QContextMenuEvent *event)
{
    if (QGraphicsItem *item = itemAt(event->pos())) {
        select(item->data(KeyRole).toString());
        openMenu(item, event->globalPos());
    }
}

void NetworkMapView::step(int by)
{
    QStringList order;
    for (const NetworkMap::Machine &machine : std::as_const(m_map.machines)) {
        order.append(NetworkMap::keyOf(machine.uuid));
        for (const NetworkMap::Card &card : std::as_const(m_map.cards)) {
            if (card.vm == machine.uuid && !card.network.isEmpty()) {
                order.append(keyOfCard(card.vm, card.id));
            }
        }
    }
    std::ranges::transform(std::as_const(m_map.networks), std::back_inserter(order), &NetworkMap::Network::key);
    if (order.isEmpty()) {
        return;
    }
    const QGraphicsItem *selected = scene()->selectedItems().value(0);
    const qsizetype present = selected != nullptr ? order.indexOf(selected->data(KeyRole).toString()) : -1;
    const qsizetype next = present < 0 ? (by > 0 ? 0 : order.size() - 1) : (present + by + order.size()) % order.size();
    if (select(order.at(next))) {
        ensureVisible(scene()->selectedItems().constFirst());
    }
}

void NetworkMapView::keyPressEvent(QKeyEvent *event)
{
    QGraphicsItem *selected = scene()->selectedItems().value(0);
    const QHash<int, QPointF> directions{{Qt::Key_Left, {-10, 0}}, {Qt::Key_Right, {10, 0}}, {Qt::Key_Up, {0, -10}}, {Qt::Key_Down, {0, 10}}};
    if (const QPointF direction = directions.value(event->key()); !direction.isNull()) {
        if (!event->modifiers().testFlag(Qt::ControlModifier)) {
            step(direction.x() + direction.y() > 0 ? 1 : -1);
        } else if (selected != nullptr && selected->type() == NodeItem::Type) {
            followNodes(scene());
            selected->moveBy(direction.x(), direction.y());
            Q_EMIT placesChanged();
        }
        return;
    }
    if (selected != nullptr && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Menu)) {
        const auto *card = qgraphicsitem_cast<const CardItem *>(selected);
        const QPointF where = card != nullptr ? card->middle() : selected->pos();
        openMenu(selected, viewport()->mapToGlobal(mapFromScene(where)));
        return;
    }
    if (event->key() == Qt::Key_Plus || event->key() == Qt::Key_Minus) {
        zoom(event->key() == Qt::Key_Plus ? 1.2 : 1 / 1.2);
        return;
    }
    QGraphicsView::keyPressEvent(event);
}

void NetworkMapView::mousePressEvent(QMouseEvent *event)
{
    m_before = places();
    const QPointF point = mapToScene(event->pos());
    if (const auto *node = qgraphicsitem_cast<NodeItem *>(itemAt(event->pos()));
        node != nullptr && event->button() == Qt::LeftButton && node->isOnPlug(point)) {
        m_plug = machineOf(node);
        m_rubber = scene()->addLine(QLineF(node->mapToScene(NodeItem::plug()), point), QPen(palette().color(QPalette::Highlight), 2.5, Qt::DashLine));
        m_rubber->setZValue(2);
        return;
    }
    QGraphicsView::mousePressEvent(event);
}

void NetworkMapView::mouseMoveEvent(QMouseEvent *event)
{
    if (m_rubber != nullptr) {
        m_rubber->setLine(QLineF(m_rubber->line().p1(), mapToScene(event->pos())));
        return;
    }
    if (event->buttons() == Qt::NoButton) {
        const auto *node = qgraphicsitem_cast<NodeItem *>(itemAt(event->pos()));
        viewport()->setCursor(node != nullptr && node->isOnPlug(mapToScene(event->pos())) ? Qt::CrossCursor
                                  : node != nullptr                                       ? Qt::SizeAllCursor
                                                                                          : Qt::ArrowCursor);
    } else {
        followNodes(scene());
    }
    QGraphicsView::mouseMoveEvent(event);
}

void NetworkMapView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_rubber != nullptr) {
        delete std::exchange(m_rubber, nullptr);
        const auto *node = qgraphicsitem_cast<NodeItem *>(itemAt(event->pos()));
        if (node != nullptr && !node->isMachine()) {
            Q_EMIT connectRequested(m_plug, node->data(KeyRole).toString());
        }
        Q_EMIT letGo();
        return;
    }
    QGraphicsView::mouseReleaseEvent(event);
    if (m_before != places()) {
        scene()->setSceneRect(scene()->sceneRect().united(scene()->itemsBoundingRect().adjusted(-Margin, -Margin, Margin, Margin)));
        Q_EMIT placesChanged();
    }
    Q_EMIT letGo();
}

void NetworkMapView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (const QUuid vm = machineOf(itemAt(event->pos())); !vm.isNull()) {
        Q_EMIT machineOpened(vm);
    }
}

void NetworkMapView::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        zoom(event->angleDelta().y() > 0 ? 1.15 : 1 / 1.15);
        return;
    }
    QGraphicsView::wheelEvent(event);
}

} // namespace PlasmaVm
