// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ultimate/http.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <memory>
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
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace flipsid::http {

namespace {

using Clock = std::chrono::steady_clock;

// How long one wait lasts before the cancel token and the deadlines are looked at again.
constexpr auto slice = std::chrono::milliseconds(50);
// Status line plus headers; the Ultimate's are a few hundred bytes.
constexpr std::size_t maxHeadSize = 64 * 1024;
constexpr std::size_t maxChunkLine = 1024;

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle invalidSocket = INVALID_SOCKET;

int lastSocketError() { return WSAGetLastError(); }
bool wouldBlock(int error) { return error == WSAEWOULDBLOCK; }
bool interrupted(int error) { return error == WSAEINTR; }
void closeSocket(SocketHandle s) { closesocket(s); }

// Winsock needs WSAStartup before the first call; a function-local static makes it once
// and thread-safe. It's never cleaned up: the process ends first.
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
#else
using SocketHandle = int;
constexpr SocketHandle invalidSocket = -1;

int lastSocketError() { return errno; }
bool wouldBlock(int error) { return error == EAGAIN || error == EWOULDBLOCK; }
bool interrupted(int error) { return error == EINTR; }
void closeSocket(SocketHandle s) { ::close(s); }
bool startWinsock(std::string&) { return true; }
#endif

#if defined(MSG_NOSIGNAL)
constexpr int sendFlags = MSG_NOSIGNAL;
#else
constexpr int sendFlags = 0; // macOS: SO_NOSIGPIPE on the socket instead
#endif

std::string socketErrorText(int error)
{
    return std::system_category().message(error);
}

class Socket {
public:
    explicit Socket(SocketHandle handle = invalidSocket) : handle_(handle) {}
    ~Socket() { reset(); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    Socket(Socket&& other) noexcept : handle_(other.handle_) { other.handle_ = invalidSocket; }
    Socket& operator=(Socket&& other) noexcept
    {
        if (this != &other) {
            reset();
            handle_ = other.handle_;
            other.handle_ = invalidSocket;
        }
        return *this;
    }
    SocketHandle get() const { return handle_; }
    bool valid() const { return handle_ != invalidSocket; }
    void reset()
    {
        if (handle_ != invalidSocket)
            closeSocket(handle_);
        handle_ = invalidSocket;
    }

private:
    SocketHandle handle_;
};

bool setNonBlocking(SocketHandle s)
{
#ifdef _WIN32
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
#else
    const int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

void suppressSigPipe([[maybe_unused]] SocketHandle s)
{
#if defined(SO_NOSIGPIPE)
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
}

enum class Wait : std::uint8_t { Ready, Idle, Error };

// Waits up to `timeout` for the socket to become readable or writable. On Windows this is
// select() rather than WSAPoll(): WSAPoll on Windows 10 before 2004 never reports a failed
// connect, which would turn "connection refused" into a timeout.
Wait waitSocket(SocketHandle s, bool forWrite, std::chrono::milliseconds timeout)
{
    const auto ms = static_cast<int>(std::max<std::chrono::milliseconds::rep>(0, timeout.count()));
#ifdef _WIN32
    fd_set ready;
    fd_set failed;
    FD_ZERO(&ready);
    FD_ZERO(&failed);
    FD_SET(s, &ready);
    FD_SET(s, &failed);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    const int n = select(0, forWrite ? nullptr : &ready, forWrite ? &ready : nullptr, &failed, &tv);
    if (n < 0)
        return Wait::Error;
    if (n == 0)
        return Wait::Idle;
    // A failed connect shows up in the except set; the caller reads SO_ERROR.
    return Wait::Ready;
#else
    pollfd p{};
    p.fd = s;
    p.events = forWrite ? POLLOUT : POLLIN;
    const int n = ::poll(&p, 1, ms);
    if (n < 0)
        return interrupted(errno) ? Wait::Idle : Wait::Error;
    if (n == 0)
        return Wait::Idle;
    // POLLHUP/POLLERR count as ready: the following recv/send/SO_ERROR says what happened.
    return Wait::Ready;
#endif
}

bool isCancelled(const CancelToken* cancel)
{
    return cancel != nullptr && cancel->cancelled();
}

Response fail(Failure failure, std::string error)
{
    Response response;
    response.failure = failure;
    response.error = std::move(error);
    return response;
}

Response cancelled()
{
    return fail(Failure::Cancelled, "cancelled");
}

std::chrono::milliseconds untilDeadline(Clock::time_point deadline)
{
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
    return std::clamp(left, std::chrono::milliseconds(0), std::chrono::milliseconds(slice));
}

char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equalsNoCase(std::string_view a, std::string_view b)
{
    return a.size() == b.size()
        && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}

std::string_view trim(std::string_view s)
{
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && space(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && space(s.back()))
        s.remove_suffix(1);
    return s;
}

bool hasLineBreak(std::string_view s)
{
    return s.find_first_of("\r\n") != std::string_view::npos;
}

// CR or LF in anything that goes into the request head would let a value add headers of
// its own, so such requests aren't sent.
bool validRequest(const Request& request, std::string& error)
{
    if (request.method.empty() || request.method.find_first_of(" \r\n") != std::string::npos) {
        error = "invalid request method";
        return false;
    }
    if (request.host.empty() || request.host.find_first_of(" \r\n/") != std::string::npos) {
        error = "invalid host name";
        return false;
    }
    if (request.target.empty() || request.target.front() != '/'
        || request.target.find_first_of(" \r\n") != std::string::npos) {
        error = "invalid request target";
        return false;
    }
    if (hasLineBreak(request.contentType)) {
        error = "invalid content type";
        return false;
    }
    for (const Header& header : request.headers) {
        if (header.name.empty() || header.name.find_first_of(": \t\r\n") != std::string::npos
            || hasLineBreak(header.value)) {
            error = "invalid request header";
            return false;
        }
    }
    return true;
}

std::string requestHead(const Request& request)
{
    const bool sendsBody = !request.body.empty() || request.method == "POST" || request.method == "PUT";
    std::string head;
    head.reserve(256);
    head += request.method;
    head += ' ';
    head += request.target;
    head += " HTTP/1.1\r\nHost: ";
    const bool v6 = request.host.find(':') != std::string::npos;
    if (v6)
        head += '[';
    head += request.host;
    if (v6)
        head += ']';
    if (request.port != 80) {
        head += ':';
        head += std::to_string(request.port);
    }
    head += "\r\n";
    for (const Header& header : request.headers) {
        head += header.name;
        head += ": ";
        head += header.value;
        head += "\r\n";
    }
    if (sendsBody) {
        if (!request.contentType.empty()) {
            head += "Content-Type: ";
            head += request.contentType;
            head += "\r\n";
        }
        head += "Content-Length: ";
        head += std::to_string(request.body.size());
        head += "\r\n";
    }
    head += "Connection: close\r\n\r\n";
    return head;
}

struct AddrInfoDeleter {
    void operator()(addrinfo* list) const { freeaddrinfo(list); }
};

Response connectTo(const Request& request, const Timeouts& timeouts, const CancelToken* cancel,
                   Socket& out)
{
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* found = nullptr;
    const std::string service = std::to_string(request.port);
    const int resolved = getaddrinfo(request.host.c_str(), service.c_str(), &hints, &found);
    std::unique_ptr<addrinfo, AddrInfoDeleter> list(found);
    if (isCancelled(cancel))
        return cancelled();
    if (resolved != 0 || found == nullptr) {
#ifdef _WIN32
        const std::string why = socketErrorText(resolved != 0 ? resolved : WSAHOST_NOT_FOUND);
#else
        const std::string why = resolved == EAI_SYSTEM ? socketErrorText(errno) : gai_strerror(resolved);
#endif
        return fail(Failure::Resolve, "can't resolve " + request.host + ": " + why);
    }

    const auto deadline = Clock::now() + timeouts.connect;
    std::string lastError = "no usable address";
    for (const addrinfo* address = list.get(); address != nullptr; address = address->ai_next) {
        Socket s(::socket(address->ai_family, address->ai_socktype, address->ai_protocol));
        if (!s.valid()) {
            lastError = socketErrorText(lastSocketError());
            continue;
        }
        if (!setNonBlocking(s.get())) {
            lastError = socketErrorText(lastSocketError());
            continue;
        }
        suppressSigPipe(s.get());

        if (::connect(s.get(), address->ai_addr, static_cast<socklen_t>(address->ai_addrlen)) == 0) {
            out = std::move(s);
            return {};
        }
        const int started = lastSocketError();
#ifdef _WIN32
        const bool pending = wouldBlock(started);
#else
        const bool pending = started == EINPROGRESS || interrupted(started);
#endif
        if (!pending) {
            lastError = socketErrorText(started);
            continue;
        }
        for (;;) {
            if (isCancelled(cancel))
                return cancelled();
            if (Clock::now() >= deadline) {
                return fail(Failure::Timeout, "no answer from " + request.host + ":" + service + " within "
                                                  + std::to_string(timeouts.connect.count()) + " ms");
            }
            const Wait wait = waitSocket(s.get(), true, untilDeadline(deadline));
            if (wait == Wait::Idle)
                continue;
            int error = 0;
            socklen_t length = sizeof error;
            if (wait == Wait::Error)
                error = lastSocketError();
            else if (getsockopt(s.get(), SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) != 0)
                error = lastSocketError();
            if (error == 0) {
                out = std::move(s);
                return {};
            }
            lastError = socketErrorText(error);
            break;
        }
    }
    return fail(Failure::Connect, "can't connect to " + request.host + ":" + service + ": " + lastError);
}

// Sends all of `data`. Returns an empty-failure Response on success.
Response sendAll(SocketHandle s, std::string_view data, const Timeouts& timeouts, const CancelToken* cancel)
{
    auto lastProgress = Clock::now();
    while (!data.empty()) {
        if (isCancelled(cancel))
            return cancelled();
        const int chunk = static_cast<int>(std::min<std::size_t>(data.size(), 1 << 20));
        const auto sent = ::send(s, data.data(), chunk, sendFlags);
        if (sent > 0) {
            data.remove_prefix(static_cast<std::size_t>(sent));
            lastProgress = Clock::now();
            continue;
        }
        const int error = lastSocketError();
        if (sent < 0 && !wouldBlock(error) && !interrupted(error))
            return fail(Failure::Io, "sending failed: " + socketErrorText(error));
        if (Clock::now() - lastProgress >= timeouts.io)
            return fail(Failure::Timeout, "sending stalled for " + std::to_string(timeouts.io.count()) + " ms");
        if (waitSocket(s, true, slice) == Wait::Error)
            return fail(Failure::Io, "sending failed: " + socketErrorText(lastSocketError()));
    }
    return {};
}

// Decodes Transfer-Encoding: chunked as the bytes arrive, so a large body isn't scanned
// again on every read.
class ChunkedDecoder {
public:
    enum class Step : std::uint8_t { NeedMore, Done, Error };

    Step feed(std::string_view input, std::string& body, std::string& error)
    {
        while (pos_ < input.size() || state_ == State::Done) {
            switch (state_) {
            case State::Size: {
                const std::size_t end = input.find("\r\n", pos_);
                if (end == std::string_view::npos)
                    return tooLong(input, error);
                std::string_view line = input.substr(pos_, end - pos_);
                line = trim(line.substr(0, line.find(';')));
                std::uint64_t size = 0;
                const auto [ptr, ec] = std::from_chars(line.data(), line.data() + line.size(), size, 16);
                if (line.empty() || ec != std::errc() || ptr != line.data() + line.size()) {
                    error = "bad chunk size";
                    return Step::Error;
                }
                if (size > maxBodySize - body.size()) {
                    error = "response body larger than 16 MB";
                    return Step::Error;
                }
                pos_ = end + 2;
                remaining_ = static_cast<std::size_t>(size);
                state_ = size == 0 ? State::Trailer : State::Data;
                break;
            }
            case State::Data: {
                const std::size_t take = std::min(remaining_, input.size() - pos_);
                body.append(input.substr(pos_, take));
                pos_ += take;
                remaining_ -= take;
                if (remaining_ == 0)
                    state_ = State::DataEnd;
                break;
            }
            case State::DataEnd:
                if (input.size() - pos_ < 2)
                    return Step::NeedMore;
                if (input.substr(pos_, 2) != "\r\n") {
                    error = "chunk not followed by CRLF";
                    return Step::Error;
                }
                pos_ += 2;
                state_ = State::Size;
                break;
            case State::Trailer: {
                const std::size_t end = input.find("\r\n", pos_);
                if (end == std::string_view::npos)
                    return tooLong(input, error);
                const bool last = end == pos_;
                trailerSize_ += end + 2 - pos_;
                if (trailerSize_ > maxHeadSize) {
                    error = "chunked trailer too long";
                    return Step::Error;
                }
                pos_ = end + 2;
                if (last)
                    state_ = State::Done;
                break;
            }
            case State::Done:
                return Step::Done;
            }
        }
        return Step::NeedMore;
    }

    // How much of the last input was used up; the next feed() starts after it.
    std::size_t takeConsumed()
    {
        return std::exchange(pos_, 0);
    }

private:
    enum class State : std::uint8_t { Size, Data, DataEnd, Trailer, Done };

    Step tooLong(std::string_view input, std::string& error)
    {
        if (input.size() - pos_ > maxChunkLine) {
            error = "chunk line too long";
            return Step::Error;
        }
        return Step::NeedMore;
    }

    State state_ = State::Size;
    std::size_t pos_ = 0;
    std::size_t remaining_ = 0;
    std::size_t trailerSize_ = 0;
};

// Parses the status line and headers (without the blank line that ends them).
bool parseHead(std::string_view head, Response& response, std::string& error)
{
    const std::size_t lineEnd = head.find("\r\n");
    const std::string_view statusLine = head.substr(0, lineEnd);
    if (statusLine.size() < 12 || statusLine.substr(0, 7) != "HTTP/1." || statusLine[8] != ' '
        || (statusLine.size() > 12 && statusLine[12] != ' ')) {
        error = "not an HTTP/1.x response";
        return false;
    }
    int status = 0;
    const auto [ptr, ec] = std::from_chars(statusLine.data() + 9, statusLine.data() + 12, status);
    if (ec != std::errc() || ptr != statusLine.data() + 12 || status < 100) {
        error = "bad HTTP status";
        return false;
    }
    response.status = status;
    response.headers.clear();
    if (lineEnd == std::string_view::npos)
        return true;
    std::string_view rest = head.substr(lineEnd + 2);
    while (!rest.empty()) {
        const std::size_t end = rest.find("\r\n");
        const std::string_view line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 2);
        if (line.empty())
            continue;
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) {
            error = "bad response header";
            return false;
        }
        response.headers.push_back({std::string(trim(line.substr(0, colon))),
                                    std::string(trim(line.substr(colon + 1)))});
    }
    return true;
}

enum class Framing : std::uint8_t { None, Length, Chunked, UntilClose };

// With a sink the body goes to it as it arrives and none of it is kept.
Response receive(SocketHandle s, const Request& request, const Timeouts& timeouts,
                 const CancelToken* cancel, const BodySink* sink = nullptr)
{
    Response response;
    std::string raw;
    std::size_t bodyStart = 0;
    bool haveHead = false;
    Framing framing = Framing::UntilClose;
    std::uint64_t contentLength = 0;
    std::uint64_t delivered = 0; // to the sink
    bool sinkFailed = false;
    ChunkedDecoder chunked;
    std::string error;

    const auto toSink = [&](std::string_view piece) {
        if (!piece.empty() && !sink->write(piece)) {
            sinkFailed = true;
        }
        delivered += piece.size();
        return !sinkFailed;
    };

    // Decides the framing once the head is in; true when the response is complete.
    const auto startBody = [&]() -> bool {
        const auto noBody = request.method == "HEAD" || response.status == 204 || response.status == 304;
        const Header* encoding = response.header("Transfer-Encoding");
        const Header* length = response.header("Content-Length");
        if (noBody || (sink != nullptr && sink->begin && !sink->begin(response))) {
            framing = Framing::None;
        } else if (encoding != nullptr && !equalsNoCase(encoding->value, "identity")) {
            framing = Framing::Chunked;
        } else if (length != nullptr) {
            const std::string_view value = length->value;
            std::uint64_t n = 0;
            const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
            if (value.empty() || ec != std::errc() || ptr != value.data() + value.size()) {
                error = "bad Content-Length";
                return false;
            }
            if (sink == nullptr && n > maxBodySize) {
                error = "response body larger than 16 MB";
                return false;
            }
            framing = Framing::Length;
            contentLength = n;
        }
        return true;
    };

    // True when the response is complete; sets error on a protocol error.
    const auto progress = [&]() -> bool {
        while (!haveHead) {
            const std::size_t end = raw.find("\r\n\r\n");
            if (end == std::string::npos) {
                if (raw.size() > maxHeadSize)
                    error = "response headers too long";
                return false;
            }
            if (!parseHead(std::string_view(raw).substr(0, end), response, error))
                return false;
            // An interim 1xx answer (100 Continue) is followed by the real one, which may
            // already be in the same read.
            if (response.status < 200) {
                raw.erase(0, end + 4);
                continue;
            }
            haveHead = true;
            bodyStart = end + 4;
            if (!startBody())
                return false;
        }
        const std::string_view rest = std::string_view(raw).substr(bodyStart);
        switch (framing) {
        case Framing::None:
            return true;
        case Framing::Length:
            if (sink != nullptr) {
                const std::uint64_t left = contentLength - delivered;
                const bool stored = toSink(rest.substr(0, static_cast<std::size_t>(
                                                              std::min<std::uint64_t>(left, rest.size()))));
                raw.erase(bodyStart);
                return !stored || delivered >= contentLength;
            }
            return rest.size() >= contentLength;
        case Framing::Chunked: {
            const ChunkedDecoder::Step step = chunked.feed(rest, response.body, error);
            // The decoded bytes are in the body now; dropping them from raw keeps memory at
            // one copy of the body.
            raw.erase(bodyStart, chunked.takeConsumed());
            if (sink != nullptr) {
                const bool stored = toSink(response.body);
                response.body.clear();
                if (!stored)
                    return true;
            }
            return step == ChunkedDecoder::Step::Done;
        }
        case Framing::UntilClose:
            if (sink != nullptr) {
                const bool stored = toSink(rest);
                raw.erase(bodyStart);
                return !stored;
            }
            if (rest.size() > maxBodySize)
                error = "response body larger than 16 MB";
            return false;
        }
        return false;
    };

    const auto finish = [&]() -> Response {
        if (sinkFailed)
            return fail(Failure::Write, "the response's body couldn't be stored");
        if (sink != nullptr)
            return std::move(response);
        if (framing == Framing::Length)
            response.body.assign(raw, bodyStart, static_cast<std::size_t>(contentLength));
        else if (framing == Framing::UntilClose)
            response.body.assign(raw, bodyStart);
        return std::move(response);
    };

    char buffer[16 * 1024];
    auto lastProgress = Clock::now();
    for (;;) {
        if (isCancelled(cancel))
            return cancelled();
        const auto got = ::recv(s, buffer, static_cast<int>(sizeof buffer), 0);
        if (got > 0) {
            raw.append(buffer, static_cast<std::size_t>(got));
            lastProgress = Clock::now();
            const bool complete = progress();
            if (!error.empty())
                return fail(Failure::Protocol, error);
            if (complete)
                return finish();
            continue;
        }
        if (got == 0) {
            if (!haveHead) {
                return raw.empty() ? fail(Failure::Io, "the connection closed without a response")
                                   : fail(Failure::Protocol, "the connection closed in the response headers");
            }
            if (framing == Framing::UntilClose || framing == Framing::None)
                return finish();
            return fail(Failure::Io, "the connection closed in the middle of the response");
        }
        const int code = lastSocketError();
        if (!wouldBlock(code) && !interrupted(code))
            return fail(Failure::Io, "receiving failed: " + socketErrorText(code));
        if (Clock::now() - lastProgress >= timeouts.io)
            return fail(Failure::Timeout, "no response for " + std::to_string(timeouts.io.count()) + " ms");
        if (waitSocket(s, false, slice) == Wait::Error)
            return fail(Failure::Io, "receiving failed: " + socketErrorText(lastSocketError()));
    }
}

bool unreserved(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.'
        || c == '_' || c == '~';
}

std::string percentEncode(std::string_view text)
{
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if (unreserved(c)) {
            out += ch;
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0x0F];
        }
    }
    return out;
}

// A quoted Content-Disposition parameter: the HTML standard's escaping for form data, so a
// quote or a line break in a file name can't end the parameter or the header.
std::string quotedParameter(std::string_view value)
{
    std::string out;
    out.reserve(value.size() + 2);
    out += '"';
    for (const char c : value) {
        if (c == '"')
            out += "%22";
        else if (c == '\r')
            out += "%0D";
        else if (c == '\n')
            out += "%0A";
        else
            out += c;
    }
    out += '"';
    return out;
}

} // namespace

const char* describe(Failure failure)
{
    switch (failure) {
    case Failure::None:
        return "none";
    case Failure::Resolve:
        return "name not found";
    case Failure::Connect:
        return "can't connect";
    case Failure::Timeout:
        return "timed out";
    case Failure::Cancelled:
        return "cancelled";
    case Failure::Io:
        return "connection error";
    case Failure::Protocol:
        return "bad response";
    case Failure::Write:
        return "can't store the response";
    }
    return "unknown";
}

const Header* Response::header(std::string_view name) const
{
    for (const Header& h : headers) {
        if (equalsNoCase(h.name, name))
            return &h;
    }
    return nullptr;
}

namespace {

Response performWith(const Request& request, const BodySink* sink, const Timeouts& timeouts,
                     const CancelToken* cancel)
{
    std::string error;
    if (!validRequest(request, error))
        return fail(Failure::Protocol, std::move(error));
    if (!startWinsock(error))
        return fail(Failure::Io, std::move(error));
    if (isCancelled(cancel))
        return cancelled();

    Socket s;
    Response connected = connectTo(request, timeouts, cancel, s);
    if (!connected.ok())
        return connected;

    const std::string head = requestHead(request);
    Response sent = sendAll(s.get(), head, timeouts, cancel);
    if (sent.ok() && !request.body.empty())
        sent = sendAll(s.get(), request.body, timeouts, cancel);
    if (!sent.ok() && sent.failure != Failure::Io)
        return sent;

    // A server may answer and close before it has read all of a request it refuses (a
    // tune that's too big): then sending fails, but its answer is still worth reading.
    Response received = receive(s.get(), request, timeouts, cancel, sink);
    if (!sent.ok() && !received.ok())
        return sent;
    return received;
}

} // namespace

Response perform(const Request& request, const Timeouts& timeouts, const CancelToken* cancel)
{
    return performWith(request, nullptr, timeouts, cancel);
}

Response performTo(const Request& request, const BodySink& sink, const Timeouts& timeouts,
                   const CancelToken* cancel)
{
    if (!sink.write)
        return fail(Failure::Protocol, "no place for the response's body");
    return performWith(request, &sink, timeouts, cancel);
}

std::string encodeQueryValue(std::string_view value)
{
    return percentEncode(value);
}

std::string encodePathSegment(std::string_view segment)
{
    return percentEncode(segment);
}

bool splitHostPort(std::string_view text, std::string& host, std::uint16_t& port, std::string& error)
{
    text = trim(text);
    std::string_view name;
    std::string_view portText;
    bool hasPort = false;
    if (text.empty()) {
        error = "no host given";
        return false;
    }
    if (text.front() == '[') {
        const std::size_t close = text.find(']');
        if (close == std::string_view::npos) {
            error = "missing ']' after the IPv6 address";
            return false;
        }
        name = text.substr(1, close - 1);
        const std::string_view after = text.substr(close + 1);
        if (!after.empty()) {
            if (after.front() != ':') {
                error = "unexpected text after the IPv6 address";
                return false;
            }
            hasPort = true;
            portText = after.substr(1);
        }
    } else {
        const std::size_t colon = text.find(':');
        if (colon != std::string_view::npos && text.find(':', colon + 1) == std::string_view::npos) {
            name = text.substr(0, colon);
            hasPort = true;
            portText = text.substr(colon + 1);
        } else {
            name = text; // a name, an IPv4 address, or a bare IPv6 address (several colons)
        }
    }
    if (name.empty()) {
        error = "no host given";
        return false;
    }
    if (name.find_first_of(" \t/[]") != std::string_view::npos) {
        error = "invalid host name";
        return false;
    }
    std::uint16_t value = 80;
    if (hasPort) {
        unsigned parsed = 0;
        const auto [ptr, ec] = std::from_chars(portText.data(), portText.data() + portText.size(), parsed);
        if (portText.empty() || ec != std::errc() || ptr != portText.data() + portText.size() || parsed == 0
            || parsed > 65535) {
            error = "invalid port";
            return false;
        }
        value = static_cast<std::uint16_t>(parsed);
    }
    host.assign(name);
    port = value;
    return true;
}

Multipart buildMultipart(std::span<const MultipartPart> parts, std::string_view boundary)
{
    std::string chosen(boundary);
    if (chosen.empty()) {
        const auto occurs = [&](const std::string& b) {
            return std::any_of(parts.begin(), parts.end(), [&](const MultipartPart& part) {
                return part.data.find(b) != std::string_view::npos;
            });
        };
        static constexpr char hex[] = "0123456789abcdef";
        for (std::uint32_t n = 0;; ++n) {
            chosen = "flipsid-boundary-";
            for (int shift = 28; shift >= 0; shift -= 4)
                chosen += hex[(n >> shift) & 0x0F];
            if (!occurs(chosen))
                break;
        }
    }

    std::size_t size = 0;
    for (const MultipartPart& part : parts)
        size += part.data.size() + part.name.size() + part.fileName.size() + 160;

    Multipart out;
    out.contentType = "multipart/form-data; boundary=" + chosen;
    out.body.reserve(size + chosen.size() + 8);
    for (const MultipartPart& part : parts) {
        out.body += "--";
        out.body += chosen;
        out.body += "\r\nContent-Disposition: form-data; name=";
        out.body += quotedParameter(part.name);
        if (!part.fileName.empty()) {
            out.body += "; filename=";
            out.body += quotedParameter(part.fileName);
        }
        out.body += "\r\n";
        if (!part.contentType.empty()) {
            out.body += "Content-Type: ";
            out.body += part.contentType;
            out.body += "\r\n";
        }
        out.body += "\r\n";
        out.body += part.data;
        out.body += "\r\n";
    }
    out.body += "--";
    out.body += chosen;
    out.body += "--\r\n";
    return out;
}

} // namespace flipsid::http
