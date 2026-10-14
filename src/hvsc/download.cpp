// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hvsc/download.h>

#include <flipsid/common/file_io.h>

#include <charconv>
#include <fstream>
#include <system_error>

namespace flipsid::hvsc {

namespace {

constexpr int maxRedirects = 5;

bool isRedirect(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

std::string_view trimmed(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

std::optional<std::uint64_t> number(std::string_view text)
{
    std::uint64_t n = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (text.empty() || ec != std::errc() || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return n;
}

http::Request requestFor(const HttpUrl& url)
{
    http::Request request;
    request.host = url.host;
    request.port = url.port;
    request.target = url.target;
    request.headers.push_back({"User-Agent", "flipSID"});
    request.headers.push_back({"Accept", "*/*"});
    return request;
}

DownloadResult failed(DownloadError error, std::string message, int status = 0)
{
    DownloadResult result;
    result.error = error;
    result.message = std::move(message);
    result.status = status;
    return result;
}

DownloadResult failedTransport(const http::Response& response)
{
    if (response.failure == http::Failure::Cancelled) {
        return failed(DownloadError::Cancelled, "cancelled");
    }
    if (response.failure == http::Failure::Write) {
        return failed(DownloadError::Write, "the file can't be written (is the disk full?)", response.status);
    }
    return failed(DownloadError::Network,
                  std::string(http::describe(response.failure)) + ": " + response.error, response.status);
}

// Where a redirect leads: an http:// address, or a path on the same host. An https://
// address is DownloadError::Https.
std::optional<HttpUrl> redirectTarget(const HttpUrl& from, const http::Response& response,
                                      DownloadResult& failure)
{
    const http::Header* location = response.header("Location");
    if (location == nullptr || trimmed(location->value).empty()) {
        failure = failed(DownloadError::Network, "a redirect without an address", response.status);
        return std::nullopt;
    }
    const std::string_view to = trimmed(location->value);
    if (to.starts_with("https://") || to.starts_with("HTTPS://")) {
        failure = failed(DownloadError::Https,
                         "the server now sends this download to HTTPS, which flipSID doesn't speak",
                         response.status);
        return std::nullopt;
    }
    if (to.front() == '/' && !to.starts_with("//")) {
        HttpUrl next = from;
        next.target = std::string(to);
        return next;
    }
    std::string error;
    auto next = parseHttpUrl(to, error);
    if (!next) {
        failure = failed(DownloadError::Network, "a redirect to an address flipSID can't use: " + error,
                         response.status);
    }
    return next;
}

// The first line of a part's note: what If-Range is asked with.
std::string readValidator(const std::filesystem::path& info)
{
    std::string text;
    std::string error;
    if (!fileio::readWholeFile(info, text, error, 4096)) {
        return {};
    }
    const std::string_view line = trimmed(std::string_view(text).substr(0, text.find('\n')));
    for (const char c : line) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
            return {};
        }
    }
    return std::string(line);
}

// A strong ETag when there is one, else Last-Modified; empty with neither.
std::string validatorOf(const http::Response& response)
{
    if (const http::Header* etag = response.header("ETag")) {
        const std::string_view value = trimmed(etag->value);
        if (value.size() >= 2 && value.front() == '"') {
            return std::string(value);
        }
    }
    if (const http::Header* modified = response.header("Last-Modified")) {
        return std::string(trimmed(modified->value));
    }
    return {};
}

// "bytes 100-199/200": where the range starts and the whole size (0 for "*").
bool parseContentRange(std::string_view value, std::uint64_t& first, std::uint64_t& total)
{
    value = trimmed(value);
    if (!value.starts_with("bytes ")) {
        return false;
    }
    value.remove_prefix(6);
    const std::size_t dash = value.find('-');
    const std::size_t slash = value.find('/');
    if (dash == std::string_view::npos || slash == std::string_view::npos || dash > slash) {
        return false;
    }
    const auto start = number(value.substr(0, dash));
    if (!start) {
        return false;
    }
    first = *start;
    const std::string_view whole = value.substr(slash + 1);
    total = whole == "*" ? 0 : number(whole).value_or(0);
    return true;
}

} // namespace

std::optional<HttpUrl> parseHttpUrl(std::string_view url, std::string& error)
{
    url = trimmed(url);
    for (const char c : url) {
        if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7f) {
            error = "the address has a space or a control character";
            return std::nullopt;
        }
    }
    constexpr std::string_view scheme = "http://";
    if (url.size() < scheme.size()) {
        error = "not an http:// address";
        return std::nullopt;
    }
    for (std::size_t i = 0; i < scheme.size(); ++i) {
        const char c = url[i];
        if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c) != scheme[i]) {
            error = url.starts_with("https://") ? "an https:// address: flipSID only speaks plain HTTP"
                                                : "not an http:// address";
            return std::nullopt;
        }
    }
    url.remove_prefix(scheme.size());
    const std::size_t pathAt = url.find_first_of("/?#");
    const std::string_view authority = url.substr(0, pathAt);
    if (authority.find('@') != std::string_view::npos) {
        error = "an address with a user name isn't supported";
        return std::nullopt;
    }
    HttpUrl parsed;
    if (!http::splitHostPort(authority, parsed.host, parsed.port, error)) {
        return std::nullopt;
    }
    if (pathAt != std::string_view::npos) {
        std::string_view rest = url.substr(pathAt);
        rest = rest.substr(0, rest.find('#')); // a fragment isn't sent
        if (rest.empty() || rest.front() != '/') {
            parsed.target = "/";
        } else {
            parsed.target.clear();
        }
        parsed.target += rest;
    }
    return parsed;
}

std::filesystem::path partPathFor(const std::filesystem::path& to)
{
    std::filesystem::path part = to;
    part += ".part";
    return part;
}

std::filesystem::path partInfoPathFor(const std::filesystem::path& to)
{
    std::filesystem::path info = to;
    info += ".part.info";
    return info;
}

DownloadResult downloadFile(std::string_view address, const std::filesystem::path& to,
                            const DownloadProgressFn& progress, const http::CancelToken* cancel,
                            const http::Timeouts& timeouts)
{
    std::string error;
    auto url = parseHttpUrl(address, error);
    if (!url) {
        return failed(DownloadError::Url, std::move(error));
    }
    const std::filesystem::path part = partPathFor(to);
    const std::filesystem::path info = partInfoPathFor(to);
    std::error_code ec;
    if (const auto folder = to.parent_path(); !folder.empty()) {
        std::filesystem::create_directories(folder, ec);
        if (ec) {
            return failed(DownloadError::Write, fileio::utf8FromPath(folder) + ": " + ec.message());
        }
    }

    const auto partSize = [&part]() -> std::uint64_t {
        std::error_code sizeError;
        const auto size = std::filesystem::file_size(part, sizeError);
        return sizeError ? 0 : static_cast<std::uint64_t>(size);
    };
    const auto startOver = [&] {
        std::error_code removeError;
        std::filesystem::remove(part, removeError);
        std::filesystem::remove(info, removeError);
    };

    DownloadResult result;
    bool startedOver = false; // after a 416, or a 206 for another range than asked
    int redirects = 0;
    for (;;) {
        // An earlier part goes on only with the note that says which file it is of.
        std::uint64_t have = partSize();
        const std::string validator = have > 0 ? readValidator(info) : std::string();
        if (have > 0 && validator.empty()) {
            startOver();
            have = 0;
        }

        http::Request request = requestFor(*url);
        if (have > 0) {
            request.headers.push_back({"Range", "bytes=" + std::to_string(have) + "-"});
            request.headers.push_back({"If-Range", validator});
        }

        std::ofstream file;
        std::uint64_t received = 0;
        std::uint64_t total = 0;
        bool storing = false;
        bool rangeMismatch = false;
        bool stopped = false; // by the progress function
        http::BodySink sink;
        sink.begin = [&](const http::Response& head) {
            if (head.status == 206) {
                std::uint64_t first = 0;
                const http::Header* range = head.header("Content-Range");
                if (range == nullptr || !parseContentRange(range->value, first, total) || first != have) {
                    rangeMismatch = true;
                    return false;
                }
                file.open(part, std::ios::binary | std::ios::app);
                received = have;
                result.resumed = true;
            } else if (head.status == 200) {
                // The whole file: there was no part, or it changed on the server.
                file.open(part, std::ios::binary | std::ios::trunc);
                received = 0;
                result.resumed = false;
                if (const http::Header* length = head.header("Content-Length")) {
                    total = number(trimmed(length->value)).value_or(0);
                }
                std::error_code removeError;
                std::filesystem::remove(info, removeError);
                if (const std::string fresh = validatorOf(head); !fresh.empty()) {
                    std::ofstream note(info, std::ios::binary | std::ios::trunc);
                    note << fresh << '\n';
                }
            } else {
                return false; // a redirect or an error: its body isn't the file
            }
            storing = true;
            return true;
        };
        sink.write = [&](std::string_view piece) {
            file.write(piece.data(), static_cast<std::streamsize>(piece.size()));
            if (!file) {
                return false;
            }
            received += piece.size();
            if (progress && !progress(DownloadProgress{received, total})) {
                stopped = true;
                return false;
            }
            return true;
        };

        const http::Response response = http::performTo(request, sink, timeouts, cancel);
        if (file.is_open()) {
            file.close();
        }
        result.status = response.status;
        result.size = partSize();

        if (rangeMismatch) {
            if (startedOver) {
                return failed(DownloadError::Network, "the server sent another part than asked for",
                              response.status);
            }
            startedOver = true;
            startOver();
            continue;
        }
        if (!response.ok()) {
            DownloadResult failure =
                stopped ? failed(DownloadError::Cancelled, "cancelled", response.status) : failedTransport(response);
            failure.size = result.size;
            failure.resumed = result.resumed;
            return failure;
        }
        if (isRedirect(response.status)) {
            if (++redirects > maxRedirects) {
                return failed(DownloadError::Network, "too many redirects", response.status);
            }
            DownloadResult failure;
            const auto next = redirectTarget(*url, response, failure);
            if (!next) {
                return failure;
            }
            url = next;
            continue;
        }
        if (response.status == 416 && have > 0 && !startedOver) {
            // The part is as long as the file or longer: not ours to trust.
            startedOver = true;
            startOver();
            continue;
        }
        if (!storing) {
            return failed(DownloadError::Status,
                          "the server answered " + std::to_string(response.status), response.status);
        }
        if (!file) {
            return failed(DownloadError::Write, "the file can't be written (is the disk full?)",
                          response.status);
        }
        if (total != 0 && result.size != total) {
            DownloadResult failure = failed(DownloadError::Network, "the download ended early", response.status);
            failure.size = result.size;
            failure.resumed = result.resumed;
            return failure;
        }
        break;
    }

    // Whole: into place. rename() replaces a file on POSIX; on Windows the old one goes
    // first.
    std::filesystem::remove(to, ec);
    std::filesystem::rename(part, to, ec);
    if (ec) {
        return failed(DownloadError::Write, fileio::utf8FromPath(to) + ": " + ec.message(), result.status);
    }
    std::filesystem::remove(info, ec);
    return result;
}

DownloadResult fetchText(std::string_view address, std::string& text, std::size_t maxSize,
                         const http::CancelToken* cancel, const http::Timeouts& timeouts)
{
    text.clear();
    std::string error;
    auto url = parseHttpUrl(address, error);
    if (!url) {
        return failed(DownloadError::Url, std::move(error));
    }
    for (int redirects = 0;; ++redirects) {
        text.clear();
        bool tooLong = false;
        http::BodySink sink;
        sink.begin = [](const http::Response& head) { return head.status == 200; };
        sink.write = [&](std::string_view piece) {
            if (piece.size() > maxSize - text.size()) {
                tooLong = true;
                return false;
            }
            text += piece;
            return true;
        };
        const http::Response response = http::performTo(requestFor(*url), sink, timeouts, cancel);
        if (tooLong) {
            text.clear();
            return failed(DownloadError::Status, "the answer is longer than expected", response.status);
        }
        if (!response.ok()) {
            return failedTransport(response);
        }
        if (isRedirect(response.status)) {
            if (redirects >= maxRedirects) {
                return failed(DownloadError::Network, "too many redirects", response.status);
            }
            DownloadResult failure;
            const auto next = redirectTarget(*url, response, failure);
            if (!next) {
                return failure;
            }
            url = next;
            continue;
        }
        if (response.status != 200) {
            return failed(DownloadError::Status,
                          "the server answered " + std::to_string(response.status), response.status);
        }
        DownloadResult result;
        result.status = 200;
        result.size = text.size();
        return result;
    }
}

std::optional<std::uint64_t> remoteFileSize(std::string_view address, const http::CancelToken* cancel,
                                            const http::Timeouts& timeouts)
{
    std::string error;
    auto url = parseHttpUrl(address, error);
    if (!url) {
        return std::nullopt;
    }
    for (int redirects = 0;; ++redirects) {
        http::Request request = requestFor(*url);
        request.method = "HEAD";
        const http::Response response = http::perform(request, timeouts, cancel);
        if (!response.ok()) {
            return std::nullopt;
        }
        if (isRedirect(response.status)) {
            DownloadResult failure;
            const auto next = redirects < maxRedirects ? redirectTarget(*url, response, failure) : std::nullopt;
            if (!next) {
                return std::nullopt;
            }
            url = next;
            continue;
        }
        const http::Header* length = response.header("Content-Length");
        if (response.status != 200 || length == nullptr) {
            return std::nullopt;
        }
        return number(trimmed(length->value));
    }
}

std::optional<int> parseHvscRelease(std::string_view text)
{
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string_view line = trimmed(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        constexpr std::string_view word = "Release";
        if (line.size() <= word.size() || line.substr(0, word.size()) != word) {
            continue;
        }
        const auto release = number(trimmed(line.substr(word.size())));
        if (release && *release >= 1 && *release <= 9999) {
            return static_cast<int>(*release);
        }
    }
    return std::nullopt;
}

} // namespace flipsid::hvsc
