// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// SingleInstance on macOS and Linux: a Unix stream socket, $TMPDIR/flipsid-<hash>.sock
// (/tmp without TMPDIR). The listener polls the socket and a pipe that the destructor
// writes to, since closing a listening socket doesn't wake accept() everywhere (macOS).

#include <flipsid/platform/single_instance.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace flipsid::platform {

namespace {

// FNV-1a of the directory's path: 16 hex digits, short enough for sockaddr_un.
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

std::string socketPath(const std::filesystem::path& directory)
{
    const char* tmp = std::getenv("TMPDIR");
    std::string dir = tmp != nullptr && *tmp != '\0' ? tmp : "/tmp";
    if (dir.back() != '/') {
        dir += '/';
    }
    return dir + "flipsid-" + hashOf(directory) + ".sock";
}

bool fillAddress(sockaddr_un& address, const std::string& path)
{
    std::memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) {
        return false;
    }
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    return true;
}

// Writes all of `text`, then a newline; true when it all went.
bool writeLine(int fd, const std::string& text)
{
    std::string line = text;
    line += '\n';
    std::size_t done = 0;
    while (done < line.size()) {
        const ssize_t n = ::write(fd, line.data() + done, line.size() - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    return true;
}

// One byte within `timeoutMs`.
bool readAck(int fd, int timeoutMs)
{
    pollfd p{fd, POLLIN, 0};
    if (::poll(&p, 1, timeoutMs) <= 0) {
        return false;
    }
    char byte = 0;
    return ::read(fd, &byte, 1) == 1;
}

// Hands the message to a listener at `path`: true when it acknowledged.
bool forward(const std::string& path, const std::string& message)
{
    sockaddr_un address{};
    if (!fillAddress(address, path)) {
        return false;
    }
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }
    bool ok = false;
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0) {
        // A listener that's busy or gone: a second's wait, not a hang.
        ok = writeLine(fd, message) && readAck(fd, 2000);
    }
    ::close(fd);
    return ok;
}

} // namespace

struct SingleInstance::Impl {
    int listenFd = -1;
    int wakePipe[2] = {-1, -1};
    std::string path;
    std::function<void()> wake;
    std::thread thread;
    std::mutex mutex;
    std::vector<std::string> messages;

    ~Impl()
    {
        if (thread.joinable()) {
            const char byte = 0;
            (void)!::write(wakePipe[1], &byte, 1);
            thread.join();
        }
        for (const int fd : {listenFd, wakePipe[0], wakePipe[1]}) {
            if (fd >= 0) {
                ::close(fd);
            }
        }
        if (!path.empty()) {
            ::unlink(path.c_str());
        }
    }

    // One connection: its line, then the ack.
    void serve(int fd)
    {
        std::string line;
        char buffer[4096];
        // A client that connects and says nothing shouldn't hold the listener: a short
        // wait per read.
        for (;;) {
            pollfd p{fd, POLLIN, 0};
            if (::poll(&p, 1, 2000) <= 0) {
                ::close(fd);
                return;
            }
            const ssize_t n = ::read(fd, buffer, sizeof(buffer));
            if (n <= 0) {
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                ::close(fd);
                return;
            }
            line.append(buffer, static_cast<std::size_t>(n));
            if (const std::size_t end = line.find('\n'); end != std::string::npos) {
                line.resize(end);
                break;
            }
            if (line.size() > 64 * 1024) { // not one of ours
                ::close(fd);
                return;
            }
        }
        {
            const std::lock_guard<std::mutex> lock(mutex);
            messages.push_back(line);
        }
        const char ack = '\n';
        (void)!::write(fd, &ack, 1);
        ::close(fd);
        if (wake) {
            wake();
        }
    }

    void listenLoop()
    {
        for (;;) {
            pollfd fds[2] = {{listenFd, POLLIN, 0}, {wakePipe[0], POLLIN, 0}};
            if (::poll(fds, 2, -1) < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return;
            }
            if ((fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
                return; // the destructor
            }
            if ((fds[0].revents & POLLIN) != 0) {
                const int fd = ::accept(listenFd, nullptr, nullptr);
                if (fd >= 0) {
                    serve(fd);
                }
            }
        }
    }
};

std::unique_ptr<SingleInstance> SingleInstance::claim(const std::filesystem::path& directory,
                                                      const std::string& message,
                                                      std::function<void()> wake)
{
    std::unique_ptr<SingleInstance> instance(new SingleInstance);
    const std::string path = socketPath(directory);
    sockaddr_un address{};
    if (!fillAddress(address, path)) {
        return instance; // Alone
    }

    // Twice: a running instance answers the first try; a stale socket file (a crash) is
    // removed and bound; and when the bind loses a race with a launch at the same
    // moment, the second try reaches the winner.
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (forward(path, message)) {
            instance->role_ = Role::Forwarded;
            return instance;
        }
        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) {
            return instance;
        }
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        ::unlink(path.c_str()); // no one answered there
        if (::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 &&
            ::listen(fd, 8) == 0) {
            auto impl = std::make_unique<Impl>();
            impl->listenFd = fd;
            impl->path = path;
            impl->wake = std::move(wake);
            if (::pipe(impl->wakePipe) != 0) {
                impl->listenFd = -1;
                ::close(fd);
                ::unlink(path.c_str());
                return instance;
            }
            ::fcntl(impl->wakePipe[0], F_SETFD, FD_CLOEXEC);
            ::fcntl(impl->wakePipe[1], F_SETFD, FD_CLOEXEC);
            Impl* raw = impl.get();
            impl->thread = std::thread([raw] { raw->listenLoop(); });
            instance->impl_ = std::move(impl);
            instance->role_ = Role::Primary;
            return instance;
        }
        ::close(fd);
        if (errno != EADDRINUSE) {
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
    return socketPath(directory);
}

} // namespace flipsid::platform
