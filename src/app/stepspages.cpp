// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "stepspages.h"

#include <KLocalizedString>

#include <QListView>
#include <QMouseEvent>
#include <QStyledItemDelegate>

namespace PlasmaVm
{

namespace
{

class StepDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QSize size = QStyledItemDelegate::sizeHint(option, index);
        return {size.width() + 16, option.decorationSize.height() + 16};
    }

protected:
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        const auto *view = qobject_cast<const QAbstractItemView *>(option->widget);
        if (view != nullptr && index.row() > view->currentIndex().row()) {
            option->state &= ~QStyle::State_Enabled;
        }
    }
};

class StepList : public QListView
{
public:
    explicit StepList(QWidget *parent)
        : QListView(parent)
    {
        setItemDelegate(new StepDelegate(this));
        setIconSize({22, 22});
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        // The buttons Back and Next do the same.
        setFocusPolicy(Qt::NoFocus);
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Expanding);
        setAccessibleName(i18nc("@label", "Steps"));
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        return {sizeHintForColumn(0) + (2 * frameWidth()), QListView::sizeHint().height()};
    }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        const QModelIndex index = indexAt(event->position().toPoint());
        if (index.isValid() && index.row() < currentIndex().row()) {
            QListView::mousePressEvent(event);
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        // Dragging would select a later step.
        event->ignore();
    }

    void currentChanged(const QModelIndex &current, const QModelIndex &previous) override
    {
        QListView::currentChanged(current, previous);
        viewport()->update();
    }
};

} // namespace

QAbstractItemView *StepsPages::createView()
{
    return new StepList(this);
}

} // namespace PlasmaVm
