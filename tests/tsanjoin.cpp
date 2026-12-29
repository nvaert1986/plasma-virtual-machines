// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Only for builds with ThreadSanitizer. Qt waits for its threads with pthread_clockjoin_np(),
// which the sanitizer does not know: it then takes everything such a thread did for a race
// with what follows, and stops with an internal error once the system reuses the thread's
// number. This version does the same with calls that the sanitizer does know.

#include <cerrno>
#include <ctime>
#include <pthread.h>

extern "C" __attribute__((visibility("default"))) int pthread_clockjoin_np(pthread_t thread, void **result, clockid_t clock, const timespec *deadline)
{
    if (!deadline) {
        return pthread_join(thread, result);
    }
    while (true) {
        const int error = pthread_tryjoin_np(thread, result);
        if (error != EBUSY) {
            return error;
        }
        timespec now{};
        clock_gettime(clock, &now);
        if (now.tv_sec > deadline->tv_sec || (now.tv_sec == deadline->tv_sec && now.tv_nsec >= deadline->tv_nsec)) {
            return ETIMEDOUT;
        }
        constexpr timespec Pause{.tv_sec = 0, .tv_nsec = 1000000};
        nanosleep(&Pause, nullptr);
    }
}
