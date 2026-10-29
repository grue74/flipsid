// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include "stop.h"

#include <algorithm>
#include <csignal>
#include <thread>

namespace flipsid::record {
namespace {

volatile std::sig_atomic_t stopFlag = 0;

extern "C" void onStopSignal(int)
{
    stopFlag = 1;
}

} // namespace

bool stopRequested() noexcept
{
    return stopFlag != 0;
}

void installStopHandler() noexcept
{
    std::signal(SIGINT, onStopSignal);
    std::signal(SIGTERM, onStopSignal);
#if defined(_WIN32)
    std::signal(SIGBREAK, onStopSignal);
#else
    std::signal(SIGHUP, onStopSignal);
    std::signal(SIGPIPE, SIG_IGN);
#endif
}

bool sleepUnlessStopped(std::chrono::milliseconds duration)
{
    const auto end = std::chrono::steady_clock::now() + duration;
    while (!stopRequested()) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= end) {
            return true;
        }
        std::this_thread::sleep_for(
            std::min<std::chrono::steady_clock::duration>(end - now, std::chrono::milliseconds(20)));
    }
    return false;
}

} // namespace flipsid::record
