// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/usage.h"

#include <QList>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QUuid>
#include <QWidget>

#include <array>
#include <optional>

class QLabel;

namespace PlasmaVm
{

class QmpSession;

/// One graph of the last minutes, with one or two lines.
class UsageGraph : public QWidget
{
    Q_OBJECT

public:
    enum class Unit {
        /// 0 to 1.
        Percent,
        Bytes,
        BytesPerSecond,
    };
    struct Value {
        qint64 atMs = 0;
        /// Of each line; empty where nothing is known.
        std::array<std::optional<double>, 2> lines;
    };

    /// @p names are those of the lines. A single line needs none.
    UsageGraph(const QString &title, Unit unit, QStringList names, QWidget *parent = nullptr);

    /// The top of the scale; 0 lets it follow the values.
    void setMaximum(double maximum);
    void setValues(const QList<Value> &values);
    /// Said in the place of the graph while there are no values.
    void setEmptyText(const QString &text);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    [[nodiscard]] QRectF plot() const;
    [[nodiscard]] QString text(double value) const;
    [[nodiscard]] double top() const;
    [[nodiscard]] double xOf(qint64 atMs, const QRectF &area) const;
    void describe();

    QString m_title;
    Unit m_unit;
    QStringList m_names;
    QString m_emptyText;
    QList<Value> m_values;
    double m_maximum = 0;
    /// The place of the pointer, when it is over the graph.
    std::optional<double> m_pointer;
};

/// Processor, memory, disk and network of a running VM (USE-5). It asks only while it can be seen.
class UsageView : public QWidget
{
    Q_OBJECT

public:
    static constexpr int IntervalMs = 2000;
    static constexpr qint64 SpanMs = 5LL * 60 * 1000;

    explicit UsageView(QWidget *parent = nullptr);

    /// Shows a running VM, or nothing for a null number. @p session is for the disks and can be null.
    void setVm(const QUuid &vm, int processors, qint64 memoryBytes, QmpSession *session);
    /// The next point, as if it was measured.
    void addCounters(const Usage::Counters &counters);

    [[nodiscard]] bool isMeasuring() const
    {
        return m_timer.isActive();
    }

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void measure();
    void measured(const QUuid &vm, const Usage::Counters &counters);
    void update();

    QUuid m_vm;
    int m_processors = 1;
    QPointer<QmpSession> m_session;
    QTimer m_timer;
    bool m_asking = false;
    std::optional<Usage::Counters> m_last;
    QList<Usage::Point> m_points;
    UsageGraph *m_processor;
    UsageGraph *m_memory;
    UsageGraph *m_disk;
    UsageGraph *m_network;
    QLabel *m_note;
};

} // namespace PlasmaVm
