// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/vmmonitor.h"
#include "qmp/qemuguestagent.h"
#include "screentab.h"

#include <QScrollArea>

class KMessageWidget;
class QFormLayout;
class QLabel;

namespace PlasmaVm
{

class UsageView;

/// What a running guest says about itself, and which agents answer (AGT-3, AGT-7).
struct GuestInfo {
    AgentState agent = AgentState::None;
    GuestFacts facts;

    friend bool operator==(const GuestInfo &, const GuestInfo &) = default;
};

/// The properties of the selected VM, and what is wrong with it (WIN-2).
class OverviewPage : public QScrollArea
{
    Q_OBJECT

public:
    explicit OverviewPage(QWidget *parent = nullptr);

    void showEntry(const VmEntry &entry, const QString &systemName, const GuestInfo &guest = {});
    void showGroup(const QString &name, const QList<const VmEntry *> &members);
    /// The graphs, which the page shows below the properties.
    [[nodiscard]] UsageView *usage() const
    {
        return m_usage;
    }
    void showLocation(const LocationProblem &problem);

Q_SIGNALS:
    /// For a CD or floppy drive.
    void insertRequested(const QString &driveId);
    void ejectRequested(const QString &driveId);
    void newIdentityRequested();
    void renameRequested();
    void openFolderRequested(const QString &path);
    /// Shows a captured file in the program for it.
    void openCaptureRequested(const QString &file);
    void removeLocationRequested(const QString &location);

private:
    void clearRows();
    QLabel *addRow(const QString &label, const QString &text);
    void showProblem(const QString &text);

    KMessageWidget *m_message;
    QLabel *m_title;
    QFormLayout *m_form;
    UsageView *m_usage;
    /// What is shown now, so that a refresh without a change does not disturb the focus.
    VmEntry m_shown;
    QString m_shownSystem;
    GuestInfo m_shownGuest;
    bool m_valid = false;
};

} // namespace PlasmaVm
