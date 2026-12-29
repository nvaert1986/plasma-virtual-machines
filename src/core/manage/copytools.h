// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"
#include "util/taskcontrol.h"

#include <QString>

#include <algorithm>

namespace PlasmaVm
{

/// What the different copies of a VM have in common.
[[nodiscard]] Error cancelledError();

/// Copies a file that is no disk image. The new one must not exist.
[[nodiscard]] Status copyFile(const QString &from, const QString &to, const TaskControl &control);

/// Progress of several copies, in the share that each one has of the work.
class Parts
{
public:
    Parts(const TaskControl &control, qint64 total)
        : m_control(control)
        , m_total(std::max<qint64>(total, 1))
    {
    }

    /// For the next part, which has @p bytes.
    [[nodiscard]] TaskControl next(qint64 bytes)
    {
        const qint64 before = m_done;
        m_done += bytes;
        TaskControl part;
        part.cancelled = m_control.cancelled;
        part.progress = [this, before, bytes](int percent) {
            // At most 99: the end is when the clone has its place.
            const auto done =
                static_cast<int>((static_cast<double>(before) + static_cast<double>(bytes) * percent / 100.0) / static_cast<double>(m_total) * 100.0);
            m_control.report(std::min(done, 99));
        };
        return part;
    }

private:
    const TaskControl &m_control;
    qint64 m_total;
    qint64 m_done = 0;
};

} // namespace PlasmaVm
