// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "vmquery.h"

#include <KPropertiesDialogPlugin>

#include <QVariantList>

class QFormLayout;
class QLabel;

namespace PlasmaVm
{

/// The page "Virtual Disk" in the properties of an image (DOL-12 to DOL-15). It changes nothing.
class PropertiesPlugin : public KPropertiesDialogPlugin
{
    Q_OBJECT

public:
    explicit PropertiesPlugin(QObject *parent, const QVariantList &arguments = {});

private:
    void show(const Query::Properties &image);
    void addRow(const QString &label, const QString &text);

    QWidget *m_page = nullptr;
    QFormLayout *m_form = nullptr;
    QLabel *m_state = nullptr;
};

} // namespace PlasmaVm
