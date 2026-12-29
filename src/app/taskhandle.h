// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/taskcontrol.h"

#include <QObject>
#include <QTimer>

#include <atomic>
#include <memory>

namespace PlasmaVm
{

/// The user interface's side of one long operation: shows its progress and cancels it.
///
/// The operation runs in another thread and may outlive this object, so the two only share
/// two numbers. Going away cancels the operation.
class TaskHandle : public QObject
{
    Q_OBJECT

public:
    explicit TaskHandle(QObject *parent = nullptr)
        : QObject(parent)
        , m_shared(std::make_shared<Shared>())
    {
        connect(&m_timer, &QTimer::timeout, this, [this] {
            Q_EMIT progressed(m_shared->percent);
        });
        m_timer.start(150);
    }
    ~TaskHandle() override
    {
        cancel();
    }

    void cancel()
    {
        m_shared->cancelled = true;
    }
    [[nodiscard]] bool isCancelled() const
    {
        return m_shared->cancelled;
    }

    /// What the operation is given.
    [[nodiscard]] TaskControl control() const
    {
        return {.progress =
                    [shared = m_shared](int percent) {
                        shared->percent = percent;
                    },
                .cancelled =
                    [shared = m_shared] {
                        return shared->cancelled.load();
                    }};
    }

Q_SIGNALS:
    void progressed(int percent);

private:
    struct Shared {
        std::atomic_int percent = 0;
        std::atomic_bool cancelled = false;
    };

    std::shared_ptr<Shared> m_shared;
    QTimer m_timer;
};

} // namespace PlasmaVm
