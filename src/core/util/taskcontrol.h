// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>

namespace PlasmaVm
{

/// How a long operation reports back to whoever started it. Both functions are called from
/// the thread the operation runs in, and either may be empty.
struct TaskControl {
    /// Receives the progress in percent.
    std::function<void(int)> progress;
    /// Returns true when the user wants the operation to end.
    std::function<bool()> cancelled;

    [[nodiscard]] bool isCancelled() const
    {
        return cancelled && cancelled();
    }
    void report(int percent) const
    {
        if (progress) {
            progress(percent);
        }
    }
};

} // namespace PlasmaVm
