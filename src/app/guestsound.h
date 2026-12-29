// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QObject>
#include <QString>
#include <QUuid>

#include <memory>

namespace PlasmaVm
{

/// Mutes the sound of running VMs (SND-6), with the sound server of the desktop.
///
/// The state is the one of the sound server, so that the button and the volume settings of Plasma always
/// say the same. No sound passes through here.
class GuestSound : public QObject
{
    Q_OBJECT

public:
    explicit GuestSound(QObject *parent = nullptr);
    ~GuestSound() override;

    /// Connects to the sound server. Until then nothing is known, and no VM can be muted.
    void start();

    /// Whether the VM is connected to the sound server.
    [[nodiscard]] bool isAvailable(const QUuid &vm) const;
    [[nodiscard]] bool isMuted(const QUuid &vm) const;
    void setMuted(const QUuid &vm, bool muted);

    /// The VM of a stream with the name @p nodeName, or none.
    [[nodiscard]] static QUuid vmOf(const QString &nodeName);

Q_SIGNALS:
    void changed(const QUuid &vm);

private:
    class Private;
    std::unique_ptr<Private> d;
};

} // namespace PlasmaVm
