// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "util/background.h"

#include <QCoreApplication>
#include <QPointer>
#include <QSet>
#include <QThread>

namespace PlasmaVm
{

namespace
{

/// The threads that were started and not yet joined. Only used by the main thread.
QSet<QThread *> &runningThreads()
{
    static QSet<QThread *> threads;
    return threads;
}

void waitForThreads()
{
    const QSet<QThread *> threads = std::exchange(runningThreads(), {});
    for (QThread *thread : threads) {
        thread->wait();
        delete thread;
    }
}

} // namespace

QThread *startThread(QObject *context, std::move_only_function<void()> work, std::move_only_function<void()> done)
{
    // Runs when the application object goes away; what a job uses may not outlive that.
    static const bool registered = [] {
        qAddPostRoutine(&waitForThreads);
        return true;
    }();
    Q_UNUSED(registered)

    QThread *thread = QThread::create(std::move(work));
    runningThreads().insert(thread);
    // The connection belongs to the thread object, which lives in the calling thread, so the
    // thread is also joined when the context is gone.
    QObject::connect(thread, &QThread::finished, thread, [thread, context = QPointer<QObject>(context), done = std::make_shared<std::move_only_function<void()>>(std::move(done))] {
        thread->wait();
        runningThreads().remove(thread);
        thread->deleteLater();
        if (context) {
            (*done)();
        }
    });
    thread->start();
    return thread;
}

} // namespace PlasmaVm
