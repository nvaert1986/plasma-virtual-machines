// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QObject>
#include <QThread>

#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

namespace PlasmaVm
{

/// Runs @p work in a thread of its own and then calls @p done in the calling thread, unless
/// @p context is gone by then. The program waits for such threads before it ends.
///
/// A thread for each job costs little, because jobs follow what the user does. In return the
/// start and the end of the thread are the only places where data changes hands.
/// The returned object deletes itself after @p done.
QThread *startThread(QObject *context, std::move_only_function<void()> work, std::move_only_function<void()> done);

/// As above, and hands the result of @p work to @p done (WIN-4).
template<typename Work, typename Done>
void runInBackground(QObject *context, Work work, Done done)
{
    auto outcome = std::make_shared<std::optional<std::invoke_result_t<Work &>>>();
    startThread(
        context,
        [work = std::move(work), outcome]() mutable {
            outcome->emplace(work());
        },
        [done = std::move(done), outcome]() mutable {
            if (outcome->has_value()) {
                done(*std::move(*outcome));
            }
        });
}

} // namespace PlasmaVm
