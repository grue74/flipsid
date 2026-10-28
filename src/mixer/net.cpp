// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/mixer/net.h>

#include <cerrno>
#include <cstring>
#include <system_error>
#include <utility>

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
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace flipsid::mixer::net {

namespace {

#ifdef _WIN32
using Native = SOCKET;
constexpr Native invalidSocket = INVALID_SOCKET;

int lastSocketError() { return WSAGetLastError(); }
bool inProgress(int error) { return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS; }
void closeNative(Native s) { closesocket(s); }
int pollSockets(WSAPOLLFD* fds, ULONG count, int timeoutMs) { return WSAPoll(fds, count, timeoutMs); }
using PollFd = WSAPOLLFD;

// Winsock needs WSAStartup before the first call; a function-local static makes it once
// and thread-safe, as http.cpp does. Never cleaned up: the process ends first.
bool startWinsock(std::string& error)
{
    static const int result = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data);
    }();
    if (result != 0) {
        error = "can't start Winsock: " + std::system_category().message(result);
        return false;
    }
    return true;
}

bool setNonBlocking(Native s)
{
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
}
#else
using Native = int;
constexpr Native invalidSocket = -1;

int lastSocketError() { return errno; }
bool inProgress(int error) { return error == EINPROGRESS || error == EAGAIN; }
void closeNative(Native s) { ::close(s); }
int pollSockets(pollfd* fds, nfds_t count, int timeoutMs) { return ::poll(fds, count, timeoutMs); }
using PollFd = pollfd;
bool startWinsock(std::string&) { return true; }

bool setNonBlocking(Native s)
{
    const int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
#endif

#if defined(MSG_NOSIGNAL)
constexpr int sendFlags = MSG_NOSIGNAL;
#else
constexpr int sendFlags = 0;
#endif

Native native(SocketHandle s) { return static_cast<Native>(s); }

std::string socketError(int error)
{
    return std::system_category().message(error);
}

// IPv4 only: the mixers on a stage network are, and it keeps the replies' sender simple.
bool resolve(const std::string& host, std::uint16_t port, int type, sockaddr_in& address, std::string& error)
{
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = type;
    addrinfo* found = nullptr;
    const std::string service = std::to_string(port);
    const int result = getaddrinfo(host.c_str(), service.c_str(), &hints, &found);
    if (result != 0 || found == nullptr) {
        error = "can't find " + host + ": " + gai_strerror(result);
        return false;
    }
    std::memcpy(&address, found->ai_addr, sizeof(address));
    freeaddrinfo(found);
    return true;
}

// Waits for the socket to be readable (or writable); false on a timeout.
bool waitFor(SocketHandle s, bool write, std::chrono::milliseconds timeout)
{
    PollFd fd{};
    fd.fd = native(s);
    fd.events = write ? POLLOUT : POLLIN;
    const int timeoutMs = static_cast<int>(std::max<std::int64_t>(timeout.count(), 0));
    int result = 0;
    do {
        result = pollSockets(&fd, 1, timeoutMs);
    } while (result < 0 && lastSocketError() == EINTR);
    return result > 0;
}

} // namespace

UdpSocket::~UdpSocket()
{
    close();
}

UdpSocket::UdpSocket(UdpSocket&& other) noexcept
    : socket_(other.socket_), open_(std::exchange(other.open_, false))
{
}

UdpSocket& UdpSocket::operator=(UdpSocket&& other) noexcept
{
    if (this != &other) {
        close();
        socket_ = other.socket_;
        open_ = std::exchange(other.open_, false);
    }
    return *this;
}

bool UdpSocket::connect(const std::string& host, std::uint16_t port, std::string& error)
{
    close();
    if (!startWinsock(error)) {
        return false;
    }
    sockaddr_in address{};
    if (!resolve(host, port, SOCK_DGRAM, address, error)) {
        return false;
    }
    const Native s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == invalidSocket) {
        error = "can't make a UDP socket: " + socketError(lastSocketError());
        return false;
    }
    if (::connect(s, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
        error = "can't reach " + host + ": " + socketError(lastSocketError());
        closeNative(s);
        return false;
    }
    socket_ = static_cast<SocketHandle>(s);
    open_ = true;
    return true;
}

bool UdpSocket::bindLoopback(std::uint16_t port, std::string& error)
{
    close();
    if (!startWinsock(error)) {
        return false;
    }
    const Native s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == invalidSocket) {
        error = "can't make a UDP socket: " + socketError(lastSocketError());
        return false;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
        error = "can't listen on port " + std::to_string(port) + ": " + socketError(lastSocketError());
        closeNative(s);
        return false;
    }
    socket_ = static_cast<SocketHandle>(s);
    open_ = true;
    return true;
}

std::uint16_t UdpSocket::port() const
{
    if (!open_) {
        return 0;
    }
    sockaddr_in address{};
    socklen_t size = sizeof(address);
    if (getsockname(native(socket_), reinterpret_cast<sockaddr*>(&address), &size) != 0) {
        return 0;
    }
    return ntohs(address.sin_port);
}

bool UdpSocket::send(std::string_view packet, std::string& error)
{
    if (!open_) {
        error = "not connected";
        return false;
    }
    const auto sent = ::send(native(socket_), packet.data(), static_cast<int>(packet.size()), sendFlags);
    if (sent < 0 || static_cast<std::size_t>(sent) != packet.size()) {
        error = socketError(lastSocketError());
        return false;
    }
    return true;
}

std::optional<std::string> UdpSocket::receive(std::chrono::milliseconds timeout, Peer* from)
{
    if (!open_ || !waitFor(socket_, false, timeout)) {
        return std::nullopt;
    }
    char buffer[1536];
    sockaddr_in sender{};
    socklen_t size = sizeof(sender);
    const auto got = ::recvfrom(native(socket_), buffer, static_cast<int>(sizeof(buffer)), 0,
                                reinterpret_cast<sockaddr*>(&sender), &size);
    // A connected UDP socket gets the ICMP "port unreachable" of an earlier send here as
    // an error: nothing to read, and nothing to do but wait for the next.
    if (got < 0) {
        return std::nullopt;
    }
    if (from != nullptr) {
        from->ipv4 = ntohl(sender.sin_addr.s_addr);
        from->port = ntohs(sender.sin_port);
    }
    return std::string(buffer, static_cast<std::size_t>(got));
}

bool UdpSocket::sendTo(std::string_view packet, const Peer& to)
{
    if (!open_) {
        return false;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(to.port);
    address.sin_addr.s_addr = htonl(to.ipv4);
    const auto sent = ::sendto(native(socket_), packet.data(), static_cast<int>(packet.size()), sendFlags,
                               reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    return sent >= 0 && static_cast<std::size_t>(sent) == packet.size();
}

void UdpSocket::close()
{
    if (open_) {
        closeNative(native(socket_));
        open_ = false;
    }
}

TcpLines::~TcpLines()
{
    close();
}

bool TcpLines::connect(const std::string& host, std::uint16_t port, std::chrono::milliseconds timeout,
                       std::string& error)
{
    close();
    if (!startWinsock(error)) {
        return false;
    }
    sockaddr_in address{};
    if (!resolve(host, port, SOCK_STREAM, address, error)) {
        return false;
    }
    const Native s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == invalidSocket) {
        error = "can't make a TCP socket: " + socketError(lastSocketError());
        return false;
    }
    // Non-blocking, so a console that's off can't hold the thread for the OS's own
    // connect timeout (a minute or more).
    if (!setNonBlocking(s)) {
        error = "can't make the socket non-blocking";
        closeNative(s);
        return false;
    }
    if (::connect(s, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 &&
        !inProgress(lastSocketError())) {
        error = "can't connect to " + host + ": " + socketError(lastSocketError());
        closeNative(s);
        return false;
    }
    if (!waitFor(static_cast<SocketHandle>(s), true, timeout)) {
        error = "no answer from " + host + ":" + std::to_string(port);
        closeNative(s);
        return false;
    }
    int failure = 0;
    socklen_t size = sizeof(failure);
    getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&failure), &size);
    if (failure != 0) {
        error = "can't connect to " + host + ":" + std::to_string(port) + ": " + socketError(failure);
        closeNative(s);
        return false;
    }
    socket_ = static_cast<SocketHandle>(s);
    open_ = true;
    buffer_.clear();
    return true;
}

bool TcpLines::send(std::string_view text, std::string& error)
{
    while (open_ && !text.empty()) {
        if (!waitFor(socket_, true, std::chrono::milliseconds(500))) {
            error = "the connection is stuck";
            close();
            return false;
        }
        const auto sent = ::send(native(socket_), text.data(), static_cast<int>(text.size()), sendFlags);
        if (sent <= 0) {
            if (sent < 0 && inProgress(lastSocketError())) {
                continue;
            }
            error = "the connection closed: " + socketError(lastSocketError());
            close();
            return false;
        }
        text.remove_prefix(static_cast<std::size_t>(sent));
    }
    if (!open_) {
        error = "not connected";
        return false;
    }
    return true;
}

std::optional<std::string> TcpLines::readLine(std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        if (const std::size_t end = buffer_.find('\n'); end != std::string::npos) {
            std::string line = buffer_.substr(0, end);
            buffer_.erase(0, end + 1);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            return line;
        }
        if (!open_) {
            return std::nullopt;
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (!waitFor(socket_, false, std::max(left, std::chrono::milliseconds(0)))) {
            return std::nullopt;
        }
        char chunk[1024];
        const auto got = ::recv(native(socket_), chunk, static_cast<int>(sizeof(chunk)), 0);
        if (got <= 0) {
            if (got < 0 && inProgress(lastSocketError())) {
                continue;
            }
            close();
            return std::nullopt;
        }
        buffer_.append(chunk, static_cast<std::size_t>(got));
        // A console that never sends '\n' can't make this grow without end.
        if (buffer_.size() > 64 * 1024) {
            buffer_.clear();
        }
    }
}

void TcpLines::close()
{
    if (open_) {
        closeNative(native(socket_));
        open_ = false;
    }
    buffer_.clear();
}

} // namespace flipsid::mixer::net
