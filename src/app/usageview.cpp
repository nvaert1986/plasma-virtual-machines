// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "usageview.h"

#include "qmp/qmpsession.h"
#include "util/background.h"

#include <KFormat>
#include <KLocalizedString>

#include <QGridLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <span>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int GraphHeight = 62;
constexpr int KeyWidth = 12;
constexpr double LineWidth = 2;
/// A longer pause is a gap in the line, not a line across it.
constexpr qint64 LongestStepMs = 3LL * UsageView::IntervalMs;

bool isDark(const QPalette &palette)
{
    return palette.color(QPalette::Base).lightness() < 128;
}

/// Two hues that also differ for people who are colour blind, chosen for each background.
QColor lineColor(const QPalette &palette, int line)
{
    static constexpr std::array Light{qRgb(0x25, 0x7d, 0xe0), qRgb(0xf4, 0x72, 0x30)};
    static constexpr std::array Dark{qRgb(0x33, 0x8c, 0xed), qRgb(0xe7, 0x66, 0x24)};
    return QColor::fromRgb((isDark(palette) ? Dark : Light).at(static_cast<std::size_t>(line)));
}

QColor mixed(const QColor &one, const QColor &other, double part)
{
    const auto mix = [part](int a, int b) {
        return static_cast<int>(std::lround((a * (1 - part)) + (b * part)));
    };
    return {mix(one.red(), other.red()), mix(one.green(), other.green()), mix(one.blue(), other.blue())};
}

/// 1, 2 or 5 with zeros, in steps of 1024.
double niceTop(double value)
{
    constexpr double Kibi = 1024;
    double unit = Kibi;
    while (value > unit * Kibi) {
        unit *= Kibi;
    }
    for (const double step : {1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0}) {
        if (value <= unit * step) {
            return unit * step;
        }
    }
    return unit * Kibi;
}

} // namespace

UsageGraph::UsageGraph(const QString &title, Unit unit, QStringList names, QWidget *parent)
    : QWidget(parent)
    , m_title(title)
    , m_unit(unit)
    , m_names(std::move(names))
{
    setMouseTracking(true);
    setAccessibleName(title);
    QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setSizePolicy(policy);
}

void UsageGraph::setMaximum(double maximum)
{
    m_maximum = maximum;
    QWidget::update();
}

void UsageGraph::setValues(const QList<Value> &values)
{
    m_values = values;
    describe();
    QWidget::update();
}

void UsageGraph::setEmptyText(const QString &text)
{
    m_emptyText = text;
    describe();
    QWidget::update();
}

void UsageGraph::describe()
{
    QStringList now;
    if (!m_values.isEmpty()) {
        const std::span lines(m_values.constLast().lines);
        for (qsizetype line = 0; line < std::max<qsizetype>(m_names.size(), 1); ++line) {
            if (const std::optional<double> value = lines[static_cast<std::size_t>(line)]) {
                now.append(m_names.isEmpty() ? text(*value) : i18nc("name of a line in a graph, its value", "%1 %2", m_names.at(line), text(*value)));
            }
        }
    }
    setAccessibleDescription(now.isEmpty() ? m_emptyText : now.join(u", "_s));
}

QSize UsageGraph::sizeHint() const
{
    return {fontMetrics().averageCharWidth() * 42, (fontMetrics().height() * 2) + GraphHeight + 8};
}

QSize UsageGraph::minimumSizeHint() const
{
    return {fontMetrics().averageCharWidth() * 30, sizeHint().height()};
}

QRectF UsageGraph::plot() const
{
    const double head = (fontMetrics().height() * 2) + 6;
    return QRectF(rect()).adjusted(0.5, head + 0.5, -0.5, -0.5);
}

QString UsageGraph::text(double value) const
{
    if (m_unit == Unit::Percent) {
        return i18nc("a percentage", "%1%", QLocale().toString(std::lround(value * 100)));
    }
    const QString size = KFormat().formatByteSize(value);
    return m_unit == Unit::Bytes ? size : i18nc("an amount of data for each second", "%1/s", size);
}

double UsageGraph::top() const
{
    if (m_maximum > 0) {
        return m_maximum;
    }
    // A quiet disk should look quiet, so the scale never becomes very fine.
    double highest = 100 * 1024;
    for (const Value &value : m_values) {
        for (const std::optional<double> &line : value.lines) {
            highest = std::max(highest, line.value_or(0));
        }
    }
    return niceTop(highest);
}

double UsageGraph::xOf(qint64 atMs, const QRectF &area) const
{
    const auto age = static_cast<double>(m_values.constLast().atMs - atMs);
    return area.right() - (age / static_cast<double>(UsageView::SpanMs) * area.width());
}

void UsageGraph::mouseMoveEvent(QMouseEvent *event)
{
    m_pointer = event->position().x();
    QWidget::update();
}

void UsageGraph::leaveEvent(QEvent *event)
{
    m_pointer.reset();
    QWidget::update();
    QWidget::leaveEvent(event);
}

void UsageGraph::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor ink = palette().color(QPalette::WindowText);
    const QColor quiet = mixed(ink, palette().color(QPalette::Window), 0.35);
    const QColor grid = mixed(palette().color(QPalette::Base), palette().color(QPalette::Text), 0.14);
    const QRectF area = plot();
    const int lineHeight = fontMetrics().height();
    const QRect firstLine(0, 0, width(), lineHeight);

    painter.fillRect(area, palette().color(QPalette::Base));
    painter.setPen(QPen(grid, 1));
    for (const double part : {0.0, 0.5, 1.0}) {
        const double y = std::floor(area.top() + (area.height() * part)) + 0.5;
        painter.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
    }
    painter.setPen(ink);
    painter.drawText(firstLine, Qt::AlignLeft | Qt::AlignVCenter, m_title);
    const bool any = std::ranges::any_of(m_values, [](const Value &value) {
        return value.lines[0].has_value();
    });
    if (!any) {
        painter.setPen(quiet);
        painter.drawText(area, Qt::AlignCenter | Qt::TextWordWrap, m_emptyText);
        return;
    }
    const double highest = top();

    // The values under the pointer, or the last ones.
    const Value *chosen = &m_values.constLast();
    if (m_pointer) {
        for (const Value &value : std::as_const(m_values)) {
            if (std::abs(xOf(value.atMs, area) - *m_pointer) < std::abs(xOf(chosen->atMs, area) - *m_pointer)) {
                chosen = &value;
            }
        }
    }
    const int lines = std::max(static_cast<int>(m_names.size()), 1);
    int x = 0;
    const int baseline = lineHeight + 2;
    for (int line = 0; line < lines; ++line) {
        const std::optional<double> value = chosen->lines.at(static_cast<std::size_t>(line));
        const QString number = value ? text(*value) : i18nc("no value is known", "unknown");
        if (lines > 1) {
            painter.setPen(QPen(lineColor(palette(), line), LineWidth, Qt::SolidLine, Qt::RoundCap));
            const double middle = baseline + (lineHeight / 2.0);
            painter.drawLine(QPointF(x + 1, middle), QPointF(x + KeyWidth - 2, middle));
            x += KeyWidth + 2;
        }
        const QString label = lines > 1 ? i18nc("name of a line in a graph, its value", "%1 %2", m_names.at(line), number) : number;
        painter.setPen(ink);
        painter.drawText(QRect(x, baseline, width() - x, lineHeight), Qt::AlignLeft | Qt::AlignVCenter, label);
        x += fontMetrics().horizontalAdvance(label) + (fontMetrics().averageCharWidth() * 2);
    }
    painter.setPen(quiet);
    if (m_pointer) {
        const qint64 seconds = (m_values.constLast().atMs - chosen->atMs) / 1000;
        painter.drawText(firstLine, Qt::AlignRight | Qt::AlignVCenter, i18ncp("how long ago a value was measured", "%1 second ago", "%1 seconds ago", seconds));
        const double at = std::floor(xOf(chosen->atMs, area)) + 0.5;
        painter.drawLine(QPointF(at, area.top()), QPointF(at, area.bottom()));
    } else {
        painter.drawText(firstLine, Qt::AlignRight | Qt::AlignVCenter, i18nc("the top of the scale of a graph", "up to %1", text(highest)));
    }

    painter.setClipRect(area);
    for (int line = lines - 1; line >= 0; --line) {
        const QColor color = lineColor(palette(), line);
        QPainterPath path;
        double start = 0;
        const auto finish = [&](double end) {
            if (path.isEmpty()) {
                return;
            }
            if (lines == 1) {
                QPainterPath wash = path;
                wash.lineTo(end, area.bottom());
                wash.lineTo(start, area.bottom());
                wash.closeSubpath();
                QColor light = color;
                light.setAlphaF(0.1F);
                painter.fillPath(wash, light);
            }
            painter.strokePath(path, QPen(color, LineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            path = QPainterPath();
        };
        const Value *before = nullptr;
        for (const Value &value : std::as_const(m_values)) {
            const std::optional<double> number = value.lines.at(static_cast<std::size_t>(line));
            if (before != nullptr && (!number || value.atMs - before->atMs > LongestStepMs)) {
                finish(xOf(before->atMs, area));
                before = nullptr;
            }
            if (!number) {
                continue;
            }
            // Half a line inside, so that zero is seen.
            const QPointF point(xOf(value.atMs, area), area.bottom() - (LineWidth / 2) - (std::min(*number / highest, 1.0) * (area.height() - LineWidth)));
            if (before == nullptr) {
                path.moveTo(point);
                start = point.x();
            } else {
                path.lineTo(point);
            }
            before = &value;
        }
        if (before != nullptr) {
            finish(xOf(before->atMs, area));
        }
    }
}

UsageView::UsageView(QWidget *parent)
    : QWidget(parent)
    , m_processor(new UsageGraph(i18nc("@title of a graph", "Processor"), UsageGraph::Unit::Percent, {}, this))
    , m_memory(new UsageGraph(i18nc("@title of a graph", "Memory"), UsageGraph::Unit::Bytes, {}, this))
    , m_disk(new UsageGraph(i18nc("@title of a graph", "Disks"), UsageGraph::Unit::BytesPerSecond, {i18nc("line in a graph", "Read"), i18nc("line in a graph", "Written")}, this))
    , m_network(new UsageGraph(i18nc("@title of a graph", "Network"), UsageGraph::Unit::BytesPerSecond, {i18nc("line in a graph", "Received"), i18nc("line in a graph", "Sent")}, this))
    , m_note(new QLabel(this))
{
    setObjectName("usage"_L1);
    m_processor->setObjectName("usage-processor"_L1);
    m_memory->setObjectName("usage-memory"_L1);
    m_disk->setObjectName("usage-disk"_L1);
    m_network->setObjectName("usage-network"_L1);
    m_note->setObjectName("usage-note"_L1);
    m_note->setWordWrap(true);
    m_processor->setMaximum(1);
    auto *layout = new QGridLayout(this);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setHorizontalSpacing(fontMetrics().averageCharWidth() * 3);
    layout->setVerticalSpacing(fontMetrics().height() / 2);
    layout->addWidget(m_processor, 0, 0);
    layout->addWidget(m_memory, 0, 1);
    layout->addWidget(m_disk, 1, 0);
    layout->addWidget(m_network, 1, 1);
    layout->addWidget(m_note, 2, 0, 1, 2);
    m_timer.setInterval(IntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &UsageView::measure);
    hide();
}

void UsageView::setVm(const QUuid &vm, int processors, qint64 memoryBytes, QmpSession *session)
{
    m_session = session;
    m_processors = processors;
    m_memory->setMaximum(static_cast<double>(memoryBytes));
    if (std::exchange(m_vm, vm) != vm) {
        m_last.reset();
        m_points.clear();
        update();
        if (m_timer.isActive()) {
            measure();
        }
    }
    setVisible(!vm.isNull());
}

void UsageView::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    m_timer.start();
    measure();
}

void UsageView::hideEvent(QHideEvent *event)
{
    // Also when another tab is chosen.
    m_timer.stop();
    m_last.reset();
    QWidget::hideEvent(event);
}

void UsageView::measure()
{
    if (m_vm.isNull() || m_asking || window()->isMinimized()) {
        return;
    }
    m_asking = true;
    runInBackground(
        this,
        [vm = m_vm] {
            return Usage::read(vm);
        },
        [this, vm = m_vm](const Result<Usage::Counters> &counters) {
            m_asking = false;
            if (!counters || vm != m_vm) {
                return;
            }
            if (m_session == nullptr || !m_session->isReady()) {
                measured(vm, *counters);
                return;
            }
            m_session->execute(u"query-blockstats"_s, {}, [self = QPointer(this), vm, counters = *counters](const Result<QJsonValue> &stats) mutable {
                if (self) {
                    if (stats) {
                        counters.disk = Usage::diskTraffic(*stats);
                    }
                    self->measured(vm, counters);
                }
            });
        });
}

void UsageView::measured(const QUuid &vm, const Usage::Counters &counters)
{
    if (vm == m_vm && isVisible()) {
        addCounters(counters);
    }
}

void UsageView::addCounters(const Usage::Counters &counters)
{
    const std::optional<Usage::Counters> before = std::exchange(m_last, counters);
    if (before) {
        if (const std::optional<Usage::Point> point = Usage::between(*before, counters, m_processors)) {
            m_points.append(*point);
        }
    }
    m_points.removeIf([&counters](const Usage::Point &point) {
        return point.atMs < counters.atMs - SpanMs;
    });
    update();
}

void UsageView::update()
{
    QList<UsageGraph::Value> processor;
    QList<UsageGraph::Value> memory;
    QList<UsageGraph::Value> disk;
    QList<UsageGraph::Value> network;
    const auto pair = [](const std::optional<Usage::Point::Rate> &rate) -> std::array<std::optional<double>, 2> {
        return rate ? std::array<std::optional<double>, 2>{rate->in, rate->out} : std::array<std::optional<double>, 2>{};
    };
    for (const Usage::Point &point : std::as_const(m_points)) {
        processor.append(UsageGraph::Value{point.atMs, {point.processor, std::nullopt}});
        memory.append(UsageGraph::Value{point.atMs, {static_cast<double>(point.memoryBytes), std::nullopt}});
        disk.append(UsageGraph::Value{point.atMs, pair(point.disk)});
        network.append(UsageGraph::Value{point.atMs, pair(point.network)});
    }
    const bool uncounted = m_last && m_last->uncountedCards;
    const bool noCards = m_last && m_last->network.isEmpty() && !uncounted;
    const QString wait = i18nc("shown until there is something to show", "Measuring…");
    for (UsageGraph *graph : {m_processor, m_memory, m_disk}) {
        graph->setEmptyText(wait);
    }
    m_network->setEmptyText(noCards ? i18n("No network card to measure") : uncounted && m_last->network.isEmpty() ? i18n("Not measured with NAT") : wait);
    m_processor->setValues(processor);
    m_memory->setValues(memory);
    m_disk->setValues(disk);
    m_network->setValues(network);
    m_note->setText(uncounted && !m_last->network.isEmpty() ? i18n("The traffic of cards on NAT is not in the graph.") : QString());
    m_note->setVisible(!m_note->text().isEmpty());
}

} // namespace PlasmaVm
