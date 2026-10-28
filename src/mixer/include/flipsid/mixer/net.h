// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The few socket calls the mixer controller needs, over BSD sockets and Winsock: a UDP
// socket for OSC and a TCP line connection for Yamaha's RCP. Blocking only up to the
// timeouts given, never longer. Public so the tests can stand in for a mixer.

#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::mixer::net {

#ifdef _WIN32
using SocketHandle = std::uintptr_t; // SOCKET
#else
using SocketHandle = int;
#endif

// A UDP socket. Movable, closes itself.
class UdpSocket {
public:
    UdpSocket() = default;
    ~UdpSocket();
    UdpSocket(UdpSocket&& other) noexcept;
    UdpSocket& operator=(UdpSocket&& other) noexcept;
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    // Sends to and receives from host:port only. false with the reason in error when the
    // name doesn't resolve or the socket can't be made.
    bool connect(const std::string& host, std::uint16_t port, std::string& error);
    // Listens on 127.0.0.1 (port 0: any free one), for tests; port() says which.
    bool bindLoopback(std::uint16_t port, std::string& error);
    std::uint16_t port() const;
    bool isOpen() const { return open_; }

    bool send(std::string_view packet, std::string& error);
    // One datagram, or nullopt when none came within the timeout. `from` (if given) gets
    // the sender for sendTo().
    struct Peer {
        std::uint32_t ipv4 = 0; // host order
        std::uint16_t port = 0;
    };
    std::optional<std::string> receive(std::chrono::milliseconds timeout, Peer* from = nullptr);
    bool sendTo(std::string_view packet, const Peer& to);

    void close();

private:
    SocketHandle socket_{};
    bool open_ = false;
};

// A TCP connection carrying '\n'-terminated lines.
class TcpLines {
public:
    TcpLines() = default;
    ~TcpLines();
    TcpLines(const TcpLines&) = delete;
    TcpLines& operator=(const TcpLines&) = delete;

    bool connect(const std::string& host, std::uint16_t port, std::chrono::milliseconds timeout,
                 std::string& error);
    bool isOpen() const { return open_; }
    bool send(std::string_view text, std::string& error);
    // The next line without its '\n', or nullopt when none is complete within the timeout
    // (or the connection closed: isOpen() then says false).
    std::optional<std::string> readLine(std::chrono::milliseconds timeout);
    void close();

private:
    SocketHandle socket_{};
    bool open_ = false;
    std::string buffer_;
};

} // namespace flipsid::mixer::net
