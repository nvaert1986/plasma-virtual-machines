// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Stands in for the program of KIO that loads a worker. That one was not built with a sanitizer, so it cannot load a
// worker that was. KIO finds this one because it is beside the test.

#include <cstdio>
#include <dlfcn.h>

int main(int argc, char **argv)
{
    using Main = int (*)(int, char **);
    void *worker = argc < 5 ? nullptr : ::dlopen(argv[1], RTLD_NOW);
    auto *start = worker == nullptr ? nullptr : reinterpret_cast<Main>(::dlsym(worker, "kdemain"));
    if (start == nullptr) {
        (void)std::fprintf(stderr, "no worker\n");
        return 1;
    }
    return start(argc - 1, argv + 1);
}
