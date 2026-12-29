// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/vmmonitor.h"

#include <QPointer>
#include <QUuid>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;

namespace KParts
{
class ReadOnlyPart;
}

namespace PlasmaVm
{

/// The Serial tab: Konsole's terminal running `plasma-vm console` (SER-10).
class SerialTab : public QWidget
{
    Q_OBJECT

public:
    explicit SerialTab(QWidget *parent = nullptr);
    ~SerialTab() override;

    void setVm(const VmEntry *entry);

    /// Name of the terminal component, replaceable for tests.
    void setComponent(const QString &pluginId);

protected:
    void showEvent(QShowEvent *event) override;

private:
    void open();
    void close();
    void showText(const QString &text, bool offerConnect);

    QComboBox *m_ports;
    QStackedWidget *m_stack;
    QLabel *m_label;
    QPushButton *m_connect;
    QPointer<KParts::ReadOnlyPart> m_part;
    QString m_component;
    QUuid m_uuid;
    bool m_running = false;
    /// The terminal ended; only the user opens it again.
    bool m_ended = false;
};

} // namespace PlasmaVm
