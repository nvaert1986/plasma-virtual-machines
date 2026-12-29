// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "sizeedit.h"

#include "dropdown.h"

#include <KLocalizedString>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLocale>
#include <QSignalBlocker>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 MiB = 1024LL * 1024;
constexpr double SmallestNumber = 0.01;
constexpr double WidestNumber = 99999999;

qint64 bytesOf(SizeEdit::Unit unit)
{
    switch (unit) {
    case SizeEdit::Unit::MiB:
        return MiB;
    case SizeEdit::Unit::GiB:
        return 1024LL * MiB;
    case SizeEdit::Unit::TiB:
        return 1024LL * 1024 * MiB;
    }
    return MiB;
}

QString nameOf(SizeEdit::Unit unit)
{
    switch (unit) {
    case SizeEdit::Unit::MiB:
        return i18nc("@item:inlistbox unit of size", "MiB");
    case SizeEdit::Unit::GiB:
        return i18nc("@item:inlistbox unit of size", "GiB");
    case SizeEdit::Unit::TiB:
        return i18nc("@item:inlistbox unit of size", "TiB");
    }
    return {};
}

/// Without zeros at the end: 20 and 1.5 instead of 20.00 and 1.50.
class NumberBox : public QDoubleSpinBox
{
public:
    using QDoubleSpinBox::QDoubleSpinBox;

    [[nodiscard]] QString textFromValue(double value) const override
    {
        QLocale format = locale();
        format.setNumberOptions(QLocale::OmitGroupSeparator);
        return format.toString(value, 'f', QLocale::FloatingPointShortest);
    }
};

/// Room for any size in MiB, whatever the unit and the limits are now.
int numberWidth(const QWidget *relative)
{
    NumberBox widest;
    widest.setFont(relative->font());
    widest.setDecimals(0);
    widest.setRange(0, WidestNumber);
    return widest.sizeHint().width();
}

} // namespace

void SizeEdit::alignNumber(QAbstractSpinBox *field)
{
    // A word in the place of a number can be longer, above all in another language.
    const int word = field->specialValueText().isEmpty() ? 0 : field->sizeHint().width();
    field->setFixedWidth(std::max(numberWidth(field), word));
}

SizeEdit::SizeEdit(const QList<Unit> &units, qint64 minimum, qint64 maximum, QWidget *parent)
    : QWidget(parent)
    , m_number(new NumberBox(this))
    , m_unit(new DropDown(this))
    , m_minimum(minimum)
    , m_maximum(maximum)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins({});
    layout->addWidget(m_number);
    layout->addWidget(m_unit);
    layout->addStretch();
    alignNumber(m_number);
    m_number->setObjectName("number"_L1);
    m_unit->setObjectName("unit"_L1);
    m_unit->setAccessibleName(i18nc("@label:listbox", "Unit"));
    for (const Unit unit : units) {
        m_unit->addItem(nameOf(unit), bytesOf(unit));
    }
    setFocusProxy(m_number);
    setBytes(minimum);
    connect(m_number, &QDoubleSpinBox::valueChanged, this, &SizeEdit::takeEdit);
    // The number stays as it is, so that 2 GiB becomes 2 TiB.
    connect(m_unit, &QComboBox::currentIndexChanged, this, [this] {
        updateRange();
        takeEdit();
    });
}

void SizeEdit::setName(const QString &name)
{
    m_number->setAccessibleName(name);
}

void SizeEdit::setBytes(qint64 bytes)
{
    const qint64 wanted = std::clamp(bytes, m_minimum, m_maximum);
    const QSignalBlocker numberBlocker(m_number);
    const QSignalBlocker unitBlocker(m_unit);
    int chosen = 0;
    for (int i = 0; i < m_unit->count(); ++i) {
        const qint64 unit = m_unit->itemData(i).toLongLong();
        // Two digits after the point at most.
        if (wanted >= unit && (wanted / MiB * 100) % (unit / MiB) == 0) {
            chosen = i;
        }
    }
    m_unit->setCurrentIndex(chosen);
    updateRange();
    m_number->setValue(static_cast<double>(wanted) / static_cast<double>(unitBytes()));
    // Kept as given, also when the number shown is rounded.
    if (std::exchange(m_bytes, wanted) != wanted) {
        Q_EMIT bytesChanged();
    }
}

qint64 SizeEdit::unitBytes() const
{
    return m_unit->currentData().toLongLong();
}

void SizeEdit::updateRange()
{
    const QSignalBlocker blocker(m_number);
    const auto unit = static_cast<double>(unitBytes());
    const bool whole = unitBytes() == MiB;
    m_number->setDecimals(whole ? 0 : 2);
    m_number->setSingleStep(whole ? 256 : 1);
    m_number->setRange(std::max(static_cast<double>(m_minimum) / unit, whole ? 1 : SmallestNumber), static_cast<double>(m_maximum) / unit);
}

void SizeEdit::takeEdit()
{
    // Whole MiB: qemu-img wants whole sectors, and QEMU whole MiB of memory.
    const double exact = m_number->value() * static_cast<double>(unitBytes()) / static_cast<double>(MiB);
    const qint64 bytes = std::clamp(qRound64(exact) * MiB, m_minimum, m_maximum);
    if (std::exchange(m_bytes, bytes) != bytes) {
        Q_EMIT bytesChanged();
    }
}

} // namespace PlasmaVm
