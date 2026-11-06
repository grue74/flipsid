// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/platform/thread_priority.h>

#include <cstdio>

#if defined(__APPLE__)
#include <pthread.h>
#include <sys/qos.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <avrt.h>
#endif

namespace flipsid::platform {

TimeCriticalThread::TimeCriticalThread() noexcept
{
#if defined(__APPLE__)
    if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0) {
        std::snprintf(without_, sizeof(without_), "QoS user-interactive");
    }
#elif defined(_WIN32)
    // What the thread has between MMCSS registrations, and when MMCSS refuses (its service
    // stopped, or the task missing from the registry). Alone it wasn't enough: a laptop
    // busy with a browser glitched a HardSID at 12 % load.
    if (SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) != 0) {
        std::snprintf(without_, sizeof(without_), "THREAD_PRIORITY_HIGHEST");
    }
#endif
    std::snprintf(withMmcss_, sizeof(withMmcss_), "%s, MMCSS Pro Audio", without_);
}

TimeCriticalThread::~TimeCriticalThread()
{
    setMmcss(false);
}

void TimeCriticalThread::setMmcss(bool on) noexcept
{
#if defined(_WIN32)
    if (on == mmcss() || (on && refused_)) {
        return;
    }
    if (on) {
        DWORD taskIndex = 0;
        mmcss_ = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
        if (mmcss_ == nullptr) {
            // Once at most, so the formatting is no worry here.
            refused_ = true;
            const unsigned long error = GetLastError();
            char base[sizeof(without_)];
            std::snprintf(base, sizeof(base), "%s", without_);
            std::snprintf(without_, sizeof(without_), "%s (MMCSS refused, error %lu)", base, error);
        }
    } else {
        // The thread returns to the priority it had before: HIGHEST.
        AvRevertMmThreadCharacteristics(mmcss_);
        mmcss_ = nullptr;
    }
#else
    (void)on;
    (void)refused_;
#endif
}

} // namespace flipsid::platform
