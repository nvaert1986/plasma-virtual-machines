// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "linkqualitydialog.h"

#include "sizeedit.h"
#include "wrappedlabel.h"

#include <KLocalizedString>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>

#include <cmath>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

LinkQualityDialog::LinkQualityDialog(const LinkQuality &toGuest, const LinkQuality &fromGuest, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(i18nc("@title:window", "Cable Quality"));
    auto *layout = new QGridLayout(this);
    auto *note = new WrappedLabel(i18n("A bad cable shows how systems behave on a slow or unreliable connection. Changes count at once, also while the virtual machine runs."), this);
    note->setMinimumWidth(fontMetrics().averageCharWidth() * 60);
    layout->addWidget(note, 0, 0, 1, 3);
    m_same = new QCheckBox(i18nc("@option:check", "The same in both directions"), this);
    m_same->setObjectName("samequality"_L1);
    layout->addWidget(m_same, 1, 1, 1, 2);
    const QStringList names{i18nc("@label:spinbox", "Delay:"), i18nc("@label:spinbox", "Variation of the delay:"), i18nc("@label:spinbox", "Lost frames:"), i18nc("@label:spinbox", "Highest speed:")};
    for (qsizetype i = 0; i < names.size(); ++i) {
        layout->addWidget(new QLabel(names.at(i), this), static_cast<int>(i) + 3, 0, Qt::AlignRight | Qt::AlignVCenter);
    }
    m_toGuest = makeFields(i18nc("@title:column direction of network traffic", "To the guest"), 1);
    m_fromGuest = makeFields(i18nc("@title:column direction of network traffic", "From the guest"), 2);
    show(m_toGuest, toGuest);
    show(m_fromGuest, fromGuest);
    m_same->setChecked(toGuest == fromGuest);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Reset, this);
    buttons->button(QDialogButtonBox::Reset)->setText(i18nc("@action:button", "Perfect Cable"));
    buttons->button(QDialogButtonBox::Reset)->setObjectName("perfectcable"_L1);
    layout->addWidget(buttons, 8, 0, 1, 3);
    layout->setRowStretch(7, 1);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, this, [this] {
        show(m_toGuest, {});
        show(m_fromGuest, {});
    });
    connect(m_same, &QCheckBox::toggled, this, &LinkQualityDialog::showDirections);
    showDirections();
}

LinkQualityDialog::Fields LinkQualityDialog::makeFields(const QString &name, int column)
{
    Fields fields;
    auto *grid = qobject_cast<QGridLayout *>(layout());
    fields.title = new QLabel(name, this);
    grid->addWidget(fields.title, 2, column);
    const auto place = [grid, column, &name](auto *box, int row, const QString &objectName, const QString &meaning) {
        box->setObjectName(objectName + QString::number(column));
        box->setAccessibleName(i18nc("@label:spinbox %1 is a setting, %2 a direction", "%1, %2", meaning, name));
        SizeEdit::alignNumber(box);
        grid->addWidget(box, row, column);
        return box;
    };
    fields.delay = place(new QSpinBox(this), 3, u"delay"_s, i18nc("@label:spinbox", "Delay"));
    fields.delay->setRange(0, static_cast<int>(LinkQuality::MaxDelayMs));
    fields.delay->setSuffix(i18nc("@item:valuesuffix milliseconds", " ms"));
    fields.jitter = place(new QSpinBox(this), 4, u"jitter"_s, i18nc("@label:spinbox", "Variation of the delay"));
    fields.jitter->setRange(0, 0);
    fields.jitter->setSuffix(i18nc("@item:valuesuffix milliseconds", " ms"));
    fields.jitter->setToolTip(i18nc("@info:tooltip", "Each frame can be this much earlier or later. The order of the frames stays the same."));
    fields.loss = place(new QDoubleSpinBox(this), 5, u"loss"_s, i18nc("@label:spinbox", "Lost frames"));
    fields.loss->setRange(0, 100);
    fields.loss->setDecimals(1);
    fields.loss->setSuffix(i18nc("@item:valuesuffix percent", " %"));
    fields.rate = place(new QSpinBox(this), 6, u"rate"_s, i18nc("@label:spinbox", "Highest speed"));
    // The value below the smallest one stands for "no limit".
    fields.rate->setRange(static_cast<int>(LinkQuality::MinRateKbit) - 1, static_cast<int>(LinkQuality::MaxRateKbit));
    fields.rate->setSpecialValueText(i18nc("@item:valuesuffix no highest speed", "No limit"));
    fields.rate->setSuffix(i18nc("@item:valuesuffix kilobits per second", " kbit/s"));
    fields.rate->setGroupSeparatorShown(true);
    fields.rate->setStepType(QAbstractSpinBox::AdaptiveDecimalStepType);
    connect(fields.delay, &QSpinBox::valueChanged, fields.jitter, &QSpinBox::setMaximum);
    return fields;
}

void LinkQualityDialog::show(const Fields &fields, const LinkQuality &quality)
{
    // The delay first: it limits the variation.
    fields.delay->setValue(static_cast<int>(quality.delayMs));
    fields.jitter->setValue(static_cast<int>(quality.jitterMs));
    fields.loss->setValue(quality.lossPerMille / 10.0);
    fields.rate->setValue(quality.rateKbit == 0 ? fields.rate->minimum() : static_cast<int>(quality.rateKbit));
}

LinkQuality LinkQualityDialog::read(const Fields &fields)
{
    LinkQuality quality;
    quality.delayMs = static_cast<unsigned>(fields.delay->value());
    quality.jitterMs = static_cast<unsigned>(fields.jitter->value());
    quality.lossPerMille = static_cast<unsigned>(std::lround(fields.loss->value() * 10));
    quality.rateKbit = fields.rate->value() == fields.rate->minimum() ? 0 : static_cast<unsigned>(fields.rate->value());
    return quality;
}

LinkQuality LinkQualityDialog::toGuest() const
{
    return read(m_toGuest);
}

LinkQuality LinkQualityDialog::fromGuest() const
{
    return read(m_same->isChecked() ? m_toGuest : m_fromGuest);
}

void LinkQualityDialog::showDirections()
{
    const bool both = !m_same->isChecked();
    m_toGuest.title->setVisible(both);
    m_fromGuest.title->setVisible(both);
    for (QWidget *field : std::initializer_list<QWidget *>{m_fromGuest.delay, m_fromGuest.jitter, m_fromGuest.loss, m_fromGuest.rate}) {
        field->setVisible(both);
    }
}

} // namespace PlasmaVm
