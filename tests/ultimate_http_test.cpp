// SPDX-License-Identifier: GPL-2.0-or-later
//
// ultimate's HTTP client against an in-process loopback server that answers with scripted
// bytes: framing (Content-Length, chunked, until close), statuses, the failures (refused,
// unknown name, no answer, cancel), the request bytes as the server sees them, and the
// encoding helpers. Everything runs on 127.0.0.1 with short timeouts; no network needed.

#include <flipsid/ultimate/http.h>

#include <doctest/doctest.h>

#include <array>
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
// Nothing to start outside Windows; the constructor only keeps uses alike on both.
struct NetInit {
    NetInit() {}
};
#endif

// A listening socket on 127.0.0.1 with a port the OS picked.
SocketHandle listenOnLoopback(std::uint16_t& port)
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
constexpr int sendFlags = MSG_NOSIGNAL;
#else
constexpr int sendFlags = 0;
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

http::Request requestTo(const FakeServer& server, std::string target = "/v1/info")
{
    http::Request request;
    request.host = "127.0.0.1";
    request.port = server.port();
    request.target = std::move(target);
    return request;
}

constexpr http::Timeouts fast{1000ms, 2000ms};

TEST_CASE("http: 200 with Content-Length")
{
    FakeServer server("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 11\r\n"
                      "\r\n{\"a\": true}trailing junk");
    const http::Response response = http::perform(requestTo(server), fast);
    REQUIRE(response.ok());
    CHECK(response.failure == http::Failure::None);
    CHECK(response.status == 200);
    CHECK(response.body == "{\"a\": true}");
    REQUIRE(response.header("content-type") != nullptr);
    CHECK(response.header("CONTENT-TYPE")->name == "Content-Type");
    CHECK(response.header("content-type")->value == "application/json");
    CHECK(response.header("X-Missing") == nullptr);
}

TEST_CASE("http: chunked body")
{
    FakeServer server("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                      "5\r\nhello\r\n"
                      "7;ext=1\r\n, world\r\n"
                      "A\r\n0123456789\r\n"
                      "0\r\nX-Trailer: 1\r\n\r\n");
    const http::Response response = http::perform(requestTo(server), fast);
    REQUIRE(response.ok());
    CHECK(response.status == 200);
    CHECK(response.body == "hello, world0123456789");
}

TEST_CASE("http: chunked body split across reads")
{
    // Splits inside the size line, inside the data, between the data and its CRLF, and in
    // the trailer; lower- and upper-case hex.
    FakeServer server(std::vector<std::string>{
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1",
        "0\r\n0123456789abcdef",
        "\r",
        "\nb\r\nhello world\r\n0\r\nX-T",
        "railer: 1\r\n",
        "\r\n",
    });
    const http::Response response = http::perform(requestTo(server), fast);
    REQUIRE(response.ok());
    CHECK(response.body == "0123456789abcdefhello world");
}

TEST_CASE("http: interim 100 Continue in the same read as the answer")
{
    FakeServer server("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 201 Created\r\nContent-Length: 2\r\n\r\nok");
    const http::Response response = http::perform(requestTo(server), fast);
    REQUIRE(response.ok());
    CHECK(response.status == 201);
    CHECK(response.body == "ok");
}

TEST_CASE("http: body until the connection closes")
{
    FakeServer server("HTTP/1.0 200 OK\r\n\r\nno length");
    const http::Response response = http::perform(requestTo(server), fast);
    REQUIRE(response.ok());
    CHECK(response.body == "no length");
}

TEST_CASE("http: bare 404 and 403")
{
    {
        FakeServer server("HTTP/1.1 404 Not Found\r\n\r\n");
        const http::Response response = http::perform(requestTo(server), fast);
        REQUIRE(response.ok());
        CHECK(response.status == 404);
        CHECK(response.body.empty());
    }
    {
        FakeServer server("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n");
        const http::Response response = http::perform(requestTo(server), fast);
        REQUIRE(response.ok());
        CHECK(response.status == 403);
        CHECK(response.body.empty());
    }
}

TEST_CASE("http: protocol errors")
{
    {
        FakeServer server("SSH-2.0-OpenSSH\r\n\r\n");
        CHECK(http::perform(requestTo(server), fast).failure == http::Failure::Protocol);
    }
    {
        FakeServer server("HTTP/1.1 200 OK\r\nContent-Length: 99999999\r\n\r\n");
        const http::Response response = http::perform(requestTo(server), fast);
        CHECK(response.failure == http::Failure::Protocol);
        CHECK(response.error.find("16 MB") != std::string::npos);
    }
    {
        FakeServer server("HTTP/1.1 2000 OK\r\n\r\n");
        CHECK(http::perform(requestTo(server), fast).failure == http::Failure::Protocol);
    }
    {
        FakeServer server("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n");
        CHECK(http::perform(requestTo(server), fast).failure == http::Failure::Protocol);
    }
    {
        // Cut off in the middle of the body.
        FakeServer server("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc");
        CHECK(http::perform(requestTo(server), fast).failure == http::Failure::Io);
    }
    {
        // A header that could inject another one isn't sent at all.
        http::Request request;
        request.host = "127.0.0.1";
        request.headers.push_back({"X-Password", "a\r\nX-Evil: 1"});
        const http::Response response = http::perform(request, fast);
        CHECK(response.failure == http::Failure::Protocol);
        CHECK(response.error.find("Evil") == std::string::npos);
    }
}

TEST_CASE("http: connection refused")
{
    NetInit net;
    std::uint16_t port = 0;
    // A port that was just free: nothing listens there once the socket is closed.
    closeSocket(listenOnLoopback(port));
    http::Request request;
    request.host = "127.0.0.1";
    request.port = port;
    // Windows retries a refused SYN on loopback for about 2 s before it gives up.
    const http::Response response = http::perform(request, {5000ms, 2000ms});
    CHECK(response.failure == http::Failure::Connect);
    CHECK_FALSE(response.ok());
    CHECK_FALSE(response.error.empty());
}

TEST_CASE("http: unknown host name")
{
    http::Request request;
    request.host = "nonexistent.invalid";
    const http::Response response = http::perform(request, fast);
    CHECK(response.failure == http::Failure::Resolve);
    CHECK(response.error.find("nonexistent.invalid") != std::string::npos);
}

TEST_CASE("http: no answer times out")
{
    FakeServer server("", true);
    const auto start = std::chrono::steady_clock::now();
    const http::Response response = http::perform(requestTo(server), {1000ms, 200ms});
    const auto took = std::chrono::steady_clock::now() - start;
    CHECK(response.failure == http::Failure::Timeout);
    CHECK(took >= 200ms);
    CHECK(took < 3s);
}

TEST_CASE("http: cancel from another thread")
{
    FakeServer server("", true);
    http::CancelToken token;
    CHECK_FALSE(token.cancelled());
    std::thread canceller([&] {
        std::this_thread::sleep_for(100ms);
        token.cancel();
    });
    const auto start = std::chrono::steady_clock::now();
    const http::Response response = http::perform(requestTo(server), {1000ms, 10s}, &token);
    const auto took = std::chrono::steady_clock::now() - start;
    canceller.join();
    CHECK(response.failure == http::Failure::Cancelled);
    CHECK(took < 3s);

    // Cancelled before the start: nothing is sent.
    const http::Response again = http::perform(requestTo(server), fast, &token);
    CHECK(again.failure == http::Failure::Cancelled);
    token.reset();
    CHECK_FALSE(token.cancelled());
}

TEST_CASE("http: request bytes")
{
    SUBCASE("POST with a body and a password")
    {
        FakeServer server("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
        http::Request request = requestTo(server, "/v1/runners:sidplay?songnr=3");
        request.method = "POST";
        request.headers.push_back({"X-Password", "secret"});
        request.contentType = "text/plain";
        request.body = "abc";
        const http::Response response = http::perform(request, fast);
        REQUIRE(response.ok());
        CHECK(response.body == "ok");
        const std::string port = std::to_string(server.port());
        CHECK(server.request()
              == "POST /v1/runners:sidplay?songnr=3 HTTP/1.1\r\n"
                 "Host: 127.0.0.1:" + port + "\r\n"
                 "X-Password: secret\r\n"
                 "Content-Type: text/plain\r\n"
                 "Content-Length: 3\r\n"
                 "Connection: close\r\n"
                 "\r\n"
                 "abc");
    }
    SUBCASE("PUT without a body still says Content-Length: 0")
    {
        FakeServer server("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
        http::Request request = requestTo(server, "/v1/machine:reset");
        request.method = "PUT";
        REQUIRE(http::perform(request, fast).ok());
        CHECK(server.request()
              == "PUT /v1/machine:reset HTTP/1.1\r\n"
                 "Host: 127.0.0.1:" + std::to_string(server.port()) + "\r\n"
                 "Content-Length: 0\r\n"
                 "Connection: close\r\n"
                 "\r\n");
    }
    SUBCASE("GET has no body headers")
    {
        FakeServer server("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
        REQUIRE(http::perform(requestTo(server), fast).ok());
        CHECK(server.request()
              == "GET /v1/info HTTP/1.1\r\n"
                 "Host: 127.0.0.1:" + std::to_string(server.port()) + "\r\n"
                 "Connection: close\r\n"
                 "\r\n");
    }
}

TEST_CASE("http: large upload")
{
    FakeServer server("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
    http::Request request = requestTo(server, "/upload");
    request.method = "POST";
    request.body.assign(3 * 1024 * 1024, 'x');
    REQUIRE(http::perform(request, fast).ok());
    CHECK(server.request().size() > request.body.size());
}

TEST_CASE("http: multipart encoding")
{
    const std::string data = std::string("PSID\0\x02", 6);
    const std::array parts{
        http::MultipartPart{"file", "Commando.sid", "application/octet-stream", data},
        http::MultipartPart{"note", "", "", "a \"b\"\r\n"},
    };
    const http::Multipart multipart = http::buildMultipart(parts, "XyZ");
    CHECK(multipart.contentType == "multipart/form-data; boundary=XyZ");
    CHECK(multipart.body
          == "--XyZ\r\n"
             "Content-Disposition: form-data; name=\"file\"; filename=\"Commando.sid\"\r\n"
             "Content-Type: application/octet-stream\r\n"
             "\r\n"
             + data + "\r\n"
             "--XyZ\r\n"
             "Content-Disposition: form-data; name=\"note\"\r\n"
             "\r\n"
             "a \"b\"\r\n\r\n"
             "--XyZ--\r\n");

    SUBCASE("quotes and line breaks in names are escaped")
    {
        const std::array odd{http::MultipartPart{"f", "a\"b\r\n.sid", "", "x"}};
        CHECK(http::buildMultipart(odd, "B").body
              == "--B\r\nContent-Disposition: form-data; name=\"f\"; filename=\"a%22b%0D%0A.sid\"\r\n\r\nx\r\n--B--\r\n");
    }
    SUBCASE("the default boundary avoids the data")
    {
        const std::array plain{http::MultipartPart{"file", "a.sid", "", "data"}};
        CHECK(http::buildMultipart(plain).contentType
              == "multipart/form-data; boundary=flipsid-boundary-00000000");
        const std::string clash = "--flipsid-boundary-00000000 and flipsid-boundary-00000001";
        const std::array clashing{http::MultipartPart{"file", "a.sid", "", clash}};
        const http::Multipart m = http::buildMultipart(clashing);
        CHECK(m.contentType == "multipart/form-data; boundary=flipsid-boundary-00000002");
        CHECK(m.body.starts_with("--flipsid-boundary-00000002\r\n"));
    }
}

TEST_CASE("http: query and path encoding")
{
    CHECK(http::encodeQueryValue("AZaz09-._~") == "AZaz09-._~");
    CHECK(http::encodeQueryValue(" 0 dB") == "%200%20dB");
    CHECK(http::encodeQueryValue("a+b&c=d/e?") == "a%2Bb%26c%3Dd%2Fe%3F");
    CHECK(http::encodeQueryValue("\xC3\xA4") == "%C3%A4");
    CHECK(http::encodeQueryValue(std::string("\0", 1)) == "%00");
    CHECK(http::encodeQueryValue("") == "");
    CHECK(http::encodePathSegment("U64 Specific Settings") == "U64%20Specific%20Settings");
    CHECK(http::encodePathSegment("a:b/c") == "a%3Ab%2Fc");
}

TEST_CASE("http: splitHostPort")
{
    std::string host;
    std::uint16_t port = 0;
    std::string error;
    const auto split = [&](std::string_view text) {
        host.clear();
        port = 0;
        error.clear();
        return http::splitHostPort(text, host, port, error);
    };

    CHECK(split("192.168.1.64"));
    CHECK(host == "192.168.1.64");
    CHECK(port == 80);
    CHECK(split("  u64.local:8080 "));
    CHECK(host == "u64.local");
    CHECK(port == 8080);
    CHECK(split("[fe80::1]"));
    CHECK(host == "fe80::1");
    CHECK(port == 80);
    CHECK(split("[::1]:81"));
    CHECK(host == "::1");
    CHECK(port == 81);
    CHECK(split("fe80::1"));
    CHECK(host == "fe80::1");
    CHECK(port == 80);
    CHECK(split("host:65535"));
    CHECK(port == 65535);

    for (const char* bad : {"", "   ", ":80", "host:", "host:0", "host:65536", "host:8o", "[::1",
                            "[::1]x", "[::1]:", "[]:80", "a b", "http://x/"}) {
        INFO(bad);
        CHECK_FALSE(split(bad));
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("http: describe")
{
    CHECK(std::string(http::describe(http::Failure::Timeout)) == "timed out");
    CHECK(std::string(http::describe(http::Failure::None)) == "none");
}

} // namespace
} // namespace flipsid
