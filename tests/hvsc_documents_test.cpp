// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// hvsc/documents.h: HVSC's song lengths and tune info alone, from a loopback server that
// serves them as hvsc.brona.dk does (unpacked, beside the archives), and through the
// updater.

#include <flipsid/hvsc/documents.h>

#include "fixtures/fake_http_server.h"
#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>
#include <flipsid/hvsc/updater.h>

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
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

std::string reply200(const std::string& body)
{
    return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

std::string headReply(std::uint64_t size)
{
    return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(size) + "\r\n\r\n";
}

const std::string notFound = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";

const std::string hvSids = "# the release\r\nRelease 85\r\n";
const std::string songlengths = "[Database]\r\n; /DEMOS/0-9/1_45_Tune.sid\r\nf6...=1:00\r\n";
const std::string stil = "### STIL ###\r\n/DEMOS/0-9/1_45_Tune.sid\r\nCOMMENT: nice\r\n";
const std::string bugList = "/GAMES/A-F/Bug.sid: broken\r\n";

void put(const fs::path& path, const std::string& text)
{
    std::string error;
    REQUIRE_MESSAGE(fileio::writeFileAtomically(path, text, error), error);
}

std::string read(const fs::path& path)
{
    std::string data;
    std::string error;
    REQUIRE_MESSAGE(fileio::readWholeFile(path, data, error), error);
    return data;
}

std::vector<std::string> allFour()
{
    return {headReply(hvSids.size()), headReply(songlengths.size()), headReply(stil.size()),
            headReply(bugList.size()),  reply200(hvSids),             reply200(songlengths),
            reply200(stil),             reply200(bugList)};
}

} // namespace

TEST_CASE("documentUrl: the unpacked DOCUMENTS folder beside the archives")
{
    CHECK(documentUrl("http://hvsc.brona.dk/HVSC", "STIL.txt") == "http://hvsc.brona.dk/HVSC/C64Music/DOCUMENTS/STIL.txt");
    CHECK(documentUrl("http://h/HVSC/", "hv_sids.txt") == "http://h/HVSC/C64Music/DOCUMENTS/hv_sids.txt");
}

TEST_CASE("downloadDocuments: the four files, with the sizes first and the names last")
{
    TempDir dir("flipsid-documents");
    const fs::path folder = dir.path() / "hvsc-documents";
    SeriesServer server(allFour());
    DocumentsOptions options;
    options.source = server.url("/HVSC");
    options.folder = folder;
    options.timeouts = fast;
    std::vector<UpdateProgress> seen;
    const DocumentsResult result = downloadDocuments(options, [&](const UpdateProgress& p) { seen.push_back(p); });
    REQUIRE_MESSAGE(result.ok(), result.message);
    CHECK(result.release == 85);
    CHECK(result.files == 4);
    CHECK(result.bytes == hvSids.size() + songlengths.size() + stil.size() + bugList.size());
    CHECK(read(folder / "hv_sids.txt") == hvSids);
    CHECK(read(folder / "Songlengths.md5") == songlengths);
    CHECK(read(folder / "STIL.txt") == stil);
    CHECK(read(folder / "BUGlist.txt") == bugList);
    CHECK_FALSE(fs::exists(folder / "Songlengths.md5.new"));
    CHECK(documentsRelease(folder) == 85);
    // The total is known from the first progress on, and the end is the total.
    REQUIRE_FALSE(seen.empty());
    CHECK(seen.front().total == result.bytes);
    CHECK(seen.back().done == result.bytes);
    CHECK(seen.back().files == 4);
    // Four HEADs, then four GETs, in that order.
    const std::vector<std::string> requests = server.requests();
    REQUIRE(requests.size() == 8);
    CHECK(requests[0].starts_with("HEAD /HVSC/C64Music/DOCUMENTS/hv_sids.txt "));
    CHECK(requests[4].starts_with("GET /HVSC/C64Music/DOCUMENTS/hv_sids.txt "));
    CHECK(requests[5].starts_with("GET /HVSC/C64Music/DOCUMENTS/Songlengths.md5 "));
    CHECK(requests[7].starts_with("GET /HVSC/C64Music/DOCUMENTS/BUGlist.txt "));
}

TEST_CASE("downloadDocuments: without a BUGlist, and what isn't HVSC's")
{
    TempDir dir("flipsid-documents");
    const fs::path folder = dir.path() / "docs";
    SUBCASE("the BUGlist may be missing on the server")
    {
        SeriesServer server({headReply(hvSids.size()), headReply(songlengths.size()), headReply(stil.size()),
                             notFound, reply200(hvSids), reply200(songlengths), reply200(stil), notFound});
        const DocumentsResult result = downloadDocuments({server.url("/HVSC"), folder, fast});
        REQUIRE_MESSAGE(result.ok(), result.message);
        CHECK(result.files == 3);
        CHECK(fs::exists(folder / "STIL.txt"));
        CHECK_FALSE(fs::exists(folder / "BUGlist.txt"));
        CHECK(documentsRelease(folder) == 85);
    }
    SUBCASE("an error page in Songlengths.md5's place is refused, and nothing takes a name")
    {
        SeriesServer server({headReply(hvSids.size()), headReply(6), headReply(stil.size()), headReply(bugList.size()),
                             reply200(hvSids), reply200("<html>")});
        const DocumentsResult result = downloadDocuments({server.url("/HVSC"), folder, fast});
        CHECK(result.error == DownloadError::Status);
        CHECK(result.message == "the server's Songlengths.md5 isn't HVSC's (no [Database] header)");
        CHECK(result.release == 85);
        CHECK_FALSE(fs::exists(folder / "hv_sids.txt"));
        CHECK_FALSE(fs::exists(folder / "Songlengths.md5"));
        CHECK_FALSE(documentsRelease(folder));
    }
    SUBCASE("a server that hasn't got them")
    {
        SeriesServer server({notFound, notFound, notFound, notFound, notFound});
        const DocumentsResult result = downloadDocuments({server.url("/HVSC"), folder, fast});
        CHECK(result.error == DownloadError::Status);
        CHECK(result.message.starts_with("hv_sids.txt: "));
        CHECK_FALSE(fs::exists(folder / "hv_sids.txt"));
    }
}

TEST_CASE("documentsRelease: only a folder with Songlengths.md5 and a release")
{
    TempDir dir("flipsid-documents");
    CHECK_FALSE(documentsRelease(dir.path() / "none"));
    CHECK_FALSE(documentsRelease({}));
    fs::create_directories(dir.path() / "d");
    put(dir.path() / "d" / "hv_sids.txt", "Release 85\n");
    CHECK_FALSE(documentsRelease(dir.path() / "d")); // no song lengths
    put(dir.path() / "d" / "Songlengths.md5", "[Database]\n");
    CHECK(documentsRelease(dir.path() / "d") == 85);
}

TEST_CASE("Updater::documents: the documents job, and what it leaves in the snapshot")
{
    TempDir dir("flipsid-documents");
    const fs::path folder = dir.path() / "hvsc-documents";
    SeriesServer server(allFour());
    Updater updater({});
    DocumentsOptions options;
    options.source = server.url("/HVSC");
    options.folder = folder;
    options.timeouts = fast;
    REQUIRE(updater.documents(options));
    CHECK_FALSE(updater.documents(options)); // one at a time
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (updater.busy() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }
    const Updater::Snapshot now = updater.snapshot();
    CHECK(now.state == Updater::State::Idle);
    CHECK(now.finished == 1);
    CHECK(now.lastJob == Updater::Job::Documents);
    CHECK(now.lastResult == Updater::Job::Documents);
    REQUIRE(now.lastDocuments);
    CHECK(now.lastDocuments->ok());
    CHECK(now.lastDocuments->release == 85);
    CHECK(now.lastDocumentsFolder == folder);
    // The release the documents say they are is the source's answer too.
    CHECK(now.checked);
    REQUIRE(now.lastCheck);
    CHECK(now.lastCheck->release == 85);
    CHECK_FALSE(now.lastUpdate);
    CHECK(documentsRelease(folder) == 85);
}

} // namespace flipsid
