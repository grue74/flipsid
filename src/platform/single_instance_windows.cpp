// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// SingleInstance on Windows: a named pipe, \\.\pipe\flipsid-<hash>. The first instance
// creates it with FILE_FLAG_FIRST_PIPE_INSTANCE, so a second process's create fails and
// it becomes the client; a stale pipe can't exist (the kernel removes it with its
// process). The listener waits in ConnectNamedPipe with an event (overlapped), beside a
// stop event the destructor sets.

#include <flipsid/platform/single_instance.h>

#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace flipsid::platform {

namespace {

std::string hashOf(const std::filesystem::path& directory)
{
    const std::string text = directory.lexically_normal().generic_string();
    std::uint64_t h = 1469598103934665603ULL;
    for (const unsigned char c : text) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(h));
    return hex;
}

std::string pipeName(const std::filesystem::path& directory)
{
    return "\\\\.\\pipe\\flipsid-" + hashOf(directory);
}

// Hands the message to the pipe's server: true when it acknowledged. Not CallNamedPipe:
// it puts the handle in message read mode, which a byte pipe refuses, so every hand-over
// failed and each launch ran alone (#475).
bool forward(const std::string& name, const std::string& message)
{
    // Every instance may be serving another launch: wait for one to come free, for 2 s in
    // all. A free one isn't reserved for us, so another launch can take it first.
    const ULONGLONG deadline = GetTickCount64() + 2000;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (;;) {
        pipe = CreateFileA(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0,
                           nullptr);
        if (pipe != INVALID_HANDLE_VALUE) {
            break;
        }
        const ULONGLONG now = GetTickCount64();
        if (GetLastError() != ERROR_PIPE_BUSY || now >= deadline) {
            return false;
        }
        WaitNamedPipeA(name.c_str(), static_cast<DWORD>(deadline - now));
    }
    // Windows lets the process the user just started take the foreground, not the one
    // already running, whose raise would only flash its taskbar button: pass the right on.
    ULONG server = 0;
    if (GetNamedPipeServerProcessId(pipe, &server)) {
        AllowSetForegroundWindow(server);
    }
    const std::string line = message + "\n";
    DWORD written = 0;
    char ack = 0;
    DWORD got = 0;
    const bool ok = WriteFile(pipe, line.data(), static_cast<DWORD>(line.size()), &written, nullptr) != 0 &&
                    written == line.size() && ReadFile(pipe, &ack, 1, &got, nullptr) != 0 && got == 1;
    CloseHandle(pipe);
    return ok;
}

} // namespace

struct SingleInstance::Impl {
    std::string name;
    HANDLE stopEvent = nullptr;
    std::function<void()> wake;
    std::thread thread;
    std::mutex mutex;
    std::vector<std::string> messages;

    ~Impl()
    {
        if (thread.joinable()) {
            SetEvent(stopEvent);
            thread.join();
        }
        if (stopEvent != nullptr) {
            CloseHandle(stopEvent);
        }
    }

    HANDLE makePipe(bool first)
    {
        return CreateNamedPipeA(name.c_str(),
                                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
                                    (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT |
                                    PIPE_REJECT_REMOTE_CLIENTS,
                                PIPE_UNLIMITED_INSTANCES, 256, 64 * 1024, 0, nullptr);
    }

    // One client: its line, then the ack.
    void serve(HANDLE pipe)
    {
        std::string line;
        char buffer[4096];
        for (;;) {
            DWORD got = 0;
            OVERLAPPED io{};
            io.hEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
            if (io.hEvent == nullptr) {
                return;
            }
            bool ok = ReadFile(pipe, buffer, sizeof(buffer), nullptr, &io) != 0 ||
                      GetLastError() == ERROR_IO_PENDING;
            if (ok) {
                // A client that says nothing shouldn't hold the listener.
                if (WaitForSingleObject(io.hEvent, 2000) != WAIT_OBJECT_0) {
                    CancelIo(pipe);
                    ok = false;
                } else {
                    ok = GetOverlappedResult(pipe, &io, &got, FALSE) != 0;
                }
            }
            CloseHandle(io.hEvent);
            if (!ok || got == 0) {
                return;
            }
            line.append(buffer, got);
            if (const std::size_t end = line.find('\n'); end != std::string::npos) {
                line.resize(end);
                break;
            }
            if (line.size() > 64 * 1024) {
                return;
            }
        }
        {
            const std::lock_guard<std::mutex> lock(mutex);
            messages.push_back(line);
        }
        const char ack = '\n';
        DWORD written = 0;
        OVERLAPPED io{};
        io.hEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        if (io.hEvent != nullptr) {
            if (WriteFile(pipe, &ack, 1, nullptr, &io) != 0 || GetLastError() == ERROR_IO_PENDING) {
                if (WaitForSingleObject(io.hEvent, 2000) == WAIT_OBJECT_0) {
                    GetOverlappedResult(pipe, &io, &written, FALSE);
                }
            }
            CloseHandle(io.hEvent);
        }
        FlushFileBuffers(pipe);
        if (wake) {
            wake();
        }
    }

    void listenLoop(HANDLE firstPipe)
    {
        HANDLE pipe = firstPipe;
        while (pipe != INVALID_HANDLE_VALUE) {
            OVERLAPPED io{};
            io.hEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
            if (io.hEvent == nullptr) {
                CloseHandle(pipe);
                return;
            }
            bool connected = false;
            if (ConnectNamedPipe(pipe, &io) != 0) {
                connected = true;
            } else {
                const DWORD error = GetLastError();
                if (error == ERROR_PIPE_CONNECTED) {
                    connected = true;
                } else if (error == ERROR_IO_PENDING) {
                    HANDLE handles[2] = {io.hEvent, stopEvent};
                    const DWORD which = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
                    if (which == WAIT_OBJECT_0) {
                        DWORD ignored = 0;
                        connected = GetOverlappedResult(pipe, &io, &ignored, FALSE) != 0;
                    } else {
                        CancelIo(pipe);
                    }
                }
            }
            CloseHandle(io.hEvent);
            if (WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0) {
                CloseHandle(pipe);
                return;
            }
            // The next client's instance before this one closes: with none open for a
            // moment, a launch then would make the pipe anew and run as a second primary.
            const HANDLE next = makePipe(false);
            if (connected) {
                serve(pipe);
                DisconnectNamedPipe(pipe);
            }
            CloseHandle(pipe);
            pipe = next;
        }
    }
};

std::unique_ptr<SingleInstance> SingleInstance::claim(const std::filesystem::path& directory,
                                                      const std::string& message,
                                                      std::function<void()> wake)
{
    std::unique_ptr<SingleInstance> instance(new SingleInstance);
    const std::string name = pipeName(directory);
    auto impl = std::make_unique<Impl>();
    impl->name = name;
    impl->wake = std::move(wake);

    for (int attempt = 0; attempt < 2; ++attempt) {
        const HANDLE pipe = impl->makePipe(true);
        if (pipe != INVALID_HANDLE_VALUE) {
            impl->stopEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
            if (impl->stopEvent == nullptr) {
                CloseHandle(pipe);
                return instance; // Alone
            }
            Impl* raw = impl.get();
            impl->thread = std::thread([raw, pipe] { raw->listenLoop(pipe); });
            instance->impl_ = std::move(impl);
            instance->role_ = Role::Primary;
            return instance;
        }
        const DWORD error = GetLastError();
        if (error != ERROR_ACCESS_DENIED && error != ERROR_PIPE_BUSY) {
            return instance; // Alone
        }
        // Someone has it: hand the message over. Should it have just quit, the second
        // attempt makes the pipe.
        if (forward(name, message)) {
            instance->role_ = Role::Forwarded;
            return instance;
        }
    }
    return instance;
}

SingleInstance::~SingleInstance() = default;

std::vector<std::string> SingleInstance::takeMessages()
{
    if (!impl_) {
        return {};
    }
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    std::vector<std::string> taken;
    taken.swap(impl_->messages);
    return taken;
}

std::string SingleInstance::endpointName(const std::filesystem::path& directory)
{
    return pipeName(directory);
}

} // namespace flipsid::platform
