// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A minimal HTTP/1.1 client for the Ultimate's REST API (DESIGN §7.1, docs/ultimate-rest-api.md).
// The devices sit on the LAN and speak plain HTTP, so this is BSD sockets / Winsock and no
// TLS: a library like libcurl would add more to the binary than the whole module needs.
// One request per connection (Connection: close); keep-alive saves nothing at one request
// per tune.
//
// perform() blocks, so it belongs on a worker thread, never the UI, audio or render thread.
// It waits in short slices, so a CancelToken set from another thread stops it within about
// 50 ms. Errors never throw: the Response says what failed, and its text never contains a
// header value (X-Password carries the device's password).
//
//     http::Request request;
//     request.host = "192.168.1.64";
//     request.target = "/v1/info";
//     const http::Response response = http::perform(request, {}, &cancelToken);
//     if (response.ok() && response.status == 200) parse(response.body);

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::http {

struct Header {
    std::string name;
    std::string value;
    bool operator==(const Header&) const = default;
};

struct Request {
    std::string method = "GET";
    std::string host;             // a name or an IP literal, IPv6 without brackets
    std::uint16_t port = 80;
    std::string target = "/";     // path + query, already encoded
    std::vector<Header> headers;  // extra headers (e.g. X-Password); Host, Content-Length
                                  // and Connection: close are added by perform()
    std::string contentType;      // sent when non-empty and the body is non-empty or the
                                  // method is POST/PUT
    std::string body;
};

struct Timeouts {
    std::chrono::milliseconds connect{3000};  // for all of the host's addresses together
    std::chrono::milliseconds io{15000};      // no progress for this long → Timeout
};

enum class Failure : std::uint8_t { None, Resolve, Connect, Timeout, Cancelled, Io, Protocol, Write };
const char* describe(Failure failure);

struct Response {
    Failure failure = Failure::None;
    std::string error;            // human-readable, never contains header values
    int status = 0;
    std::vector<Header> headers;  // names as received
    std::string body;             // chunked transfer encoding already decoded

    // The transport worked; status can still be anything.
    bool ok() const { return failure == Failure::None; }
    // The first header of that name, compared case-insensitively; null when there's none.
    const Header* header(std::string_view name) const;
};

// Cancels a perform() from any thread; it notices within about 50 ms and returns
// Failure::Cancelled. Name resolution (getaddrinfo) can't be interrupted, but its result is
// dropped. reset() re-arms the token for the next request.
class CancelToken {
public:
    void cancel() noexcept { cancelled_.store(true, std::memory_order_release); }
    void reset() noexcept { cancelled_.store(false, std::memory_order_release); }
    bool cancelled() const noexcept { return cancelled_.load(std::memory_order_acquire); }

private:
    std::atomic<bool> cancelled_{false};
};

// Bodies above this are a Protocol failure: nothing the Ultimate sends comes close.
inline constexpr std::size_t maxBodySize = 16 * 1024 * 1024;

Response perform(const Request& request, const Timeouts& timeouts = {},
                 const CancelToken* cancel = nullptr);

// Where a body goes when it is too big to keep in memory (an HVSC release, DESIGN §8.1).
// Both are called on performTo()'s thread.
struct BodySink {
    // Optional. The head is in: status and headers, no body yet. Returning false ends the
    // request there without reading the body (a redirect, an error page).
    std::function<bool(const Response& head)> begin;
    // A piece of the body, in order, chunked transfer encoding already decoded. Returning
    // false stops the request with Failure::Write.
    std::function<bool(std::string_view piece)> write;
};

// perform() with the body handed to `sink` piece by piece instead of kept: Response::body
// stays empty, and maxBodySize doesn't apply.
Response performTo(const Request& request, const BodySink& sink, const Timeouts& timeouts = {},
                   const CancelToken* cancel = nullptr);

// RFC 3986: the unreserved characters (A-Z a-z 0-9 - . _ ~) are kept, every other byte
// becomes %XX (upper-case hex). Spaces are %20 in both, never '+', and ':' is %3A, so
// "U64 Specific Settings" and " 0 dB" survive the Ultimate's URL parser.
std::string encodeQueryValue(std::string_view value);
std::string encodePathSegment(std::string_view segment);

// Splits what the user typed for a device: "host", "host:port", "[v6]" or "[v6]:port"
// (a bare IPv6 address without a port works too). Surrounding spaces are ignored and the
// port defaults to 80. On failure returns false and describes why in error.
bool splitHostPort(std::string_view text, std::string& host, std::uint16_t& port,
                   std::string& error);

struct MultipartPart {
    std::string name;
    std::string fileName;     // omitted from the part when empty
    std::string contentType;  // omitted from the part when empty
    std::string_view data;
};

struct Multipart {
    std::string contentType;  // "multipart/form-data; boundary=..."
    std::string body;
};

// multipart/form-data (RFC 7578). With an empty boundary, one of a fixed series
// ("flipsid-boundary-00000000", ...-00000001, ...) is used, the first that occurs in no
// part's data, so the output is reproducible and needs no random numbers.
Multipart buildMultipart(std::span<const MultipartPart> parts, std::string_view boundary = {});

} // namespace flipsid::http
