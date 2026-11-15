// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// SingleInstance on Windows: a named pipe, \\.\pipe\flipsid-<hash>. The first instance
// creates it with FILE_FLAG_FIRST_PIPE_INSTANCE, so a second process's create fails and
// it becomes the client; a stale pipe can't exist (the kernel removes it with its
// process). The listener waits in ConnectNamedPipe with an event (overlapped), beside a
// stop event the destructor sets.
//
// Not compiled on the development Mac: check it on Windows (#475).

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

// Hands the message to the pipe's server: true when it acknowledged.
bool forward(const std::string& name, const std::string& message)
{
    const std::string line = message + "\n";
    char ack = 0;
    DWORD got = 0;
    // CallNamedPipe opens, writes, reads one answer and closes; it waits up to 2 s for a
    // busy server.
    if (!CallNamedPipeA(name.c_str(), const_cast<char*>(line.data()), static_cast<DWORD>(line.size()),
                        &ack, 1, &got, 2000)) {
        return false;
    }
    return got == 1;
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
            if (connected) {
                serve(pipe);
                DisconnectNamedPipe(pipe);
            }
            CloseHandle(pipe);
            pipe = makePipe(false); // the next client's instance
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
