// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// hvsc/download.h and the HTTP client's body sink against an in-process loopback server
// that answers one connection after another with scripted bytes: a plain download, one
// that breaks off and goes on with a Range, a file that changed meanwhile, redirects, and
// the failures. Everything runs on 127.0.0.1; no network needed.

#include <flipsid/hvsc/download.h>

#include "fixtures/fake_http_server.h"
#include "fixtures/skip.h"
#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

using namespace std::chrono_literals;
using namespace flipsid::test;
using namespace flipsid::hvsc;
namespace fs = std::filesystem;

constexpr http::Timeouts fast{1000ms, 2000ms};

std::string read(const fs::path& path)
{
    std::string data;
    std::string error;
    REQUIRE_MESSAGE(fileio::readWholeFile(path, data, error), error);
    return data;
}

bool has(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

TEST_CASE("http: a body sink gets the body in order, and none is kept")
{
    http::Request request;
    request.host = "127.0.0.1";
    std::string got;
    int status = 0;
    http::BodySink sink;
    sink.begin = [&](const http::Response& head) {
        status = head.status;
        return true;
    };
    sink.write = [&](std::string_view piece) {
        got += piece;
        return true;
    };
    {
        FakeServer server(std::vector<std::string>{"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n0123", "456",
                                                   "789 and more"});
        request.port = server.port();
        const http::Response response = http::performTo(request, sink, fast);
        REQUIRE(response.ok());
        CHECK(status == 200);
        CHECK(got == "0123456789");
        CHECK(response.body.empty());
    }
    {
        got.clear();
        FakeServer server(std::vector<std::string>{
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nWiki\r\n", "5\r\npedia\r\n0\r\n\r\n"});
        request.port = server.port();
        REQUIRE(http::performTo(request, sink, fast).ok());
        CHECK(got == "Wikipedia");
    }
    {
        got.clear();
        FakeServer server("HTTP/1.0 200 OK\r\n\r\nuntil the close");
        request.port = server.port();
        REQUIRE(http::performTo(request, sink, fast).ok());
        CHECK(got == "until the close");
    }
    {
        // The sink doesn't want this answer's body.
        got.clear();
        FakeServer server("HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\n\r\nnot here!");
        request.port = server.port();
        sink.begin = [](const http::Response& head) { return head.status == 200; };
        const http::Response response = http::performTo(request, sink, fast);
        REQUIRE(response.ok());
        CHECK(response.status == 404);
        CHECK(got.empty());
    }
    {
        // It can't store it.
        FakeServer server("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nabcd");
        request.port = server.port();
        sink.begin = nullptr;
        sink.write = [](std::string_view) { return false; };
        const http::Response response = http::performTo(request, sink, fast);
        CHECK(response.failure == http::Failure::Write);
        CHECK(http::performTo(request, http::BodySink{}, fast).failure == http::Failure::Protocol);
    }
}

TEST_CASE("parseHttpUrl")
{
    std::string error;
    CHECK(*parseHttpUrl("http://hvsc.brona.dk/HVSC/HVSC_85-all-of-them.7z", error) ==
          HttpUrl{"hvsc.brona.dk", 80, "/HVSC/HVSC_85-all-of-them.7z"});
    CHECK(*parseHttpUrl("  HTTP://Example.org:8080  ", error) == HttpUrl{"Example.org", 8080, "/"});
    CHECK(*parseHttpUrl("http://h/a?b=c#frag", error) == HttpUrl{"h", 80, "/a?b=c"});
    CHECK(*parseHttpUrl("http://h?x=1", error) == HttpUrl{"h", 80, "/?x=1"});
    CHECK(*parseHttpUrl("http://[::1]:81/x", error) == HttpUrl{"::1", 81, "/x"});

    for (const char* bad : {"", "hvsc.brona.dk/x", "https://hvsc.brona.dk/x", "ftp://h/x", "http://", "http:///x",
                            "http://h:99999/x", "http://user@h/x", "http://h/a b"}) {
        INFO(bad);
        error.clear();
        CHECK_FALSE(parseHttpUrl(bad, error));
        CHECK_FALSE(error.empty());
    }
    parseHttpUrl("https://h/x", error);
    CHECK(has(error, "plain HTTP"));
}

TEST_CASE("downloadFile: the whole file, through its part")
{
    TempDir dir("flipsid-download");
    const fs::path to = dir / "sub" / "file.7z";
    SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 10\r\nETag: \"v1\"\r\n\r\n0123456789"});
    std::vector<DownloadProgress> seen;
    const DownloadResult result =
        downloadFile(server.url(), to, [&](const DownloadProgress& p) {
                             seen.push_back(p);
                             return true;
                         }, nullptr, fast);
    REQUIRE_MESSAGE(result.ok(), result.message);
    CHECK(result.status == 200);
    CHECK_FALSE(result.resumed);
    CHECK(read(to) == "0123456789");
    CHECK_FALSE(fs::exists(partPathFor(to)));
    CHECK_FALSE(fs::exists(partInfoPathFor(to)));
    REQUIRE_FALSE(seen.empty());
    CHECK(seen.back().received == 10);
    CHECK(seen.back().total == 10);

    const std::vector<std::string> requests = server.requests();
    REQUIRE(requests.size() == 1);
    CHECK(has(requests[0], "GET /HVSC/file.7z HTTP/1.1\r\n"));
    CHECK_FALSE(has(requests[0], "Range:"));
}

TEST_CASE("downloadFile: a download that broke off goes on where it stopped")
{
    TempDir dir("flipsid-download");
    const fs::path to = dir / "file.7z";
    // An old whole file stays until the new one is whole.
    std::ofstream(to) << "old";
    {
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 10\r\nETag: \"v1\"\r\n\r\n0123"});
        const DownloadResult broken = downloadFile(server.url(), to, {}, nullptr, fast);
        CHECK(broken.error == DownloadError::Network);
        CHECK(broken.size == 4);
        CHECK(read(to) == "old");
        CHECK(read(partPathFor(to)) == "0123");
        CHECK(read(partInfoPathFor(to)) == "\"v1\"\n");
    }
    {
        SeriesServer server({"HTTP/1.1 206 Partial Content\r\nContent-Length: 6\r\n"
                             "Content-Range: bytes 4-9/10\r\n\r\n456789"});
        std::vector<DownloadProgress> seen;
        const DownloadResult result =
            downloadFile(server.url(), to, [&](const DownloadProgress& p) {
                             seen.push_back(p);
                             return true;
                         }, nullptr, fast);
        REQUIRE_MESSAGE(result.ok(), result.message);
        CHECK(result.resumed);
        CHECK(result.status == 206);
        CHECK(read(to) == "0123456789");
        CHECK_FALSE(fs::exists(partPathFor(to)));
        CHECK_FALSE(fs::exists(partInfoPathFor(to)));
        REQUIRE_FALSE(seen.empty());
        CHECK(seen.front().received > 4);
        CHECK(seen.back().received == 10);
        CHECK(seen.back().total == 10);
        const std::vector<std::string> requests = server.requests();
        REQUIRE(requests.size() == 1);
        CHECK(has(requests[0], "Range: bytes=4-\r\n"));
        CHECK(has(requests[0], "If-Range: \"v1\"\r\n"));
    }
}

TEST_CASE("downloadFile: a part of a file that changed, or of an unknown one, starts over")
{
    TempDir dir("flipsid-download");
    const fs::path to = dir / "file.7z";
    {
        // The server ignores the range (If-Range didn't match): the whole new file.
        std::ofstream(partPathFor(to)) << "OLD!";
        std::ofstream(partInfoPathFor(to)) << "\"v1\"\n";
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 6\r\nLast-Modified: Sat, 27 Jun 2026 20:19:53 GMT\r\n"
                             "\r\nnewer!"});
        const DownloadResult result = downloadFile(server.url(), to, {}, nullptr, fast);
        REQUIRE_MESSAGE(result.ok(), result.message);
        CHECK_FALSE(result.resumed);
        CHECK(read(to) == "newer!");
    }
    {
        // A part without its note isn't trusted: no Range is asked.
        std::ofstream(partPathFor(to)) << "who knows";
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc"});
        REQUIRE(downloadFile(server.url(), to, {}, nullptr, fast).ok());
        CHECK(read(to) == "abc");
        CHECK_FALSE(has(server.requests().at(0), "Range:"));
    }
    {
        // 416: the part is as long as the file. And a 206 for another range than asked.
        std::ofstream(partPathFor(to)) << "0123456789";
        std::ofstream(partInfoPathFor(to)) << "\"v1\"\n";
        SeriesServer server({"HTTP/1.1 416 Range Not Satisfiable\r\nContent-Length: 0\r\n\r\n",
                             "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nwxyz"});
        REQUIRE(downloadFile(server.url(), to, {}, nullptr, fast).ok());
        CHECK(read(to) == "wxyz");
        CHECK(server.requests().size() == 2);

        std::ofstream(partPathFor(to)) << "0123";
        std::ofstream(partInfoPathFor(to)) << "\"v1\"\n";
        SeriesServer other({"HTTP/1.1 206 Partial Content\r\nContent-Length: 4\r\nContent-Range: bytes 0-3/8\r\n\r\nABCD",
                            "HTTP/1.1 200 OK\r\nContent-Length: 8\r\n\r\nABCDEFGH"});
        REQUIRE(downloadFile(other.url(), to, {}, nullptr, fast).ok());
        CHECK(read(to) == "ABCDEFGH");
    }
}

TEST_CASE("downloadFile: redirects, and where they end")
{
    TempDir dir("flipsid-download");
    const fs::path to = dir / "file.7z";
    {
        SeriesServer target({"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nthere"});
        SeriesServer server({"HTTP/1.1 302 Found\r\nLocation: /moved/file.7z\r\nContent-Length: 0\r\n\r\n",
                             "HTTP/1.1 301 Moved Permanently\r\nLocation: " + target.url("/final") +
                                 "\r\nContent-Length: 5\r\n\r\nmoved"});
        const DownloadResult result = downloadFile(server.url(), to, {}, nullptr, fast);
        REQUIRE_MESSAGE(result.ok(), result.message);
        CHECK(read(to) == "there");
        CHECK(has(server.requests().at(1), "GET /moved/file.7z HTTP/1.1\r\n"));
        CHECK(has(target.requests().at(0), "GET /final HTTP/1.1\r\n"));
    }
    {
        SeriesServer server({"HTTP/1.1 301 Moved Permanently\r\nLocation: https://hvsc.brona.dk/HVSC/file.7z\r\n"
                             "Content-Length: 0\r\n\r\n"});
        const DownloadResult result = downloadFile(server.url(), dir / "https.7z", {}, nullptr, fast);
        CHECK(result.error == DownloadError::Https);
        CHECK(result.status == 301);
        CHECK_FALSE(fs::exists(dir / "https.7z"));
    }
    {
        std::vector<std::string> loop(7, "HTTP/1.1 302 Found\r\nLocation: /again\r\nContent-Length: 0\r\n\r\n");
        SeriesServer server(loop);
        const DownloadResult result = downloadFile(server.url(), dir / "loop.7z", {}, nullptr, fast);
        CHECK(result.error == DownloadError::Network);
        CHECK(has(result.message, "redirects"));
    }
}

TEST_CASE("downloadFile: the failures")
{
    TempDir dir("flipsid-download");
    const fs::path to = dir / "file.7z";
    CHECK(downloadFile("https://hvsc.brona.dk/x.7z", to).error == DownloadError::Url);
    {
        SeriesServer server({"HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\n\r\nnot here!"});
        const DownloadResult result = downloadFile(server.url(), to, {}, nullptr, fast);
        CHECK(result.error == DownloadError::Status);
        CHECK(result.status == 404);
        CHECK(has(result.message, "404"));
        CHECK_FALSE(fs::exists(to));
        CHECK_FALSE(fs::exists(partPathFor(to)));
    }
    {
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc"});
        http::CancelToken cancel;
        cancel.cancel();
        CHECK(downloadFile(server.url(), to, {}, &cancel, fast).error == DownloadError::Cancelled);
    }
    {
        // The progress function says stop: like a cancel, and the part stays.
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 3\r\nETag: \"v1\"\r\n\r\nabc"});
        const DownloadResult result =
            downloadFile(server.url(), dir / "stop.7z", [](const DownloadProgress&) { return false; }, nullptr, fast);
        CHECK(result.error == DownloadError::Cancelled);
        CHECK(fs::exists(partPathFor(dir / "stop.7z")));
        CHECK_FALSE(fs::exists(dir / "stop.7z"));
    }
    {
        // Nothing listens there.
        std::uint16_t port = 0;
        NetInit net;
        closeSocket(listenOnLoopback(port));
        const DownloadResult result =
            downloadFile("http://127.0.0.1:" + std::to_string(port) + "/x", to, {}, nullptr, fast);
        CHECK(result.error == DownloadError::Network);
        CHECK_FALSE(result.message.empty());
    }
    {
        // The target's folder can't be made: a file is in the way.
        std::ofstream(dir / "blocker") << "x";
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc"});
        CHECK(downloadFile(server.url(), dir / "blocker" / "file.7z", {}, nullptr, fast).error ==
              DownloadError::Write);
    }
}

TEST_CASE("remoteFileSize: a HEAD says how big the archive is")
{
    {
        // The answer to a HEAD has the length and no body.
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 84827547\r\nAccept-Ranges: bytes\r\n\r\n"});
        CHECK(remoteFileSize(server.url(), nullptr, fast) == std::optional<std::uint64_t>(84'827'547));
        REQUIRE(server.requests().size() == 1);
        CHECK(server.requests()[0].find("HEAD /HVSC/file.7z HTTP/1.1\r\n") == 0);
        CHECK(server.requests()[0].find("User-Agent: flipSID\r\n") != std::string::npos);
    }
    {
        // Through redirects, like the download itself.
        SeriesServer server({"HTTP/1.1 302 Found\r\nLocation: /mirror/file.7z\r\nContent-Length: 0\r\n\r\n",
                             "HTTP/1.1 200 OK\r\nContent-Length: 5000000000\r\n\r\n"});
        CHECK(remoteFileSize(server.url(), nullptr, fast) == std::optional<std::uint64_t>(5'000'000'000));
        REQUIRE(server.requests().size() == 2);
        CHECK(server.requests()[1].find("HEAD /mirror/file.7z HTTP/1.1\r\n") == 0);
    }
    {
        // No answer worth a number.
        SeriesServer missing({"HTTP/1.1 404 Not Found\r\nContent-Length: 162\r\n\r\n"});
        CHECK_FALSE(remoteFileSize(missing.url(), nullptr, fast));
        SeriesServer silent({"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n"});
        CHECK_FALSE(remoteFileSize(silent.url(), nullptr, fast));
        SeriesServer odd({"HTTP/1.1 200 OK\r\nContent-Length: lots\r\n\r\n"});
        CHECK_FALSE(remoteFileSize(odd.url(), nullptr, fast));
        SeriesServer https({"HTTP/1.1 301 Moved\r\nLocation: https://hvsc.brona.dk/HVSC/x.7z\r\nContent-Length: 0\r\n\r\n"});
        CHECK_FALSE(remoteFileSize(https.url(), nullptr, fast));
        std::vector<std::string> circle(8, "HTTP/1.1 302 Found\r\nLocation: /again\r\nContent-Length: 0\r\n\r\n");
        SeriesServer around(circle);
        CHECK_FALSE(remoteFileSize(around.url(), nullptr, fast));
        CHECK(around.requests().size() == 6); // the first and 5 redirects
    }
    {
        CHECK_FALSE(remoteFileSize("https://hvsc.brona.dk/HVSC/x.7z", nullptr, fast));
        // Nothing listens there.
        std::uint16_t port = 0;
        NetInit net;
        closeSocket(listenOnLoopback(port));
        CHECK_FALSE(remoteFileSize("http://127.0.0.1:" + std::to_string(port) + "/x", nullptr, fast));
        // Cancelled before it starts.
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 870\r\n\r\n"});
        http::CancelToken cancel;
        cancel.cancel();
        CHECK_FALSE(remoteFileSize(server.url(), &cancel, fast));
    }
}

TEST_CASE("fetchText and parseHvscRelease: the release check")
{
    {
        SeriesServer server({"HTTP/1.1 302 Found\r\nLocation: /C64Music/DOCUMENTS/hv_sids.txt\r\nContent-Length: 0\r\n\r\n",
                             "HTTP/1.1 200 OK\r\nContent-Length: 37\r\n\r\n# stub for old updaters\r\nRelease 85\r\n"});
        std::string text;
        const DownloadResult result = fetchText(server.url("/hv"), text, 64 * 1024, nullptr, fast);
        REQUIRE_MESSAGE(result.ok(), result.message);
        CHECK(result.size == 37);
        CHECK(parseHvscRelease(text) == std::optional<int>(85));
    }
    {
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 20\r\n\r\n01234567890123456789"});
        std::string text;
        CHECK(fetchText(server.url(), text, 8, nullptr, fast).error == DownloadError::Status);
        CHECK(text.empty());
    }
    {
        SeriesServer server({"HTTP/1.1 500 Oops\r\nContent-Length: 0\r\n\r\n"});
        std::string text;
        const DownloadResult result = fetchText(server.url(), text, 64, nullptr, fast);
        CHECK(result.error == DownloadError::Status);
        CHECK(result.status == 500);
    }
    CHECK(parseHvscRelease("Release 1\n") == std::optional<int>(1));
    CHECK(parseHvscRelease("# Release 3\n  Release   86  \n") == std::optional<int>(86));
    CHECK_FALSE(parseHvscRelease(""));
    CHECK_FALSE(parseHvscRelease("Release\n"));
    CHECK_FALSE(parseHvscRelease("Release 85b\n"));
    CHECK_FALSE(parseHvscRelease("Release 0\nRelease 123456\n"));
    CHECK_FALSE(parseHvscRelease("<html>Not found</html>"));
}

// The real server, when FLIPSID_HVSC_URL names the folder its archives are in
// ("http://hvsc.brona.dk/HVSC"): the release check, and the 3.5 MB update package of #85
// stopped after its first megabyte and gone on with. Never part of a normal run.
TEST_SUITE("hvsc")
{
    TEST_CASE("downloadFile: from the real server, with a stop and a resume")
    {
        const char* base = std::getenv("FLIPSID_HVSC_URL");
        if (!base || !*base) {
            MESSAGE("FLIPSID_HVSC_URL isn't set, skipping");
            markSkipped();
            return;
        }
        std::string text;
        const DownloadResult check = fetchText(std::string(base) + "/C64Music/DOCUMENTS/hv_sids.txt", text);
        REQUIRE_MESSAGE(check.ok(), check.message);
        const auto release = parseHvscRelease(text);
        REQUIRE(release);
        MESSAGE("the server has HVSC #" << *release);
        CHECK(*release >= 85);

        TempDir dir("flipsid-download-hvsc");
        const fs::path to = dir / "update.7z";
        const std::string url = std::string(base) + "/HVSC_Update_85.7z";
        http::CancelToken cancel;
        const DownloadResult stopped = downloadFile(
            url, to,
            [&](const DownloadProgress& p) {
                if (p.received > 1'000'000) {
                    cancel.cancel();
                }
                return true;
            },
            &cancel);
        CHECK(stopped.error == DownloadError::Cancelled);
        CHECK(stopped.size > 1'000'000);
        CHECK(stopped.size < 3'461'265);
        CHECK(fs::exists(partInfoPathFor(to)));

        DownloadProgress first;
        DownloadProgress last;
        const DownloadResult result = downloadFile(url, to, [&](const DownloadProgress& p) {
            if (first.received == 0) {
                first = p;
            }
            last = p;
            return true;
        });
        REQUIRE_MESSAGE(result.ok(), result.message);
        CHECK(result.resumed);
        CHECK(result.status == 206);
        CHECK(first.received > stopped.size);
        CHECK(last.received == 3'461'265);
        CHECK(last.total == 3'461'265);
        CHECK(fs::file_size(to) == 3'461'265);
        CHECK(read(to).substr(0, 6) == std::string("7z\xBC\xAF\x27\x1C", 6));
    }
}

} // namespace
} // namespace flipsid
