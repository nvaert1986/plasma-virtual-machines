// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "osinfo/osgroups.h"

#include <QWidget>

class QComboBox;

namespace PlasmaVm
{

/// Choice of an operating system in three steps: maker, product and version (OS-5).
class OsSelector : public QWidget
{
    Q_OBJECT

public:
    explicit OsSelector(QWidget *parent = nullptr);

    /// Fills the lists; what was chosen before stays chosen.
    void setEntries(const QList<OsEntry> &entries);
    /// Chooses the system with this identifier. One that is not in the lists is added to them,
    /// so that saving does not lose it. Empty means that no system is chosen.
    void setCurrentId(const QString &id);
    [[nodiscard]] QString currentId() const
    {
        return m_id;
    }
    /// Null when no system is chosen, or before the lists are filled.
    [[nodiscard]] const OsEntry *currentEntry() const;

Q_SIGNALS:
    void currentChanged();

private:
    void showCurrent();
    void chooseMaker(int index);
    void chooseProduct(int index);
    void chooseRelease(int index);
    void fillProducts();
    void fillReleases();
    void takeCurrent();

    QComboBox *m_maker = nullptr;
    QComboBox *m_product = nullptr;
    QComboBox *m_release = nullptr;
    QList<OsEntry> m_entries;
    QList<OsGroup> m_groups;
    QString m_id;
};

} // namespace PlasmaVm
