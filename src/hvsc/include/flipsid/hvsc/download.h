// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Fetching an HVSC release over plain HTTP (DESIGN §8.1; user decision 2026-10-11: no
// HTTPS). hvsc.brona.dk serves the archives that way, with byte ranges, so a download
// that broke off goes on where it stopped. Both functions block: they belong on a
// background thread, never the UI, audio or render thread.
//
// Nothing here checks who sent the bytes. What is downloaded is unpacked by hvsc/unpack.h,
// which trusts none of it.

#pragma once

#include <flipsid/ultimate/http.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::hvsc {

struct HttpUrl {
    std::string host;          // a name or an IP literal, IPv6 without brackets
    std::uint16_t port = 80;
    std::string target = "/";  // path and query, as written

    bool operator==(const HttpUrl&) const = default;
};

// "http://host[:port][/path]". Anything else (https, no host, a bad port, spaces or control
// characters) is nullopt with the reason in error.
std::optional<HttpUrl> parseHttpUrl(std::string_view url, std::string& error);

enum class DownloadError : std::uint8_t {
    None,
    Url,        // not an http:// address
    Https,      // the server sends us to HTTPS, which flipSID doesn't speak
    Network,    // no connection, a timeout, a broken or odd answer
    Status,     // the server answered, but not with the file (404, 500, ...)
    Write,      // the file can't be written (the disk is full, no permission)
    Cancelled,
};

struct DownloadResult {
    DownloadError error = DownloadError::None;
    std::string message;        // what failed; empty when ok
    int status = 0;             // the last HTTP status seen, 0 when there was none
    std::uint64_t size = 0;     // of the file as it is now (the part file after a failure)
    bool resumed = false;       // it went on from an earlier part

    bool ok() const { return error == DownloadError::None; }
};

struct DownloadProgress {
    std::uint64_t received = 0; // of the file so far, an earlier part included
    std::uint64_t total = 0;    // 0 when the server doesn't say
};
// Called as the bytes arrive. Returning false stops the download like a cancel
// (DownloadError::Cancelled; the part stays).
using DownloadProgressFn = std::function<bool(const DownloadProgress&)>;

// The names downloadFile() works with beside `to`.
std::filesystem::path partPathFor(const std::filesystem::path& to);     // "<to>.part"
std::filesystem::path partInfoPathFor(const std::filesystem::path& to); // "<to>.part.info"

// Downloads `url` to `to`, replacing it. The bytes go to "<to>.part" first, and `to` only
// appears once all of them are there, so a file at `to` is always a whole one.
//
// After a failure or a cancel the part stays, and the next call goes on from it: it asks
// for the rest with a Range, and with If-Range and the ETag or Last-Modified the first
// answer had (kept in "<to>.part.info"), so a file that changed on the server starts over
// instead of being glued to the old part. A part without that note starts over too.
// Follows up to 5 redirects to other http:// addresses.
DownloadResult downloadFile(std::string_view url, const std::filesystem::path& to,
                            const DownloadProgressFn& progress = {},
                            const http::CancelToken* cancel = nullptr,
                            const http::Timeouts& timeouts = {});

// A small text file into memory (at most maxSize bytes, else Status), following redirects
// like downloadFile(): HVSC's "DOCUMENTS/hv_sids.txt" for the release check.
DownloadResult fetchText(std::string_view url, std::string& text, std::size_t maxSize = 64 * 1024,
                         const http::CancelToken* cancel = nullptr,
                         const http::Timeouts& timeouts = {});

// How big the file at `url` is, asked with a HEAD and following redirects like
// downloadFile(): what a release's archive will take, before any of it is fetched. nullopt
// when the server can't be asked, doesn't answer 200 or doesn't say (no Content-Length).
// Blocks like the others.
std::optional<std::uint64_t> remoteFileSize(std::string_view url, const http::CancelToken* cancel = nullptr,
                                            const http::Timeouts& timeouts = {});

// The release number in HVSC's hv_sids.txt ("Release 85" on a line of its own, after
// comment lines); nullopt when there's none.
std::optional<int> parseHvscRelease(std::string_view hvSidsTxt);

} // namespace flipsid::hvsc
