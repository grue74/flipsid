// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// hardsid: raising libusb's completion thread on Windows (#448), with stand-ins of our own:
// a thread that waits on an I/O completion port as libusb's does, and one that doesn't.

#include <flipsid/hardsid/windows_usb.h>

#include <doctest/doctest.h>

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace flipsid {

TEST_CASE("Only the new threads that wait on a completion port are raised")
{
    using namespace hardsid;

    // Already there before, and waiting on a port: not new, so left alone.
    HANDLE oldPort = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    REQUIRE(oldPort != nullptr);
    std::atomic<HANDLE> oldHandle{nullptr};
    std::thread old([&] {
        HANDLE self = nullptr;
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0,
                        FALSE, DUPLICATE_SAME_ACCESS);
        oldHandle = self;
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED* overlapped = nullptr;
        GetQueuedCompletionStatus(oldPort, &bytes, &key, &overlapped, INFINITE);
    });
    while (oldHandle.load() == nullptr) {
        std::this_thread::yield();
    }
    // Let it reach its wait before the snapshot, as libusb's own does long before any later
    // host is made.
    Sleep(50);

    const std::vector<unsigned long> before = processThreadIds();
    REQUIRE_FALSE(before.empty());

    // New, like libusb's completion thread.
    HANDLE port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    REQUIRE(port != nullptr);
    std::atomic<HANDLE> portHandle{nullptr};
    std::thread onPort([&] {
        HANDLE self = nullptr;
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0,
                        FALSE, DUPLICATE_SAME_ACCESS);
        portHandle = self;
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED* overlapped = nullptr;
        GetQueuedCompletionStatus(port, &bytes, &key, &overlapped, INFINITE);
    });

    // The system's thread pool, which may start workers at the same moment; they idle on
    // a completion port too (as libusb's does), but start in ntdll.
    std::atomic<int> poolRan{0};
    for (int i = 0; i < 8; ++i) {
        TrySubmitThreadpoolCallback(
            [](PTP_CALLBACK_INSTANCE, void* ran) {
                Sleep(20);
                ++*static_cast<std::atomic<int>*>(ran);
            },
            &poolRan, nullptr);
    }

    // New, but waiting on something else, as another of the app's threads starting at the
    // same moment would.
    std::mutex mutex;
    std::condition_variable wake;
    bool done = false;
    std::atomic<HANDLE> otherHandle{nullptr};
    std::thread other([&] {
        HANDLE self = nullptr;
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0,
                        FALSE, DUPLICATE_SAME_ACCESS);
        otherHandle = self;
        std::unique_lock lock(mutex);
        wake.wait(lock, [&] { return done; });
    });
    while (portHandle.load() == nullptr || otherHandle.load() == nullptr || poolRan.load() < 8) {
        std::this_thread::yield();
    }

    CHECK(raiseNewCompletionPortThreads(before) == 1);
    CHECK(GetThreadPriority(portHandle.load()) == THREAD_PRIORITY_TIME_CRITICAL);
    CHECK(GetThreadPriority(otherHandle.load()) == THREAD_PRIORITY_NORMAL);
    CHECK(GetThreadPriority(oldHandle.load()) == THREAD_PRIORITY_NORMAL);

    PostQueuedCompletionStatus(port, 0, 0, nullptr);
    PostQueuedCompletionStatus(oldPort, 0, 0, nullptr);
    {
        std::lock_guard lock(mutex);
        done = true;
    }
    wake.notify_one();
    onPort.join();
    other.join();
    old.join();
    CloseHandle(portHandle.load());
    CloseHandle(otherHandle.load());
    CloseHandle(oldHandle.load());
    CloseHandle(port);
    CloseHandle(oldPort);
}

TEST_CASE("Nothing new waits on a port: none raised, after the patience")
{
    using namespace hardsid;
    const std::vector<unsigned long> before = processThreadIds();
    CHECK(raiseNewCompletionPortThreads(before, 20) == 0);
}

} // namespace flipsid

#endif
