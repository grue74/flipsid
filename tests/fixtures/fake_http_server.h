// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// In-process HTTP servers on 127.0.0.1 that answer with scripted bytes: FakeServer one
// connection (the HTTP client's tests, ultimate_http_test.cpp), SeriesServer several in
// turn (the downloader's and the updater's, hvsc_*_test.cpp). No network needed.

#pragma once

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace flipsid::test {

using namespace std::chrono_literals;

#ifdef _WIN32
using SocketHandle = SOCKET;
inline constexpr SocketHandle noSocket = INVALID_SOCKET;
inline void closeSocket(SocketHandle s) { closesocket(s); }
inline int pollSocket(SocketHandle s, int ms)
{
    WSAPOLLFD p{};
    p.fd = s;
    p.events = POLLRDNORM;
    return WSAPoll(&p, 1, ms);
}
struct NetInit {
    NetInit()
    {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~NetInit() { WSACleanup(); }
};
#else
using SocketHandle = int;
inline constexpr SocketHandle noSocket = -1;
inline void closeSocket(SocketHandle s) { ::close(s); }
inline int pollSocket(SocketHandle s, int ms)
{
    pollfd p{};
    p.fd = s;
    p.events = POLLIN;
    return ::poll(&p, 1, ms);
}
// Nothing to start outside Windows; the constructor only keeps uses alike on both.
struct NetInit {
    NetInit() {}
};
#endif

// A listening socket on 127.0.0.1 with a port the OS picked.
inline SocketHandle listenOnLoopback(std::uint16_t& port)
{
    const SocketHandle s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    REQUIRE(s != noSocket);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    REQUIRE(::bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0);
    REQUIRE(::listen(s, 4) == 0);
    socklen_t length = sizeof address;
    REQUIRE(::getsockname(s, reinterpret_cast<sockaddr*>(&address), &length) == 0);
    port = ntohs(address.sin_port);
    return s;
}

#if defined(MSG_NOSIGNAL)
inline constexpr int sendFlags = MSG_NOSIGNAL;
#else
inline constexpr int sendFlags = 0;
#endif

// Accepts one connection, reads the request (head plus Content-Length bytes), then sends
// `reply` and closes, or with `silent` keeps the connection open without a word until the
// server is destroyed. Every wait is sliced so the destructor never hangs.
class FakeServer {
public:
    explicit FakeServer(std::string reply, bool silent = false)
        : FakeServer(std::vector<std::string>{std::move(reply)}, silent)
    {
    }
    // Sends the pieces with a pause between them, so the client gets them in separate reads.
    explicit FakeServer(std::vector<std::string> pieces, bool silent = false)
        : pieces_(std::move(pieces)), silent_(silent)
    {
        listener_ = listenOnLoopback(port_);
        thread_ = std::thread([this] { run(); });
    }
    ~FakeServer()
    {
        stop_ = true;
        thread_.join();
        closeSocket(listener_);
    }
    FakeServer(const FakeServer&) = delete;
    FakeServer& operator=(const FakeServer&) = delete;

    std::uint16_t port() const { return port_; }
    std::string request() const
    {
        std::lock_guard lock(mutex_);
        return request_;
    }

private:
    void run()
    {
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        SocketHandle client = noSocket;
        while (!stop_ && std::chrono::steady_clock::now() < deadline) {
            if (pollSocket(listener_, 20) > 0) {
                client = ::accept(listener_, nullptr, nullptr);
                break;
            }
        }
        if (client == noSocket)
            return;
#if defined(SO_NOSIGPIPE)
        // The client may close first (it refuses a reply); that mustn't kill the test run.
        int on = 1;
        setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif

        std::string received;
        char buffer[4096];
        while (!stop_ && std::chrono::steady_clock::now() < deadline && !complete(received)) {
            if (pollSocket(client, 20) <= 0)
                continue;
            const auto got = ::recv(client, buffer, static_cast<int>(sizeof buffer), 0);
            if (got <= 0)
                break;
            received.append(buffer, static_cast<std::size_t>(got));
        }
        {
            std::lock_guard lock(mutex_);
            request_ = received;
        }
        if (silent_) {
            while (!stop_ && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(10ms);
        } else {
            bool first = true;
            for (const std::string& piece : pieces_) {
                if (!first)
                    std::this_thread::sleep_for(30ms);
                first = false;
                std::string_view rest = piece;
                while (!rest.empty()) {
                    const auto sent = ::send(client, rest.data(), static_cast<int>(rest.size()), sendFlags);
                    if (sent <= 0)
                        break;
                    rest.remove_prefix(static_cast<std::size_t>(sent));
                }
            }
        }
        closeSocket(client);
    }

    static bool complete(const std::string& received)
    {
        const std::size_t end = received.find("\r\n\r\n");
        if (end == std::string::npos)
            return false;
        std::size_t length = 0;
        const std::size_t at = received.find("Content-Length: ");
        if (at != std::string::npos && at < end)
            length = std::stoul(received.substr(at + 16));
        return received.size() >= end + 4 + length;
    }

    NetInit net_;
    std::vector<std::string> pieces_;
    bool silent_;
    std::uint16_t port_ = 0;
    SocketHandle listener_ = noSocket;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::string request_;
    std::thread thread_;
};


// FakeServer for several connections in turn on one port: the n-th gets the n-th reply.
class SeriesServer {
public:
    explicit SeriesServer(std::vector<std::string> replies) : replies_(std::move(replies))
    {
        listener_ = listenOnLoopback(port_);
        thread_ = std::thread([this] { run(); });
    }
    ~SeriesServer()
    {
        stop_ = true;
        thread_.join();
        closeSocket(listener_);
    }
    SeriesServer(const SeriesServer&) = delete;
    SeriesServer& operator=(const SeriesServer&) = delete;

    std::string url(const std::string& path = "/HVSC/file.7z") const
    {
        return "http://127.0.0.1:" + std::to_string(port_) + path;
    }
    std::vector<std::string> requests() const
    {
        std::lock_guard lock(mutex_);
        return requests_;
    }

private:
    void run()
    {
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        for (const std::string& reply : replies_) {
            SocketHandle client = noSocket;
            while (!stop_ && std::chrono::steady_clock::now() < deadline) {
                if (pollSocket(listener_, 20) > 0) {
                    client = ::accept(listener_, nullptr, nullptr);
                    break;
                }
            }
            if (client == noSocket) {
                return;
            }
#if defined(SO_NOSIGPIPE)
            int on = 1;
            setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
            std::string received;
            char buffer[4096];
            while (!stop_ && std::chrono::steady_clock::now() < deadline &&
                   received.find("\r\n\r\n") == std::string::npos) {
                if (pollSocket(client, 20) <= 0) {
                    continue;
                }
                const auto got = ::recv(client, buffer, static_cast<int>(sizeof buffer), 0);
                if (got <= 0) {
                    break;
                }
                received.append(buffer, static_cast<std::size_t>(got));
            }
            {
                std::lock_guard lock(mutex_);
                requests_.push_back(received);
            }
            std::string_view rest = reply;
            while (!rest.empty()) {
                const auto sent = ::send(client, rest.data(), static_cast<int>(rest.size()), sendFlags);
                if (sent <= 0) {
                    break;
                }
                rest.remove_prefix(static_cast<std::size_t>(sent));
            }
            closeSocket(client);
        }
    }

    NetInit net_;
    std::vector<std::string> replies_;
    std::uint16_t port_ = 0;
    SocketHandle listener_ = noSocket;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::vector<std::string> requests_;
    std::thread thread_;
};

} // namespace flipsid::test
