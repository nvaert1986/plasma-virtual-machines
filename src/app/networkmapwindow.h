// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "manage/networkmap.h"
#include "util/result.h"

#include <QTimer>
#include <QWidget>

#include <functional>

class KMessageWidget;
class QMenu;
class QTabWidget;
class QTreeWidget;

namespace PlasmaVm
{

struct VmEntry;
class NetworkMapView;
class VmMonitor;

/// The window with the drawing of the networks, and the same as a list (MAP-1 to MAP-4). It changes the
/// settings of virtual machines, and never the network of the computer.
class NetworkMapWindow : public QWidget
{
    Q_OBJECT

public:
    /// @p monitor outlives the window.
    explicit NetworkMapWindow(const VmMonitor *monitor, QWidget *parent = nullptr);
    ~NetworkMapWindow() override;

    /// What a menu holds for a VM or a card, for the drawing and for the list. The caller deletes it.
    [[nodiscard]] QMenu *machineMenu(const QUuid &vm);
    [[nodiscard]] QMenu *cardMenu(const QUuid &vm, const QString &nic);
    /// Asks which card goes to the network, and changes it when the user agrees (MAP-3).
    void askConnect(const QUuid &vm, const QString &network);

Q_SIGNALS:
    void openRequested(const QString &folder);
    void startRequested(const QString &folder);
    void settingsRequested(const QString &folder);
    void captureRequested(const QString &folder, const QString &nic, bool on);
    /// Settings of a VM were saved here.
    void vmChanged();

private:
    using Edit = std::function<Status(VmConfig &)>;

    /// @p alsoPlaces: from the file, and not from what the user sees now.
    void refresh(bool alsoPlaces);
    void fillList(const NetworkMap &map);
    void savePlaces();
    void savePicture();
    void arrangeAgain();
    void editQuality(const QUuid &vm, const QString &nic);
    /// Changes the settings of a VM, and the VM itself when it runs, outside this thread.
    void change(const QUuid &vm, Edit edit);
    [[nodiscard]] const VmEntry *find(const QUuid &vm) const;
    [[nodiscard]] const NicConfig *findCard(const QUuid &vm, const QString &nic) const;
    void listMenu(const QPoint &position);
    void showProblem(const QString &text, bool isError);

    const VmMonitor *m_monitor;
    KMessageWidget *m_message;
    QTabWidget *m_tabs;
    NetworkMapView *m_view;
    QTreeWidget *m_list;
    MapPlaces m_places;
    /// The file cannot be read, and is not written over.
    bool m_mayWrite = true;
    QTimer m_saving;
};

} // namespace PlasmaVm
