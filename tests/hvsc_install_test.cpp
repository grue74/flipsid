// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// hvsc/install.h on folders made here, and hvsc/update.h end to end: a loopback server
// hands out fixtures/data/unpack_sample.7z (hand-made, "Release 1") as if it were an HVSC
// release, and a collection with the user's own folders in it is updated.

#include <flipsid/hvsc/install.h>
#include <flipsid/hvsc/update.h>

#include "fixtures/fake_http_server.h"
#include "fixtures/skip.h"
#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>
#include <flipsid/hvsc/download.h>

#include <doctest/doctest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace flipsid {
namespace {

using namespace std::chrono_literals;
using namespace flipsid::test;
using namespace flipsid::hvsc;
namespace fs = std::filesystem;

constexpr http::Timeouts fast{1000ms, 2000ms};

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

using Names = std::vector<std::string>;

// An installed collection with things of the user's own in it.
void makeCollection(const fs::path& c)
{
    put(c / "DOCUMENTS" / "hv_sids.txt", "Release 84\n");
    put(c / "DOCUMENTS" / "Gone.txt", "dropped from the next release");
    put(c / "MUSICIANS" / "T" / "Tester" / "One.sid", "old");
    put(c / "MUSICIANS" / "M" / "Mine" / "Inside.sid", "the user's, but inside HVSC's folder");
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

TEST_CASE("planInstall and installRelease: HVSC's own is replaced, the user's own stays")
{
    TempDir dir("flipsid-install");
    const fs::path collection = dir / "C64Music";
    const fs::path release = dir / "C64Music.new" / "C64Music";
    makeCollection(collection);
    put(release / "DOCUMENTS" / "hv_sids.txt", "Release 1\n");
    put(release / "MUSICIANS" / "T" / "Tester" / "One.sid", "new");
    put(release / "GAMES" / "A-F" / "Game.sid", "game");
    put(release / "readme.1st", "new root file");

    const InstallPlan plan = planInstall(release, collection);
    CHECK(plan.added == Names{"GAMES/"});
    CHECK(plan.replaced == Names{"DOCUMENTS/", "MUSICIANS/", "readme.1st"});
    CHECK(plan.kept == Names{"custom/", "notes.txt"});

    const InstallResult result = installRelease(release, collection);
    REQUIRE_MESSAGE(result.ok, result.message);
    CHECK(result.plan == plan);
    CHECK(read(collection / "DOCUMENTS" / "hv_sids.txt") == "Release 1\n");
    CHECK(read(collection / "MUSICIANS" / "T" / "Tester" / "One.sid") == "new");
    CHECK(read(collection / "GAMES" / "A-F" / "Game.sid") == "game");
    CHECK(read(collection / "readme.1st") == "new root file");
    // What the old release had and the new one doesn't is gone with its folder, and so is
    // a file of the user's inside one of HVSC's folders.
    CHECK_FALSE(fs::exists(collection / "DOCUMENTS" / "Gone.txt"));
    CHECK_FALSE(fs::exists(collection / "MUSICIANS" / "M"));
    // The user's own, untouched.
    CHECK(read(collection / "custom" / "Own.sid") == "mine");
    CHECK(read(collection / "notes.txt") == "my notes");
    // Nothing is left beside it but the unpack folder's shell.
    CHECK_FALSE(fs::exists(release));
    CHECK_FALSE(fs::exists(dir / "C64Music.old"));
    CHECK(installedRelease(collection) == std::optional<int>(1));
}

TEST_CASE("installRelease: into a folder that isn't there, and with nothing to install")
{
    TempDir dir("flipsid-install");
    const fs::path release = dir / "new" / "C64Music";
    put(release / "DOCUMENTS" / "hv_sids.txt", "Release 7\n");
    const fs::path collection = dir / "deep" / "er" / "C64Music";
    CHECK(planInstall(release, collection).added == Names{"DOCUMENTS/"});
    const InstallResult result = installRelease(release, collection);
    REQUIRE_MESSAGE(result.ok, result.message);
    CHECK(installedRelease(collection) == std::optional<int>(7));

    const InstallResult nothing = installRelease(dir / "none", collection);
    CHECK_FALSE(nothing.ok);
    CHECK_FALSE(nothing.message.empty());
    CHECK(installedRelease(collection) == std::optional<int>(7));
    CHECK_FALSE(installedRelease(dir / "none"));
}

TEST_CASE("installRelease: an entry that can't go in leaves the collection as it was")
{
    TempDir dir("flipsid-install");
    const fs::path collection = dir / "C64Music";
    const fs::path release = dir / "C64Music.new" / "C64Music";
    makeCollection(collection);
    put(release / "DOCUMENTS" / "hv_sids.txt", "Release 1\n");
    put(release / "MUSICIANS" / "T" / "Tester" / "One.sid", "new");
    put(release / "readme.1st", "new root file");
    // "readme.1st" is last by name. A dangling link of that name in the release makes its
    // rename work, so break the one before instead: MUSICIANS can't be moved out of a
    // folder that may not be changed.
    std::error_code ec;
    fs::permissions(release, fs::perms::owner_read | fs::perms::owner_exec, ec);
    const InstallResult result = installRelease(release, collection);
    fs::permissions(release, fs::perms::owner_all, ec);
    if (result.ok) {
        // Run as root, or a file system without permissions: nothing to see here.
        MESSAGE("the release folder couldn't be made read-only, skipping");
        return;
    }
    CHECK_FALSE(result.message.empty());
    CHECK(read(collection / "DOCUMENTS" / "hv_sids.txt") == "Release 84\n");
    CHECK(read(collection / "DOCUMENTS" / "Gone.txt") == "dropped from the next release");
    CHECK(read(collection / "MUSICIANS" / "T" / "Tester" / "One.sid") == "old");
    CHECK(read(collection / "readme.1st") == "old root file");
    CHECK(read(collection / "custom" / "Own.sid") == "mine");
    CHECK_FALSE(fs::exists(dir / "C64Music.old"));
    CHECK(read(release / "DOCUMENTS" / "hv_sids.txt") == "Release 1\n");
}

TEST_CASE("ownTopEntries: what an update leaves alone, before there is a release to plan with")
{
    TempDir dir("flipsid-install");
    const fs::path collection = dir / "C64Music";
    CHECK(ownTopEntries(collection).empty()); // not there
    makeCollection(collection);
    CHECK(ownTopEntries(collection) == Names{"custom/", "notes.txt"});

    // Everything a #85 collection has at its top is HVSC's ...
    for (const char* folder : {"DEMOS", "GAMES", "update"}) {
        fs::create_directories(collection / folder);
    }
    for (const char* file : {"10_Years_HVSC.d64", "10_Years_HVSC_1.d64", "10_Years_HVSC.dfi",
                             "20_Years_HVSC.d64", "30_Years_HVSC.d81", "HVSC_Intro_41.d64"}) {
        put(collection / file, "disk image");
    }
    CHECK(ownTopEntries(collection) == Names{"custom/", "notes.txt"});

    // ... and what only looks like it is the user's: a file named like a folder of HVSC's
    // and the other way round, and names that merely have HVSC's words in them.
    put(collection / "Liked Songs1.m3u", "#EXTM3U");
    put(collection / "VICE-roms.zip", "zip");
    put(collection / "_Years_HVSC.d64", "no number");
    put(collection / "My_10_Years_HVSC.d64", "not at the start");
    put(collection / "HVSC_Intro_mine" / "x.sid", "a folder");
    put(collection / "readme.1st.bak", "copy");
    put(collection / "MUSICIANS.txt", "a list");
    CHECK(ownTopEntries(collection) ==
          Names{"HVSC_Intro_mine/", "Liked Songs1.m3u", "MUSICIANS.txt", "My_10_Years_HVSC.d64", "VICE-roms.zip",
                "_Years_HVSC.d64", "custom/", "notes.txt", "readme.1st.bak"});

    // With a release that has what the collection has of HVSC's, it is planInstall()'s
    // kept list.
    TempDir other("flipsid-install");
    makeCollection(other / "C64Music");
    put(other / "new" / "DOCUMENTS" / "hv_sids.txt", "Release 1\n");
    put(other / "new" / "MUSICIANS" / "T" / "Tester" / "One.sid", "new");
    put(other / "new" / "readme.1st", "new");
    CHECK(ownTopEntries(other / "C64Music") == planInstall(other / "new", other / "C64Music").kept);
}

TEST_CASE("planInstall and ownTopEntries: names are the file system's, as installRelease() takes them")
{
    TempDir dir("flipsid-install");
    const fs::path collection = dir / "C64Music";
    // An HVSC whose folders somebody spelled their own way.
    put(collection / "Documents" / "hv_sids.txt", "Release 84\n");
    put(collection / "Documents" / "mine.txt", "the user's, inside");
    put(collection / "Musicians" / "T" / "Tester" / "One.sid", "old");
    put(collection / "custom" / "Own.sid", "mine");
    const fs::path release = dir / "new" / "C64Music";
    put(release / "DOCUMENTS" / "hv_sids.txt", "Release 1\n");
    put(release / "MUSICIANS" / "T" / "Tester" / "One.sid", "new");

    std::error_code ec;
    const bool ignoresCase = fs::exists(collection / "DOCUMENTS", ec);
    const InstallPlan plan = planInstall(release, collection);
    CHECK(hvscTopEntries(dir / "nowhere").empty());
    if (!ignoresCase) {
        // A volume that tells the spellings apart: they are the user's own, and stay.
        MESSAGE("the volume tells Documents from DOCUMENTS");
        CHECK(ownTopEntries(collection) == Names{"Documents/", "Musicians/", "custom/"});
        CHECK(hvscTopEntries(collection).empty());
        CHECK(plan.added == Names{"DOCUMENTS/", "MUSICIANS/"});
        CHECK(plan.replaced.empty());
        CHECK(plan.kept == Names{"Documents/", "Musicians/", "custom/"});
        const InstallResult result = installRelease(release, collection);
        REQUIRE_MESSAGE(result.ok, result.message);
        CHECK(read(collection / "Documents" / "mine.txt") == "the user's, inside");
        return;
    }
    // What macOS and Windows make by default: "DOCUMENTS" finds "Documents", which the
    // release replaces. Neither list may promise to keep it.
    MESSAGE("the volume takes Documents for DOCUMENTS");
    CHECK(ownTopEntries(collection) == Names{"custom/"});
    CHECK(hvscTopEntries(collection) == Names{"Documents/", "Musicians/"});
    CHECK(plan.added.empty());
    CHECK(plan.replaced == Names{"DOCUMENTS/", "MUSICIANS/"});
    CHECK(plan.kept == Names{"custom/"});
    const InstallResult result = installRelease(release, collection);
    REQUIRE_MESSAGE(result.ok, result.message);
    CHECK(result.plan == plan);
    CHECK_FALSE(fs::exists(collection / "DOCUMENTS" / "mine.txt"));
    CHECK(read(collection / "DOCUMENTS" / "hv_sids.txt") == "Release 1\n");
    CHECK(read(collection / "custom" / "Own.sid") == "mine");
}

TEST_CASE("updateObstacle: folders the update would empty, and things under HVSC's names")
{
    TempDir dir("flipsid-update");
    const fs::path collection = dir / "C64Music";
    CHECK(updateObstacle({}).empty());
    CHECK(updateObstacle(collection).empty()); // not there yet: made
    CHECK_FALSE(updateObstacle(collection.root_path()).empty()); // a whole disk
    makeCollection(collection);
    CHECK(updateObstacle(collection).empty());

    UpdateOptions options;
    options.source = "http://127.0.0.1:9/HVSC"; // nothing is asked of it
    options.release = 1;
    options.collection = collection;
    options.minFiles = 5;
    options.timeouts = fast;

    for (const fs::path& work : {unpackFolderFor(collection), downloadFolderFor(collection)}) {
        // A folder of that name that isn't the update's: a release unpacked by hand, say.
        put(work / "mine.txt", "not flipSID's");
        const std::string obstacle = updateObstacle(collection);
        CHECK(obstacle.find(fileio::utf8FromPath(work.filename())) != std::string::npos);
        CHECK(obstacle.find("in the way") != std::string::npos);
        // Nothing is asked of the server and nothing removed.
        const UpdateResult result = updateCollection(options);
        CHECK(result.error == UpdateError::Folder);
        CHECK(result.message == obstacle);
        CHECK(read(work / "mine.txt") == "not flipSID's");
        CHECK(installedRelease(collection) == std::optional<int>(84));
        // With the marker it is the update's own, and so is an empty one.
        put(work / workFolderMarker, "x");
        CHECK(updateObstacle(collection).empty());
        fs::remove_all(work);
        fs::create_directories(work);
        CHECK(updateObstacle(collection).empty());
        fs::remove_all(work);
    }

    // A folder that isn't an HVSC with things under HVSC's names: the release would
    // replace them, with everything inside.
    const fs::path stuff = dir / "Stuff";
    put(stuff / "notes.txt", "x");
    CHECK(updateObstacle(stuff).empty()); // HVSC's folders go in beside it
    put(stuff / "DEMOS" / "mine.txt", "my demos");
    put(stuff / "readme.1st", "my readme");
    std::string obstacle = updateObstacle(stuff);
    CHECK(obstacle.find("DEMOS/, readme.1st") == 0);
    CHECK(obstacle.find("isn't an HVSC") != std::string::npos);
    options.collection = stuff;
    const UpdateResult result = updateCollection(options);
    CHECK(result.error == UpdateError::Folder);
    CHECK(read(stuff / "DEMOS" / "mine.txt") == "my demos");
    CHECK_FALSE(fs::exists(downloadFolderFor(stuff)));

    // Spelled another way it is the same folder where the volume ignores case.
    const fs::path other = dir / "Other";
    put(other / "Games" / "mine.txt", "my games");
    std::error_code ec;
    obstacle = updateObstacle(other);
    if (fs::exists(other / "GAMES", ec)) {
        CHECK(obstacle.find("Games/") == 0);
    } else {
        CHECK(obstacle.empty());
    }
}

TEST_CASE("updateCollection: a collection behind a symbolic link is worked on where it is")
{
    TempDir dir("flipsid-update");
    const fs::path real = dir / "disk" / "C64Music";
    makeCollection(real);
    fs::create_directories(dir / "home");
    const fs::path link = dir / "home" / "C64Music";
    std::error_code ec;
    fs::create_directory_symlink(real, link, ec);
    if (ec) {
        MESSAGE("no symbolic links here (" << ec.message() << "), skipping");
        return;
    }
    CHECK(fs::equivalent(resolvedCollection(link), real));
    CHECK(resolvedCollection(link).filename() == "C64Music");
    CHECK(resolvedCollection(link.string() + "/").filename() == "C64Music");
    // One that isn't there yet stays what was asked for, whole.
    CHECK(resolvedCollection(dir / "new" / "C64Music").filename() == "C64Music");
    CHECK(resolvedCollection(dir / "new" / "C64Music").is_absolute());

    UpdateOptions options;
    options.release = 1;
    options.collection = link;
    options.minFiles = 5;
    options.timeouts = fast;
    {
        // The download breaks off: its part is beside the collection, not beside the link
        // (which may be on another volume, where the last step's renames couldn't reach).
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 870\r\nETag: \"r1\"\r\n\r\n" +
                             sampleArchive().substr(0, 300)});
        options.source = server.url("/HVSC");
        CHECK(updateCollection(options).error == UpdateError::Download);
        CHECK(fs::file_size(partPathFor(archivePathFor(real, 1))) == 300);
        CHECK(fs::exists(downloadFolderFor(real) / workFolderMarker));
        CHECK_FALSE(fs::exists(downloadFolderFor(link)));
    }
    {
        SeriesServer server({reply200(sampleArchive())});
        options.source = server.url("/HVSC");
        const UpdateResult result = updateCollection(options);
        REQUIRE_MESSAGE(result.ok(), result.message);
        CHECK(installedRelease(real) == std::optional<int>(1));
        CHECK(fs::is_symlink(link));
        CHECK(read(link / "custom" / "Own.sid") == "mine");
        CHECK_FALSE(fs::exists(downloadFolderFor(real)));
        CHECK_FALSE(fs::exists(unpackFolderFor(real)));
    }
}

TEST_CASE("requiredFreeBytes and freeBytesAt")
{
    // #85: 84.8 MB of archive wants 542.5 MB free (6 times it and 32 MiB), shown as "543 MB".
    CHECK(requiredFreeBytes(84'827'547) == 542'519'714);
    CHECK(requiredFreeBytes(84'827'547) == 84'827'547ull * 6 + 32ull * 1024 * 1024);
    TempDir dir("flipsid-install");
    const auto free = freeBytesAt(dir / "not" / "there" / "yet");
    REQUIRE(free);
    CHECK(*free > 0);
}

TEST_CASE("release addresses and the release check")
{
    CHECK(releaseArchiveUrl("http://hvsc.brona.dk/HVSC", 85) == "http://hvsc.brona.dk/HVSC/HVSC_85-all-of-them.7z");
    CHECK(releaseArchiveUrl("http://h/x//", 86) == "http://h/x/HVSC_86-all-of-them.7z");
    CHECK(releaseCheckUrl(defaultHvscSource) == "http://hvsc.brona.dk/HVSC/C64Music/DOCUMENTS/hv_sids.txt");
    // The folders beside the collection, whatever its path ends in.
    const fs::path c = fs::path("music") / "C64Music";
    CHECK(downloadFolderFor(c) == fs::path("music") / "C64Music.download");
    CHECK(unpackFolderFor(c) == fs::path("music") / "C64Music.new");
    CHECK(archivePathFor(c, 85) == fs::path("music") / "C64Music.download" / "HVSC_85.7z");
    for (const char* ending : {"/", "//"}) {
        fs::path typed = c;
        typed += ending;
        CAPTURE(typed);
        CHECK(downloadFolderFor(typed) == downloadFolderFor(c));
        CHECK(unpackFolderFor(typed) == unpackFolderFor(c));
        CHECK(archivePathFor(typed, 85) == archivePathFor(c, 85));
    }
    CHECK(downloadFolderFor("C64Music/") == fs::path("C64Music.download"));
    CHECK(downloadFolderFor(fs::path("/")) == fs::path("/.download")); // a root stays a root
    {
        SeriesServer server({reply200("# stub for old updaters\r\nRelease 85\r\n")});
        const ReleaseCheck check = latestRelease(server.url("/HVSC"), nullptr, fast);
        CHECK(check.release == std::optional<int>(85));
        CHECK(check.message.empty());
        CHECK(server.requests().at(0).find("GET /HVSC/C64Music/DOCUMENTS/hv_sids.txt HTTP/1.1") == 0);
    }
    {
        SeriesServer server({reply200("<html>maintenance</html>")});
        const ReleaseCheck check = latestRelease(server.url("/HVSC"), nullptr, fast);
        CHECK_FALSE(check.release);
        CHECK_FALSE(check.message.empty());
    }
    {
        SeriesServer server({"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n"});
        CHECK_FALSE(latestRelease(server.url("/HVSC"), nullptr, fast).release);
    }
}

TEST_CASE("updateCollection: download, unpack, check and install")
{
    TempDir dir("flipsid-update");
    const fs::path collection = dir / "C64Music";
    makeCollection(collection);
    SeriesServer server({reply200(sampleArchive(), "ETag: \"r1\"\r\n")});

    UpdateOptions options;
    options.source = server.url("/HVSC");
    options.release = 1;
    options.collection = collection;
    options.minFiles = 5;
    options.timeouts = fast;
    std::vector<UpdatePhase> phases;
    UpdateProgress lastDownload;
    const UpdateResult result = updateCollection(options, [&](const UpdateProgress& p) {
        if (phases.empty() || phases.back() != p.phase) {
            phases.push_back(p.phase);
        }
        if (p.phase == UpdatePhase::Downloading) {
            lastDownload = p;
        }
    });
    REQUIRE_MESSAGE(result.ok(), result.message);
    CHECK(phases == std::vector<UpdatePhase>{UpdatePhase::Downloading, UpdatePhase::Unpacking,
                                             UpdatePhase::Installing});
    CHECK(lastDownload.done == 870);
    CHECK(lastDownload.total == 870);
    CHECK(result.files == 5);
    CHECK(result.plan.replaced == Names{"DOCUMENTS/", "MUSICIANS/", "readme.1st"});
    CHECK(result.plan.added == Names{"EMPTY/"});
    CHECK(result.plan.kept == Names{"custom/", "notes.txt"});
    CHECK(server.requests().at(0).find("GET /HVSC/HVSC_1-all-of-them.7z HTTP/1.1") == 0);

    CHECK(installedRelease(collection) == std::optional<int>(1));
    CHECK(read(collection / "MUSICIANS" / "T" / "Tester" / "One.sid").size() == 772);
    CHECK(read(collection / "readme.1st") == "root file\n");
    CHECK(read(collection / "custom" / "Own.sid") == "mine");
    CHECK(read(collection / "notes.txt") == "my notes");
    CHECK_FALSE(fs::exists(collection / "DOCUMENTS" / "Gone.txt"));
    // Nothing of the work is left beside it.
    CHECK_FALSE(fs::exists(downloadFolderFor(collection)));
    CHECK_FALSE(fs::exists(unpackFolderFor(collection)));
    CHECK_FALSE(fs::exists(dir / "C64Music.old"));
}

TEST_CASE("updateCollection: a typed path with a separator at its end")
{
    TempDir dir("flipsid-update");
    const fs::path collection = dir / "C64Music";
    makeCollection(collection);
    UpdateOptions options;
    options.release = 1;
    options.collection = collection;
    options.collection += "/";
    options.minFiles = 5;
    options.timeouts = fast;
    {
        // The download breaks off: its part is beside the collection, not inside it.
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 870\r\nETag: \"r1\"\r\n\r\n" +
                             sampleArchive().substr(0, 300)});
        options.source = server.url("/HVSC");
        CHECK(updateCollection(options).error == UpdateError::Download);
        CHECK(fs::file_size(partPathFor(dir / "C64Music.download" / "HVSC_1.7z")) == 300);
        CHECK(ownTopEntries(collection) == Names{"custom/", "notes.txt"});
    }
    SeriesServer server({reply200(sampleArchive())});
    options.source = server.url("/HVSC");
    const UpdateResult result = updateCollection(options);
    REQUIRE_MESSAGE(result.ok(), result.message);
    CHECK(result.plan.kept == Names{"custom/", "notes.txt"});
    CHECK(installedRelease(collection) == std::optional<int>(1));
    CHECK(ownTopEntries(collection) == Names{"EMPTY/", "custom/", "notes.txt"});
    // Nothing of the work is left, beside the collection or in it.
    Names beside;
    for (const fs::directory_entry& entry : fs::directory_iterator(dir.path())) {
        beside.push_back(entry.path().filename().string());
    }
    CHECK(beside == Names{"C64Music"});
}

TEST_CASE("updateCollection: free space is asked for with a whole archive waiting too")
{
    TempDir dir("flipsid-update");
    const fs::path collection = dir / "C64Music";
    makeCollection(collection);
    // An archive from an earlier try that needs more room than any disk has: 8 TiB of
    // holes. A file system that can't make such a file has nothing to show here.
    const fs::path archive = archivePathFor(collection, 1);
    put(archive, "7z");
    put(downloadFolderFor(collection) / workFolderMarker, "the update's own folder");
    constexpr std::uint64_t huge = 8ull << 40;
    std::error_code ec;
    fs::resize_file(archive, huge, ec);
    if (ec) {
        MESSAGE("no sparse files here (" << ec.message() << "), skipping");
        return;
    }
    UpdateOptions options;
    options.source = "http://127.0.0.1:9/HVSC"; // nothing is asked of it
    options.release = 1;
    options.collection = collection;
    options.minFiles = 5;
    options.timeouts = fast;
    bool progressed = false;
    const UpdateResult result = updateCollection(options, [&](const UpdateProgress&) { progressed = true; });
    CHECK(result.error == UpdateError::Space);
    CHECK(result.needed == requiredFreeBytes(huge) - huge);
    const auto free = freeBytesAt(collection);
    REQUIRE(free);
    CHECK(result.available < result.needed);
    CHECK_FALSE(progressed); // unpacking never started
    // The archive stays for a try with more room, and the collection is as it was.
    CHECK(fs::file_size(archive) == huge);
    CHECK(installedRelease(collection) == std::optional<int>(84));
    CHECK_FALSE(fs::exists(unpackFolderFor(collection)));
}

TEST_CASE("updateCollection: what goes wrong leaves the collection alone")
{
    TempDir dir("flipsid-update");
    const fs::path collection = dir / "C64Music";
    makeCollection(collection);
    UpdateOptions options;
    options.release = 1;
    options.collection = collection;
    options.minFiles = 5;
    options.timeouts = fast;
    const auto untouched = [&] {
        CHECK(installedRelease(collection) == std::optional<int>(84));
        CHECK(read(collection / "MUSICIANS" / "T" / "Tester" / "One.sid") == "old");
        CHECK(read(collection / "custom" / "Own.sid") == "mine");
        CHECK_FALSE(fs::exists(unpackFolderFor(collection)));
    };
    const fs::path archive = downloadFolderFor(collection) / "HVSC_1.7z";
    {
        // The download breaks off: the part stays for the next try.
        SeriesServer server({"HTTP/1.1 200 OK\r\nContent-Length: 870\r\nETag: \"r1\"\r\n\r\n" +
                             sampleArchive().substr(0, 300)});
        options.source = server.url("/HVSC");
        const UpdateResult result = updateCollection(options);
        CHECK(result.error == UpdateError::Download);
        CHECK_FALSE(result.https);
        untouched();
        CHECK(fs::file_size(partPathFor(archive)) == 300);
    }
    {
        // ... which asks for the rest only.
        SeriesServer server({"HTTP/1.1 206 Partial Content\r\nContent-Length: 570\r\n"
                             "Content-Range: bytes 300-869/870\r\n\r\n" +
                             sampleArchive().substr(300)});
        options.source = server.url("/HVSC");
        options.minFiles = 6; // and then it isn't what was asked for
        const UpdateResult result = updateCollection(options);
        CHECK(server.requests().at(0).find("Range: bytes=300-\r\n") != std::string::npos);
        CHECK(result.error == UpdateError::Verify);
        CHECK(result.files == 5);
        untouched();
        // A wrong archive isn't kept.
        CHECK_FALSE(fs::exists(archive));
        options.minFiles = 5;
    }
    {
        // Another release than the one asked for.
        SeriesServer server({reply200(sampleArchive())});
        options.source = server.url("/HVSC");
        options.release = 2;
        const UpdateResult result = updateCollection(options);
        CHECK(result.error == UpdateError::Verify);
        CHECK(result.message.find("release 1") != std::string::npos);
        untouched();
        options.release = 1;
    }
    {
        // Not an archive at all.
        SeriesServer server({reply200(std::string(2000, 'x'))});
        options.source = server.url("/HVSC");
        CHECK(updateCollection(options).error == UpdateError::Unpack);
        untouched();
        CHECK_FALSE(fs::exists(archive));
    }
    {
        SeriesServer server({"HTTP/1.1 301 Moved\r\nLocation: https://hvsc.brona.dk/HVSC/x.7z\r\nContent-Length: 0\r\n\r\n"});
        options.source = server.url("/HVSC");
        const UpdateResult result = updateCollection(options);
        CHECK(result.error == UpdateError::Download);
        CHECK(result.https);
        untouched();
    }
    {
        // Cancelled while unpacking: the whole archive stays and isn't fetched again.
        SeriesServer server({reply200(sampleArchive())});
        options.source = server.url("/HVSC");
        http::CancelToken cancel;
        const UpdateResult result = updateCollection(
            options,
            [&](const UpdateProgress& p) {
                if (p.phase == UpdatePhase::Unpacking) {
                    cancel.cancel();
                }
            },
            &cancel);
        CHECK(result.error == UpdateError::Cancelled);
        untouched();
        CHECK(fs::file_size(archive) == 870);

        // No server this time: nothing is asked of it.
        options.source = "http://127.0.0.1:9/HVSC";
        const UpdateResult again = updateCollection(options);
        REQUIRE_MESSAGE(again.ok(), again.message);
        CHECK(installedRelease(collection) == std::optional<int>(1));
        CHECK(read(collection / "custom" / "Own.sid") == "mine");
    }
    CHECK(updateCollection(UpdateOptions{}).error == UpdateError::Download);
}

// The real thing, when FLIPSID_HVSC_FULL_UPDATE names the source ("http://hvsc.brona.dk/HVSC"):
// asks which release there is, downloads its 85 MB, unpacks 376 MB into a temporary folder
// and installs it over a small collection. Never part of a normal run.
TEST_SUITE("hvsc")
{
    TEST_CASE("updateCollection: a real release from the real server")
    {
        const char* source = std::getenv("FLIPSID_HVSC_FULL_UPDATE");
        if (!source || !*source) {
            MESSAGE("FLIPSID_HVSC_FULL_UPDATE isn't set, skipping");
            markSkipped();
            return;
        }
        const ReleaseCheck check = latestRelease(source);
        REQUIRE_MESSAGE(check.release, check.message);
        TempDir dir("flipsid-update-hvsc");
        const fs::path collection = dir / "C64Music";
        makeCollection(collection);
        UpdateOptions options;
        options.source = source;
        options.release = *check.release;
        options.collection = collection;
        UpdateProgress last;
        std::uint64_t downloaded = 0;
        const auto started = std::chrono::steady_clock::now();
        const UpdateResult result = updateCollection(options, [&](const UpdateProgress& p) {
            if (p.phase == UpdatePhase::Downloading) {
                downloaded = p.done;
            }
            last = p;
        });
        REQUIRE_MESSAGE(result.ok(), result.message);
        const auto seconds =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
        MESSAGE("HVSC #" << *check.release << ": " << downloaded << " bytes downloaded, " << result.files
                         << " files, " << seconds << " s");
        CHECK(result.files > 50'000);
        CHECK(installedRelease(collection) == check.release);
        CHECK(result.plan.kept == Names{"custom/", "notes.txt"});
        CHECK(read(collection / "custom" / "Own.sid") == "mine");
        CHECK(fs::is_regular_file(collection / "DOCUMENTS" / "Songlengths.md5"));
        CHECK(fs::is_regular_file(collection / "MUSICIANS" / "H" / "Hubbard_Rob" / "Commando.sid"));
        CHECK_FALSE(fs::exists(collection / "MUSICIANS" / "M" / "Mine"));
        CHECK_FALSE(fs::exists(downloadFolderFor(collection)));
        CHECK_FALSE(fs::exists(unpackFolderFor(collection)));
    }
}

} // namespace
} // namespace flipsid
