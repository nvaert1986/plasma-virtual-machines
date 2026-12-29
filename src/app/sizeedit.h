// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QList>
#include <QWidget>

class QAbstractSpinBox;
class QComboBox;
class QDoubleSpinBox;

namespace PlasmaVm
{

/// A size as a number with a unit to choose.
class SizeEdit : public QWidget
{
    Q_OBJECT

public:
    enum class Unit { MiB, GiB, TiB };

    /// @p minimum and @p maximum are in bytes.
    SizeEdit(const QList<Unit> &units, qint64 minimum, qint64 maximum, QWidget *parent = nullptr);
    /// What the size is of, for screen readers.
    void setName(const QString &name);

    [[nodiscard]] qint64 bytes() const
    {
        return m_bytes;
    }
    /// Shows @p bytes in the largest unit in which it is a short number.
    void setBytes(qint64 bytes);

    /// Gives a plain number field below or above a size the same width as the number of the size,
    /// so that the fields of a page line up.
    static void alignNumber(QAbstractSpinBox *field);

Q_SIGNALS:
    /// Not sent when an edit leaves the size as it was.
    void bytesChanged();

private:
    void updateRange();
    void takeEdit();
    [[nodiscard]] qint64 unitBytes() const;

    QDoubleSpinBox *m_number = nullptr;
    QComboBox *m_unit = nullptr;
    qint64 m_minimum;
    qint64 m_maximum;
    qint64 m_bytes = 0;
};

} // namespace PlasmaVm
