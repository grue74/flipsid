// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// ultimate's REST calls as a device sees them: a loopback server answers each connection
// with a scripted reply and keeps the request, so the test checks the method, the encoded
// path and query, the X-Password header, the upload, and how the device's answers read as
// errors. No network needed.

#include <flipsid/ultimate/device_api.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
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

namespace flipsid {
namespace {

using namespace std::chrono_literals;

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle noSocket = INVALID_SOCKET;
void closeSocket(SocketHandle s) { closesocket(s); }
int pollSocket(SocketHandle s, int ms)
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
constexpr SocketHandle noSocket = -1;
void closeSocket(SocketHandle s) { ::close(s); }
int pollSocket(SocketHandle s, int ms)
{
    pollfd p{};
    p.fd = s;
    p.events = POLLIN;
    return ::poll(&p, 1, ms);
}
struct NetInit {
    NetInit() {}
};
#endif

#if defined(MSG_NOSIGNAL)
constexpr int sendFlags = MSG_NOSIGNAL;
#else
constexpr int sendFlags = 0;
#endif

// Answers connection i with replies[i], one connection after another, and keeps each
// request. Every wait is sliced so the destructor never hangs.
class FakeUltimate {
public:
    explicit FakeUltimate(std::vector<std::string> replies) : replies_(std::move(replies))
    {
        listener_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        REQUIRE(listener_ != noSocket);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        REQUIRE(::bind(listener_, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0);
        REQUIRE(::listen(listener_, 4) == 0);
        socklen_t length = sizeof address;
        REQUIRE(::getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &length) == 0);
        port_ = ntohs(address.sin_port);
        thread_ = std::thread([this] { run(); });
    }
    ~FakeUltimate()
    {
        stop_ = true;
        thread_.join();
        closeSocket(listener_);
    }
    FakeUltimate(const FakeUltimate&) = delete;
    FakeUltimate& operator=(const FakeUltimate&) = delete;

    std::uint16_t port() const { return port_; }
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
            while (!stop_ && std::chrono::steady_clock::now() < deadline && !complete(received)) {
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
                const auto sent =
                    ::send(client, rest.data(), static_cast<int>(rest.size()), sendFlags);
                if (sent <= 0) {
                    break;
                }
                rest.remove_prefix(static_cast<std::size_t>(sent));
            }
            closeSocket(client);
        }
    }

    static bool complete(const std::string& received)
    {
        const std::size_t end = received.find("\r\n\r\n");
        if (end == std::string::npos) {
            return false;
        }
        std::size_t length = 0;
        const std::size_t at = received.find("Content-Length: ");
        if (at != std::string::npos && at < end) {
            length = std::stoul(received.substr(at + 16));
        }
        return received.size() >= end + 4 + length;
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

std::string reply(int status, const std::string& body, const char* type = "application/json")
{
    std::string text = "HTTP/1.1 " + std::to_string(status) + " X\r\n";
    if (!body.empty()) {
        text += std::string("Content-Type: ") + type + "\r\n";
    }
    text += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    return text;
}

const std::string okJson = reply(200, R"({"errors":[]})");

constexpr http::Timeouts fast{1000ms, 2000ms};

std::unique_ptr<ultimate::DeviceApi> apiFor(const FakeUltimate& server, std::string password,
                                            const http::CancelToken* cancel = nullptr)
{
    return ultimate::makeRestApi({"127.0.0.1", server.port(), std::move(password)}, fast, cancel);
}

std::string firstLine(const std::string& request)
{
    return request.substr(0, request.find("\r\n"));
}

TEST_CASE("ultimate REST: the calls as the device sees them")
{
    const std::string info = R"({"product":"Ultimate 64 Elite","firmware_version":"3.15a"})";
    FakeUltimate server({reply(200, info), reply(200, R"({"Audio Mixer":{}})"), okJson, okJson,
                         okJson, reply(200, std::string(1, '\x01'), "application/octet-stream")});
    auto api = apiFor(server, "pa ss");

    ultimate::ApiResult result = api->info();
    CHECK(result.ok());
    CHECK(result.status == 200);
    CHECK(result.body == info);
    CHECK(result.error.empty());

    CHECK(api->configItem("U64 Specific Settings", "System Mode").ok());
    // The leading space of " 0 dB" survives as %20.
    CHECK(api->setConfigItem("Audio Mixer", "Vol Master", " 0 dB").ok());

    const std::vector<std::uint8_t> tune = {'P', 'S', 'I', 'D', 0x00, 0xFF};
    CHECK(api->sidplay(tune, "Commando.sid", 2).ok());
    CHECK(api->reset().ok());
    result = api->readMemory(0x02A6, 1);
    CHECK(result.ok());
    CHECK(result.body == std::string(1, '\x01'));

    const auto requests = server.requests();
    REQUIRE(requests.size() == 6);
    CHECK(firstLine(requests[0]) == "GET /v1/info HTTP/1.1");
    CHECK(firstLine(requests[1]) ==
          "GET /v1/configs/U64%20Specific%20Settings/System%20Mode HTTP/1.1");
    CHECK(firstLine(requests[2]) ==
          "PUT /v1/configs/Audio%20Mixer/Vol%20Master?value=%200%20dB HTTP/1.1");
    CHECK(firstLine(requests[3]) == "POST /v1/runners:sidplay?songnr=2 HTTP/1.1");
    CHECK(requests[3].find("Content-Type: multipart/form-data; boundary=") != std::string::npos);
    CHECK(requests[3].find("name=\"file\"; filename=\"Commando.sid\"") != std::string::npos);
    CHECK(requests[3].find(std::string("PSID\0\xFF", 6)) != std::string::npos);
    CHECK(firstLine(requests[4]) == "PUT /v1/machine:reset HTTP/1.1");
    CHECK(firstLine(requests[5]) == "GET /v1/machine:readmem?address=02A6&length=1 HTTP/1.1");
    for (const std::string& request : requests) {
        CHECK(request.find("\r\nX-Password: pa ss\r\n") != std::string::npos);
    }
}

TEST_CASE("ultimate REST: the header goes without a password too")
{
    // Firmware 3.12-3.14e with a password set crashes into strcmp(NULL) without it.
    FakeUltimate server({okJson});
    CHECK(apiFor(server, "")->reset().ok());
    const auto requests = server.requests();
    REQUIRE(requests.size() == 1);
    CHECK(requests[0].find("\r\nX-Password: \r\n") != std::string::npos);
}

TEST_CASE("ultimate REST: the device's refusals")
{
    FakeUltimate server({reply(403, R"({"errors":["Forbidden."]})"), reply(404, ""),
                         reply(404, ""),
                         reply(415, R"({"errors":["SID File Memory Rollover"]})"),
                         reply(500, "oops")});
    auto api = apiFor(server, "wrong");

    ultimate::ApiResult result = api->info();
    CHECK_FALSE(result.ok());
    CHECK(result.failure == http::Failure::None);
    CHECK(result.status == 403);
    CHECK(result.error == "HTTP 403: Forbidden (wrong or missing password?)");
    CHECK(result.error.find("wrong\"") == std::string::npos);

    result = api->info();
    CHECK(result.status == 404);
    CHECK(result.error == "firmware 3.11 or older (no /v1/info)");

    result = api->readMemory(0xD800, 1000);
    CHECK(result.error == "HTTP 404: not available on this firmware or product");

    const std::vector<std::uint8_t> tune = {'P', 'S', 'I', 'D'};
    result = api->sidplay(tune, "Sorex.sid", 0);
    CHECK(result.status == 415);
    CHECK(result.error == "HTTP 415: SID File Memory Rollover");

    result = api->reset();
    CHECK(result.error == "HTTP 500");
}

TEST_CASE("ultimate REST: no device, and cancelled")
{
    std::uint16_t port = 0;
    {
        // A port that was just free: nothing listens there now.
        FakeUltimate server({});
        port = server.port();
    }
    // Windows retries a refused SYN on loopback for about 2 s before it gives up.
    auto api = ultimate::makeRestApi({"127.0.0.1", port, ""}, {5000ms, 2000ms}, nullptr);
    ultimate::ApiResult result = api->info();
    CHECK_FALSE(result.ok());
    CHECK(result.failure == http::Failure::Connect);
    CHECK_FALSE(result.error.empty());

    http::CancelToken cancel;
    cancel.cancel();
    api = ultimate::makeRestApi({"127.0.0.1", port, ""}, fast, &cancel);
    result = api->info();
    CHECK(result.cancelled());
    CHECK_FALSE(result.ok());
}

} // namespace
} // namespace flipsid
