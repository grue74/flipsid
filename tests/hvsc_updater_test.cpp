// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// hvsc/updater.h: the worker an app runs the release check and the update on, against
// loopback servers and fixtures/data/unpack_sample.7z (hand-made, "Release 1"), as
// hvsc_install_test.cpp does it for the calls underneath.

#include <flipsid/hvsc/updater.h>

#include "fixtures/fake_http_server.h"
#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>
#include <flipsid/hvsc/download.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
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
using State = Updater::State;
using Job = Updater::Job;
using Names = std::vector<std::string>;

void put(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string read(const fs::path& path)
{
    std::string data;
    std::string error;
    REQUIRE_MESSAGE(fileio::readWholeFile(path, data, error), error);
    return data;
}

void makeCollection(const fs::path& c)
{
    put(c / "DOCUMENTS" / "hv_sids.txt", "Release 84\n");
    put(c / "MUSICIANS" / "T" / "Tester" / "One.sid", "old");
    put(c / "readme.1st", "old root file");
    put(c / "custom" / "Own.sid", "mine");
    put(c / "notes.txt", "my notes");
}

std::string sampleArchive()
{
    return read(fs::path(FLIPSID_SOURCE_DIR) / "tests" / "fixtures" / "data" / "unpack_sample.7z");
}

std::string reply200(const std::string& body, const std::string& more = {})
{
    return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\n" + more + "\r\n" + body;
}

std::string headReply(std::uint64_t size)
{
    return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(size) + "\r\n\r\n";
}

// An address nothing listens on.
std::string deadSource()
{
    std::uint16_t port = 0;
    NetInit net;
    closeSocket(listenOnLoopback(port));
    return "http://127.0.0.1:" + std::to_string(port) + "/HVSC";
}

template <typename Condition>
bool waitFor(Condition condition, std::chrono::milliseconds limit = 8s)
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!condition()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(2ms);
    }
    return true;
}

// What onChange saw: how often it was called, and the states and phases in order.
struct Seen {
    std::atomic<int> calls{0};
    std::mutex mutex;
    std::vector<State> states;
    std::vector<UpdatePhase> phases;
    Updater* updater = nullptr;

    void note()
    {
        if (updater != nullptr) {
            const Updater::Snapshot now = updater->snapshot();
            std::lock_guard lock(mutex);
            if (states.empty() || states.back() != now.state) {
                states.push_back(now.state);
            }
            if (now.state == State::Updating && (phases.empty() || phases.back() != now.phase)) {
                phases.push_back(now.phase);
            }
        }
        ++calls;
    }
};

TEST_CASE("releaseCheckDue: about weekly, and only when the user said so")
{
    constexpr std::int64_t day = 24 * 60 * 60;
    constexpr std::int64_t now = 1'791'800'000;
    CHECK(releaseCheckIntervalSeconds == 7 * day);
    CHECK(releaseCheckDue(true, 0, now));             // never asked
    CHECK(releaseCheckDue(true, now - 7 * day, now)); // a week to the second
    CHECK(releaseCheckDue(true, now - 400 * day, now));
    CHECK_FALSE(releaseCheckDue(true, now - 7 * day + 1, now));
    CHECK_FALSE(releaseCheckDue(true, now - 1, now));
    CHECK_FALSE(releaseCheckDue(true, now, now));
    // The clock was set back since: without this it wouldn't be due until then.
    CHECK(releaseCheckDue(true, now + 1, now));
    CHECK(releaseCheckDue(true, now + 400 * day, now));
    // Off is off.
    for (const std::int64_t last : {std::int64_t{0}, now - 400 * day, now, now + 1}) {
        CHECK_FALSE(releaseCheckDue(false, last, now));
    }
    // Nonsense in either doesn't overflow.
    constexpr std::int64_t most = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t least = std::numeric_limits<std::int64_t>::min();
    CHECK(releaseCheckDue(true, least, most));
    CHECK(releaseCheckDue(true, most, least));
    CHECK(releaseCheckDue(true, -5, now));
    CHECK(releaseCheckDue(true, 0, 0));
}

TEST_CASE("Updater: idle until asked")
{
    Seen seen;
    Updater updater([&] { seen.note(); });
    CHECK_FALSE(updater.busy());
    const Updater::Snapshot now = updater.snapshot();
    CHECK(now.state == State::Idle);
    CHECK(now.finished == 0);
    CHECK(now.lastJob == Job::None);
    CHECK_FALSE(now.lastCheck);
    CHECK_FALSE(now.archiveBytes);
    CHECK_FALSE(now.lastUpdate);
    updater.cancel(); // nothing to cancel
    CHECK(updater.snapshot().state == State::Idle);
    CHECK(seen.calls.load() == 0);
}

TEST_CASE("Updater::check: the source's release and its archive's size")
{
    Seen seen;
    Updater updater([&] { seen.note(); });
    seen.updater = &updater;
    {
        SeriesServer server({reply200("# stub for old updaters\r\nRelease 85\r\n"), headReply(84'827'547)});
        REQUIRE(updater.check(server.url("/HVSC"), fast));
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.state == State::Idle);
        CHECK(now.finished == 1);
        CHECK(now.lastJob == Job::Check);
        CHECK(now.checked);
        REQUIRE(now.lastCheck);
        CHECK(now.lastCheck->release == std::optional<int>(85));
        CHECK(now.lastCheck->message.empty());
        CHECK(now.archiveBytes == std::optional<std::uint64_t>(84'827'547));
        CHECK_FALSE(now.lastUpdate);
        const std::vector<std::string> requests = server.requests();
        REQUIRE(requests.size() == 2);
        CHECK(requests[0].find("GET /HVSC/C64Music/DOCUMENTS/hv_sids.txt HTTP/1.1") == 0);
        CHECK(requests[1].find("HEAD /HVSC/HVSC_85-all-of-them.7z HTTP/1.1") == 0);
        // One wake-up for a check: when it is through.
        REQUIRE(waitFor([&] { return seen.calls == 1; }));
        CHECK(seen.states == std::vector<State>{State::Idle});
    }
    {
        // The release is known, its size isn't: the check is still a good one.
        SeriesServer server({reply200("Release 86\n"), "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n"});
        REQUIRE(updater.check(server.url("/HVSC"), fast));
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 2);
        REQUIRE(now.lastCheck);
        CHECK(now.lastCheck->release == std::optional<int>(86));
        CHECK_FALSE(now.archiveBytes);
    }
    {
        // An answer that names no release: said, and no size asked for.
        SeriesServer server({reply200("<html>maintenance</html>"), headReply(1)});
        REQUIRE(updater.check(server.url("/HVSC"), fast));
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 3);
        CHECK(now.checked);
        REQUIRE(now.lastCheck);
        CHECK_FALSE(now.lastCheck->release);
        CHECK(now.lastCheck->message == "the server's answer doesn't name a release");
        CHECK_FALSE(now.archiveBytes);
        CHECK(server.requests().size() == 1);
    }
    {
        // Nobody there.
        REQUIRE(updater.check(deadSource(), fast));
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 4);
        CHECK(now.lastJob == Job::Check);
        REQUIRE(now.lastCheck);
        CHECK_FALSE(now.lastCheck->release);
        CHECK_FALSE(now.lastCheck->message.empty());
        CHECK_FALSE(now.archiveBytes);
    }
    REQUIRE(waitFor([&] { return seen.calls == 4; }));
}

TEST_CASE("Updater::update: to the release the source has")
{
    TempDir dir("flipsid-updater");
    const fs::path collection = dir / "C64Music";
    makeCollection(collection);
    Seen seen;
    Updater updater([&] { seen.note(); });
    seen.updater = &updater;
    SeriesServer server({reply200("Release 1\n"), reply200(sampleArchive(), "ETag: \"r1\"\r\n")});

    UpdateOptions options;
    options.source = server.url("/HVSC");
    options.collection = collection; // release 0: ask first
    options.minFiles = 5;
    options.timeouts = fast;
    REQUIRE(updater.update(options));
    // (That it is busy meanwhile is seen where the server holds its answer back: this one
    // may be through before the next line.)
    REQUIRE(waitFor([&] { return !updater.busy(); }));

    const Updater::Snapshot now = updater.snapshot();
    CHECK(now.state == State::Idle);
    CHECK(now.job == Job::None);
    CHECK(now.release == 0);
    CHECK(now.finished == 1);
    CHECK(now.lastJob == Job::Update);
    CHECK(now.checked);
    REQUIRE(now.lastCheck);
    CHECK(now.lastCheck->release == std::optional<int>(1));
    CHECK_FALSE(now.archiveBytes); // an update's own check doesn't ask
    REQUIRE(now.lastUpdate);
    REQUIRE_MESSAGE(now.lastUpdate->ok(), now.lastUpdate->message);
    CHECK(now.lastUpdate->files == 5);
    CHECK(now.lastUpdate->plan.replaced == Names{"DOCUMENTS/", "MUSICIANS/", "readme.1st"});
    CHECK(now.lastUpdate->plan.added == Names{"EMPTY/"});
    CHECK(now.lastUpdate->plan.kept == Names{"custom/", "notes.txt"});
    CHECK(now.lastUpdateCollection == collection);
    CHECK(now.lastUpdateRelease == 1);
    // Where it stopped counting.
    CHECK(now.phase == UpdatePhase::Installing);
    CHECK(now.files == 5);
    CHECK(now.total == 870);

    CHECK(installedRelease(collection) == std::optional<int>(1));
    CHECK(read(collection / "custom" / "Own.sid") == "mine");
    CHECK_FALSE(fs::exists(downloadFolderFor(collection)));
    CHECK_FALSE(fs::exists(unpackFolderFor(collection)));
    const std::vector<std::string> requests = server.requests();
    REQUIRE(requests.size() == 2);
    CHECK(requests[0].find("GET /HVSC/C64Music/DOCUMENTS/hv_sids.txt HTTP/1.1") == 0);
    CHECK(requests[1].find("GET /HVSC/HVSC_1-all-of-them.7z HTTP/1.1") == 0);

    // Woken when the update starts, at the two later phases and at the end, not for
    // every piece and file: the sample's five files alone would be five calls in Unpacking.
    REQUIRE(waitFor([&] { return seen.calls >= 4; }));
    std::this_thread::sleep_for(20ms);
    CHECK(seen.calls.load() == 4);
    CHECK(seen.phases == std::vector<UpdatePhase>{UpdatePhase::Downloading, UpdatePhase::Unpacking,
                                                  UpdatePhase::Installing});
    CHECK(seen.states == std::vector<State>{State::Updating, State::Idle});
}

TEST_CASE("Updater::update: a named release, and what goes wrong")
{
    TempDir dir("flipsid-updater");
    const fs::path collection = dir / "C64Music";
    makeCollection(collection);
    Updater updater(std::function<void()>{}); // nobody to wake
    UpdateOptions options;
    options.collection = collection;
    options.minFiles = 5;
    options.timeouts = fast;
    {
        // The source can't be asked which release: nothing is downloaded.
        options.source = deadSource();
        REQUIRE(updater.update(options));
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 1);
        CHECK(now.lastJob == Job::Update);
        CHECK(now.checked);
        REQUIRE(now.lastCheck);
        CHECK_FALSE(now.lastCheck->release);
        REQUIRE(now.lastUpdate);
        CHECK(now.lastUpdate->error == UpdateError::Download);
        CHECK(now.lastUpdate->message == now.lastCheck->message);
        CHECK_FALSE(now.lastUpdate->message.empty());
        CHECK(now.lastUpdateRelease == 0);
        CHECK(now.lastUpdateCollection == collection);
        CHECK(installedRelease(collection) == std::optional<int>(84));
    }
    {
        // Named: the source isn't asked. What it sends is another release than that.
        SeriesServer server({reply200(sampleArchive())});
        options.source = server.url("/HVSC");
        options.release = 2;
        REQUIRE(updater.update(options));
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 2);
        CHECK_FALSE(now.checked);
        REQUIRE(now.lastUpdate);
        CHECK(now.lastUpdate->error == UpdateError::Verify);
        CHECK(now.lastUpdateRelease == 2);
        CHECK(server.requests().at(0).find("GET /HVSC/HVSC_2-all-of-them.7z HTTP/1.1") == 0);
        CHECK(installedRelease(collection) == std::optional<int>(84));
    }
    {
        // And the right one, which replaces the failure.
        SeriesServer server({reply200(sampleArchive())});
        options.source = server.url("/HVSC");
        options.release = 1;
        REQUIRE(updater.update(options));
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 3);
        REQUIRE(now.lastUpdate);
        REQUIRE_MESSAGE(now.lastUpdate->ok(), now.lastUpdate->message);
        CHECK(now.lastUpdateRelease == 1);
        CHECK(installedRelease(collection) == std::optional<int>(1));
    }
}

TEST_CASE("Updater: one job at a time, and cancel")
{
    TempDir dir("flipsid-updater");
    const fs::path collection = dir / "C64Music";
    makeCollection(collection);
    Seen seen;
    Updater updater([&] { seen.note(); });
    seen.updater = &updater;
    UpdateOptions options;
    options.collection = collection;
    options.release = 1;
    options.minFiles = 5;
    options.timeouts = http::Timeouts{1000ms, 8000ms};
    {
        // A server that takes the request and says nothing: the check waits for it.
        FakeServer server(std::string(), true);
        const std::string source = "http://127.0.0.1:" + std::to_string(server.port()) + "/HVSC";
        REQUIRE(updater.check(source, options.timeouts));
        CHECK(updater.busy());
        CHECK(updater.snapshot().state == State::Checking);
        CHECK(updater.snapshot().job == Job::Check);
        REQUIRE(waitFor([&] { return !server.request().empty(); }));
        // Busy: neither starts, and nothing is taken from the call.
        CHECK_FALSE(updater.check(source, fast));
        options.source = source;
        CHECK_FALSE(updater.update(options));
        CHECK(updater.snapshot().state == State::Checking);

        const auto asked = std::chrono::steady_clock::now();
        updater.cancel();
        CHECK(updater.snapshot().state == State::Cancelling);
        CHECK(updater.busy());
        updater.cancel(); // twice is once
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        CHECK(std::chrono::steady_clock::now() - asked < 2s);
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 1);
        CHECK(now.lastJob == Job::Check);
        // A cancelled check is no answer: there is nothing to show for it.
        CHECK_FALSE(now.checked);
        CHECK_FALSE(now.lastCheck);
        CHECK_FALSE(now.lastUpdate);
    }
    {
        // The same while the archive doesn't come.
        FakeServer server(std::string(), true);
        options.source = "http://127.0.0.1:" + std::to_string(server.port()) + "/HVSC";
        REQUIRE(updater.update(options));
        CHECK(updater.snapshot().state == State::Updating);
        CHECK(updater.snapshot().job == Job::Update);
        CHECK(updater.snapshot().release == 1);
        REQUIRE(waitFor([&] { return !server.request().empty(); }));
        CHECK_FALSE(updater.update(options));
        updater.cancel();
        CHECK(updater.snapshot().state == State::Cancelling);
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 2);
        CHECK(now.lastJob == Job::Update);
        REQUIRE(now.lastUpdate);
        CHECK(now.lastUpdate->error == UpdateError::Cancelled);
        CHECK(now.lastUpdateRelease == 1);
        CHECK(installedRelease(collection) == std::optional<int>(84));
        CHECK_FALSE(fs::exists(unpackFolderFor(collection)));
    }
    {
        // Cancelled while the source is asked for an update: no download follows.
        FakeServer server(std::string(), true);
        options.source = "http://127.0.0.1:" + std::to_string(server.port()) + "/HVSC";
        options.release = 0;
        REQUIRE(updater.update(options));
        CHECK(updater.snapshot().state == State::Checking);
        REQUIRE(waitFor([&] { return !server.request().empty(); }));
        updater.cancel();
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 3);
        CHECK_FALSE(now.checked);
        CHECK_FALSE(now.lastCheck);
        REQUIRE(now.lastUpdate);
        CHECK(now.lastUpdate->error == UpdateError::Cancelled);
        CHECK(now.lastUpdateRelease == 0);
    }
    {
        // A cancel is of the job it was called on: the next one runs.
        SeriesServer server({reply200(sampleArchive())});
        options.source = server.url("/HVSC");
        options.release = 1;
        REQUIRE(updater.update(options));
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 4);
        REQUIRE(now.lastUpdate);
        REQUIRE_MESSAGE(now.lastUpdate->ok(), now.lastUpdate->message);
        CHECK(installedRelease(collection) == std::optional<int>(1));
        // With nothing running a cancel changes nothing.
        updater.cancel();
        CHECK(updater.snapshot().state == State::Idle);
    }
}

TEST_CASE("Updater::stop: cancels, waits, and leaves how the job ended to be read")
{
    TempDir dir("flipsid-updater");
    const fs::path collection = dir / "C64Music";
    makeCollection(collection);
    std::atomic<int> calls{0};
    Updater updater([&] { ++calls; });
    updater.stop(); // nothing runs: nothing happens
    CHECK(updater.snapshot().finished == 0);

    UpdateOptions options;
    options.collection = collection;
    options.minFiles = 5;
    options.timeouts = http::Timeouts{1000ms, 8000ms};
    {
        // An update that wasn't told the release asks first; the server says nothing. It
        // is an update already (its job says so), which a window shows with its Cancel.
        FakeServer server(std::string(), true);
        options.source = "http://127.0.0.1:" + std::to_string(server.port()) + "/HVSC";
        REQUIRE(updater.update(options)); // release 0
        CHECK(updater.snapshot().state == State::Checking);
        CHECK(updater.snapshot().job == Job::Update);
        REQUIRE(waitFor([&] { return !server.request().empty(); }));

        const auto asked = std::chrono::steady_clock::now();
        updater.stop();
        // Through when it returns, without the 8 s: no waiting for busy() here.
        CHECK(std::chrono::steady_clock::now() - asked < 3s);
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.state == State::Idle);
        CHECK(now.job == Job::None);
        CHECK(now.finished == 1);
        CHECK(now.lastJob == Job::Update);
        CHECK_FALSE(now.checked);
        REQUIRE(now.lastUpdate);
        CHECK(now.lastUpdate->error == UpdateError::Cancelled);
        CHECK(now.lastUpdateCollection == collection);
        CHECK(calls.load() == 1); // the end's
        CHECK(installedRelease(collection) == std::optional<int>(84));
    }
    {
        // It is an updater still: a job that isn't interrupted ends as it would have, and
        // a stop after it changes nothing of what it left.
        SeriesServer server({reply200(sampleArchive())});
        options.source = server.url("/HVSC");
        options.release = 1;
        options.timeouts = fast;
        REQUIRE(updater.update(options));
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        updater.stop();
        const Updater::Snapshot now = updater.snapshot();
        CHECK(now.finished == 2);
        REQUIRE(now.lastUpdate);
        REQUIRE_MESSAGE(now.lastUpdate->ok(), now.lastUpdate->message);
        CHECK(installedRelease(collection) == std::optional<int>(1));
    }
}

TEST_CASE("Updater: destroyed while a job runs")
{
    TempDir dir("flipsid-updater");
    const fs::path collection = dir / "C64Music";
    makeCollection(collection);
    std::atomic<int> calls{0};
    {
        // First a download that breaks off, so there is a part to keep.
        FakeServer server("HTTP/1.1 200 OK\r\nContent-Length: 870\r\nETag: \"r1\"\r\n\r\n" +
                          sampleArchive().substr(0, 300));
        UpdateOptions options;
        options.source = "http://127.0.0.1:" + std::to_string(server.port()) + "/HVSC";
        options.collection = collection;
        options.release = 1;
        options.minFiles = 5;
        options.timeouts = fast;
        Updater updater([&] { ++calls; });
        REQUIRE(updater.update(options));
        REQUIRE(waitFor([&] { return !updater.busy(); }));
        CHECK(updater.snapshot().lastUpdate->error == UpdateError::Download);
        CHECK(fs::file_size(partPathFor(archivePathFor(collection, 1))) == 300);
    }
    // Then one that hangs: the server takes the request for the rest and says nothing.
    int running = 0;
    FakeServer server(std::string(), true);
    const auto started = std::chrono::steady_clock::now();
    {
        UpdateOptions options;
        options.source = "http://127.0.0.1:" + std::to_string(server.port()) + "/HVSC";
        options.collection = collection;
        options.release = 1;
        options.minFiles = 5;
        options.timeouts = http::Timeouts{1000ms, 8000ms};
        Updater updater([&] { ++calls; });
        REQUIRE(updater.update(options));
        REQUIRE(waitFor([&] { return !server.request().empty(); }));
        CHECK(updater.busy());
        // The wake-up for the start has come by now (the request is sent after it), and a
        // download that hangs has no other phase to announce.
        running = calls.load();
    }
    // It didn't wait the 8 s out, and the job ended properly: its one last wake-up came.
    CHECK(std::chrono::steady_clock::now() - started < 3s);
    CHECK(calls.load() == running + 1);
    // The part is still there for the next start, and the collection as it was.
    CHECK(server.request().find("Range: bytes=300-\r\n") != std::string::npos);
    CHECK(fs::file_size(partPathFor(archivePathFor(collection, 1))) == 300);
    CHECK(installedRelease(collection) == std::optional<int>(84));
    {
        // Idle ones go without a word.
        Updater idle([&] { ++calls; });
    }
}

} // namespace
} // namespace flipsid
