// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The REST calls flipSID makes to one Ultimate (docs/ultimate-rest-api.md), behind an
// interface so the service's tests can use a fake device. Every call blocks, and belongs
// on that device's worker thread; the CancelToken given to makeRestApi() stops the one in
// flight from another thread.
//
// Errors read as a sentence for the device's status: the transport's error, or
// "HTTP 403: Forbidden (wrong or missing password?)" and the like. The password goes only
// into the X-Password header and never into a message.
//
//     auto api = makeRestApi({"192.168.1.64", 80, password}, {}, &cancelToken);
//     const ApiResult result = api->sidplay(bytes, "Commando.sid", 2);
//     if (!result.ok()) report(result.error);

#pragma once

#include <flipsid/ultimate/http.h>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace flipsid::ultimate {

struct ApiResult {
    http::Failure failure = http::Failure::None;
    int status = 0;
    std::string body;
    std::string error;  // empty when ok()
    bool ok() const { return failure == http::Failure::None && status >= 200 && status < 300; }
    bool cancelled() const { return failure == http::Failure::Cancelled; }
};

class DeviceApi {
public:
    virtual ~DeviceApi() = default;
    // GET /v1/info.
    virtual ApiResult info() = 0;
    // GET /v1/configs/<category>/<item>; the body is JSON for parseConfigCurrent().
    virtual ApiResult configItem(std::string_view category, std::string_view item) = 0;
    // PUT /v1/configs/<category>/<item>?value=<value>, in memory only (never saved to
    // flash).
    virtual ApiResult setConfigItem(std::string_view category, std::string_view item,
                                    std::string_view value) = 0;
    // POST /v1/runners:sidplay?songnr=<songnr>, the tune as the multipart part "file".
    // songnr counts from 1; 0 plays the start song.
    virtual ApiResult sidplay(std::span<const std::uint8_t> sid, std::string_view fileName,
                              std::uint32_t songnr) = 0;
    // PUT /v1/machine:reset.
    virtual ApiResult reset() = 0;
    // GET /v1/machine:readmem; the body is the raw bytes. Halts the C64's CPU while it
    // reads, so read rarely and little.
    virtual ApiResult readMemory(std::uint16_t address, std::uint16_t length) = 0;
};

struct Endpoint {
    std::string host;  // a name or an IP literal, IPv6 without brackets
    std::uint16_t port = 80;
    // Sent as X-Password on every call, empty too: firmware 3.12-3.14e with a password
    // set reaches a strcmp(NULL, ...) when the header is missing.
    std::string password;
};

// cancel may be null; it must outlive the returned object.
std::unique_ptr<DeviceApi> makeRestApi(Endpoint endpoint, http::Timeouts timeouts,
                                       const http::CancelToken* cancel);

} // namespace flipsid::ultimate
