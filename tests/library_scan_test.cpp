// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library's collection scan and index cache on a small hand-made collection
// (fixtures/fake_collection.h): what a scan finds, what a later scan reads again after
// files and folders change, the cache's round trip, and a damaged cache being refused.
// The real collection is in library_scan_hvsc_test.cpp.

#include "fixtures/fake_collection.h"
#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>
#include <flipsid/library/catalog.h>
#include <flipsid/library/scanner.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace flipsid {
namespace {

namespace fs = std::filesystem;
using library::Catalog;
using library::CatalogFile;
using library::CatalogFileStatus;
using library::CatalogFolder;
using library::ScanResult;
using test::FakeCollection;

std::map<std::string, const CatalogFile*> byPath(const Catalog& catalog)
{
    std::map<std::string, const CatalogFile*> out;
    for (const CatalogFile& file : catalog.files) {
        out[catalog.hvscPath(file)] = &file;
    }
    return out;
}

ScanResult scan(const FakeCollection& collection, std::shared_ptr<const Catalog> previous = nullptr,
                library::ScanOptions options = {})
{
    ScanResult result = library::scanCollection(collection.root(), std::move(previous), options);
    REQUIRE_MESSAGE(result.catalog, result.error);
    return result;
}

TEST_CASE("scan: finds the tunes, hashes and parses them")
{
    FakeCollection collection;
    library::ScanProgress progress;
    const ScanResult result =
        library::scanCollection(collection.root(), nullptr, {}, &progress, nullptr);
    REQUIRE_MESSAGE(result.catalog, result.error);
    const Catalog& catalog = *result.catalog;
    CHECK(result.changed);
    CHECK(result.contentChanged);
    CHECK(catalog.hvscVersion == 85);
    CHECK(catalog.root == fileio::utf8FromPath(library::normalCollectionRoot(collection.root())));

    // Six tunes and one broken .sid; readme.txt isn't looked at.
    CHECK(result.stats.files == 7);
    CHECK(result.stats.tunes == 6);
    CHECK(result.stats.notTunes == 1);
    CHECK(result.stats.unreadable == 0);
    CHECK(result.stats.filesRead == 7);
    CHECK(catalog.tuneCount() == 6);
    CHECK(progress.filesFound.load() == 7);
    CHECK(progress.filesRead.load() == 7);
    CHECK(progress.reading.load());

    const auto files = byPath(catalog);
    for (const test::TuneSpec& spec : collection.tunes()) {
        CAPTURE(spec.path);
        const auto it = files.find("/" + spec.path);
        REQUIRE(it != files.end());
        const CatalogFile& file = *it->second;
        CHECK(file.status == CatalogFileStatus::Tune);
        CHECK(file.md5 == FakeCollection::md5Of(spec));
        CHECK(file.size == test::makeTuneFile(spec).size());
        const auto info = catalog.tuneInfo(file);
        REQUIRE(info);
        CHECK(info->title == library::windows1252ToUtf8(spec.title));
        CHECK(info->author == library::windows1252ToUtf8(spec.author));
        CHECK(info->released == spec.released);
        CHECK(info->songs == spec.songs);
        CHECK(info->isRsid() == spec.rsid);
    }
    const auto broken = files.find("/DEMOS/0-9/Broken.sid");
    REQUIRE(broken != files.end());
    CHECK(broken->second->status == CatalogFileStatus::NotTune);
    CHECK(broken->second->headerError == library::TuneHeaderError::UnsupportedVersion);
    CHECK_FALSE(catalog.tuneInfo(*broken->second));

    // Folders come after their parents, and each one's files are its own.
    REQUIRE(!catalog.folders.empty());
    CHECK(catalog.view(catalog.folders[0].path).empty());
    for (std::uint32_t i = 1; i < catalog.folders.size(); ++i) {
        CHECK(catalog.folders[i].parent < i);
    }
    for (std::uint32_t i = 0; i < catalog.folders.size(); ++i) {
        const auto& folder = catalog.folders[i];
        for (std::uint32_t f = folder.firstFile; f < folder.firstFile + folder.fileCount; ++f) {
            CHECK(catalog.files[f].folder == i);
        }
    }
}

TEST_CASE("scan: a later scan reads only what changed")
{
    FakeCollection collection;
    // Fixed times, so each change below is seen whatever the file system's resolution.
    for (const auto& entry : fs::recursive_directory_iterator(collection.root())) {
        FakeCollection::setTime(entry.path(), 0);
    }
    FakeCollection::setTime(collection.root(), 0);
    const ScanResult first = scan(collection);

    SUBCASE("nothing changed: the same catalog, nothing read")
    {
        const ScanResult again = scan(collection, first.catalog);
        CHECK(again.catalog == first.catalog);
        CHECK_FALSE(again.changed);
        CHECK_FALSE(again.contentChanged);
        CHECK(again.stats.filesRead == 0);
        CHECK(again.stats.foldersListed == 0);
        CHECK(again.stats.files == first.stats.files);
    }
    SUBCASE("a new file: its folder is listed and only it is read")
    {
        test::TuneSpec added;
        added.path = "MUSICIANS/H/Hubbard_Rob/Monty.sid";
        added.title = "Monty on the Run";
        added.dataByte = 42;
        const fs::path file = collection.root() / added.path;
        test::writeBytes(file, test::makeTuneFile(added));
        FakeCollection::setTime(file.parent_path(), 10);
        const ScanResult again = scan(collection, first.catalog);
        CHECK(again.changed);
        CHECK(again.contentChanged);
        CHECK(again.stats.filesRead == 1);
        CHECK(again.stats.foldersListed == 1);
        CHECK(again.stats.tunes == 7);
        const auto files = byPath(*again.catalog);
        REQUIRE(files.count("/MUSICIANS/H/Hubbard_Rob/Monty.sid") == 1);
        CHECK(files.at("/MUSICIANS/H/Hubbard_Rob/Monty.sid")->md5 == FakeCollection::md5Of(added));
        // The others kept their records.
        CHECK(files.at("/MUSICIANS/H/Hubbard_Rob/Commando.sid")->md5 ==
              FakeCollection::md5Of(collection.tunes()[0]));
    }
    SUBCASE("a removed file and a new folder")
    {
        fs::remove(collection.root() / "GAMES" / "A-F" / "Ace.sid");
        FakeCollection::setTime(collection.root() / "GAMES" / "A-F", 20);
        test::TuneSpec added;
        added.path = "GAMES/G-L/Last_Ninja.sid";
        added.dataByte = 43;
        test::writeBytes(collection.root() / added.path, test::makeTuneFile(added));
        FakeCollection::setTime(collection.root() / "GAMES", 20);
        const ScanResult again = scan(collection, first.catalog);
        CHECK(again.contentChanged);
        CHECK(again.stats.filesRead == 1);
        const auto files = byPath(*again.catalog);
        CHECK(files.count("/GAMES/A-F/Ace.sid") == 0);
        CHECK(files.count("/GAMES/G-L/Last_Ninja.sid") == 1);
    }
    SUBCASE("a file changed in place: only a scan of every file sees it")
    {
        test::TuneSpec changed = collection.tunes()[2];
        changed.title = "Wizball (fixed)";
        const fs::path file = collection.root() / changed.path;
        test::writeBytes(file, test::makeTuneFile(changed));
        FakeCollection::setTime(file, 30);
        FakeCollection::setTime(file.parent_path(), 0); // as if the folder didn't change

        const ScanResult quick = scan(collection, first.catalog);
        CHECK_FALSE(quick.contentChanged);
        CHECK(quick.stats.filesRead == 0);

        library::ScanOptions everyFile;
        everyFile.checkEveryFile = true;
        const ScanResult thorough = scan(collection, first.catalog, everyFile);
        CHECK(thorough.contentChanged);
        CHECK(thorough.stats.filesRead == 1);
        CHECK(thorough.stats.foldersListed == thorough.stats.folders);
        const CatalogFile* record = byPath(*thorough.catalog).at("/" + changed.path);
        CHECK(record->md5 == FakeCollection::md5Of(changed));
        CHECK(thorough.catalog->view(record->title) == "Wizball (fixed)");
    }
    SUBCASE("a file touched but the same: read again, the content hasn't changed")
    {
        const fs::path file = collection.root() / collection.tunes()[3].path;
        FakeCollection::setTime(file, 40);
        FakeCollection::setTime(file.parent_path(), 40);
        const ScanResult again = scan(collection, first.catalog);
        CHECK(again.changed);
        CHECK_FALSE(again.contentChanged);
        CHECK(again.stats.filesRead == 1);
    }
    SUBCASE("a new HVSC version checks every file")
    {
        test::writeText(collection.root() / "DOCUMENTS" / "hv_sids.txt", "Release 86\r\n");
        const ScanResult again = scan(collection, first.catalog);
        CHECK(again.catalog->hvscVersion == 86);
        CHECK(again.changed);
        CHECK(again.contentChanged);
        CHECK(again.stats.foldersListed == again.stats.folders);
        CHECK(again.stats.filesRead == 0);
    }
    SUBCASE("reading everything again")
    {
        library::ScanOptions reread;
        reread.rereadEverything = true;
        const ScanResult again = scan(collection, first.catalog, reread);
        CHECK(again.stats.filesRead == 7);
        CHECK_FALSE(again.contentChanged);
    }
    SUBCASE("a catalog read by another version of the header parser: every file again")
    {
        auto older = std::make_shared<Catalog>(*first.catalog);
        older->parserVersion = library::tuneParserVersion - 1;
        const ScanResult again = scan(collection, older);
        CHECK(again.stats.filesRead == 7);
        CHECK(again.changed);
        CHECK(again.contentChanged);
        CHECK(again.catalog->parserVersion == library::tuneParserVersion);
    }
    SUBCASE("a catalog of another root is ignored")
    {
        auto other = std::make_shared<Catalog>(*first.catalog);
        other->root = "/somewhere/else";
        const ScanResult again = scan(collection, other);
        CHECK(again.stats.filesRead == 7);
    }
}

TEST_CASE("scan: a missing root, an empty one, and cancelling")
{
    test::TempDir dir("flipsid-scan");
    const ScanResult missing = library::scanCollection(dir.path() / "nothing", nullptr);
    CHECK_FALSE(missing.catalog);
    CHECK_FALSE(missing.error.empty());
    CHECK_FALSE(missing.cancelled);

    const ScanResult empty = library::scanCollection(dir.path(), nullptr);
    REQUIRE(empty.catalog);
    CHECK(empty.catalog->files.empty());
    CHECK(empty.catalog->hvscVersion == 0);

    FakeCollection collection;
    std::atomic<bool> cancel{true};
    const ScanResult cancelled =
        library::scanCollection(collection.root(), nullptr, {}, nullptr, &cancel);
    CHECK(cancelled.cancelled);
    CHECK_FALSE(cancelled.catalog);
}

TEST_CASE("scan: hidden files, other extensions, and a trailing separator on the root")
{
    FakeCollection collection;
    test::TuneSpec hidden;
    hidden.path = ".hidden/Secret.sid";
    test::writeBytes(collection.root() / hidden.path, test::makeTuneFile(hidden));
    test::TuneSpec psid;
    psid.path = "extra/Upper.PSID";
    psid.dataByte = 7;
    test::writeBytes(collection.root() / psid.path, test::makeTuneFile(psid));

    const ScanResult result = library::scanCollection(collection.root() / "", nullptr);
    REQUIRE(result.catalog);
    const auto files = byPath(*result.catalog);
    CHECK(files.count("/.hidden/Secret.sid") == 0);
    CHECK(files.count("/extra/Upper.PSID") == 1);
    CHECK(result.catalog->root ==
          fileio::utf8FromPath(library::normalCollectionRoot(collection.root())));

    CHECK(library::isTuneFileName("a.sid"));
    CHECK(library::isTuneFileName("A.SID"));
    CHECK(library::isTuneFileName("a.rsid"));
    CHECK_FALSE(library::isTuneFileName("a.mus"));
    CHECK_FALSE(library::isTuneFileName("sid"));
}

TEST_CASE("scan: the HVSC version from hv_sids.txt or the newest update script")
{
    test::TempDir dir("flipsid-version");
    CHECK(library::readHvscVersion(dir.path()) == 0);
    const fs::path documents = dir.path() / "DOCUMENTS";
    test::writeText(documents / "Update83.hvs", "# Resulting Version: 83\r\n");
    test::writeText(documents / "Update84.hvs", "# High Voltage SID Collection: Update #84\r\n"
                                                "#\r\n# Resulting Version: 84\r\n");
    test::writeText(documents / "Update9.hvs", "# Resulting Version: 2.3\r\n");
    CHECK(library::readHvscVersion(dir.path()) == 84);
    test::writeText(documents / "hv_sids.txt", "# stub for old updaters\r\nRelease 85\r\n");
    CHECK(library::readHvscVersion(dir.path()) == 85);
    // Old versions weren't whole numbers.
    test::writeText(documents / "hv_sids.txt", "Release 5.8\r\n");
    CHECK(library::readHvscVersion(dir.path()) == 84);
}

TEST_CASE("index cache: round trip")
{
    FakeCollection collection;
    const ScanResult result = scan(collection);
    const Catalog& catalog = *result.catalog;
    test::TempDir dir("flipsid-cache");
    const fs::path file = dir.path() / "cache" / "library.index";
    std::string error;
    REQUIRE_MESSAGE(library::saveCatalog(file, catalog, error), error);

    const auto loaded = library::loadCatalog(file, error);
    REQUIRE_MESSAGE(loaded, error);
    CHECK(loaded->root == catalog.root);
    CHECK(loaded->hvscVersion == catalog.hvscVersion);
    CHECK(loaded->text == catalog.text);
    REQUIRE(loaded->folders.size() == catalog.folders.size());
    REQUIRE(loaded->files.size() == catalog.files.size());
    for (std::size_t i = 0; i < catalog.folders.size(); ++i) {
        const auto& a = catalog.folders[i];
        const auto& b = loaded->folders[i];
        CHECK(catalog.view(a.path) == loaded->view(b.path));
        CHECK(a.modified == b.modified);
        CHECK(a.parent == b.parent);
        CHECK(a.firstFile == b.firstFile);
        CHECK(a.fileCount == b.fileCount);
    }
    for (std::size_t i = 0; i < catalog.files.size(); ++i) {
        const CatalogFile& a = catalog.files[i];
        const CatalogFile& b = loaded->files[i];
        CAPTURE(catalog.hvscPath(a));
        CHECK(catalog.hvscPath(a) == loaded->hvscPath(b));
        CHECK(a.size == b.size);
        CHECK(a.modified == b.modified);
        CHECK(a.md5 == b.md5);
        CHECK(a.status == b.status);
        CHECK(a.headerError == b.headerError);
        const auto x = catalog.tuneInfo(a);
        const auto y = loaded->tuneInfo(b);
        REQUIRE(x.has_value() == y.has_value());
        if (x) {
            CHECK(x->title == y->title);
            CHECK(x->author == y->author);
            CHECK(x->released == y->released);
            CHECK(x->speed == y->speed);
            CHECK(x->dataSize == y->dataSize);
            CHECK(x->loadAddress == y->loadAddress);
            CHECK(x->initAddress == y->initAddress);
            CHECK(x->playAddress == y->playAddress);
            CHECK(x->songs == y->songs);
            CHECK(x->startSong == y->startSong);
            CHECK(x->flags == y->flags);
            CHECK(x->format == y->format);
            CHECK(x->version == y->version);
            CHECK(x->secondSidByte == y->secondSidByte);
        }
    }
    // The same bytes each time, so an unchanged catalog saves the same file.
    CHECK(library::serializeCatalog(*loaded) == library::serializeCatalog(catalog));

    // A loaded cache is as good as a scan for the next one.
    const ScanResult again =
        library::scanCollection(collection.root(), std::make_shared<const Catalog>(*loaded));
    REQUIRE(again.catalog);
    CHECK_FALSE(again.changed);
    CHECK(again.stats.filesRead == 0);
}

TEST_CASE("index cache: damaged, foreign and missing files are refused")
{
    FakeCollection collection;
    const std::string good = library::serializeCatalog(*scan(collection).catalog);
    std::string error;
    REQUIRE(library::deserializeCatalog(good, error));

    SUBCASE("missing")
    {
        test::TempDir dir("flipsid-cache");
        CHECK_FALSE(library::loadCatalog(dir.path() / "none", error));
        CHECK_FALSE(error.empty());
    }
    SUBCASE("not a cache")
    {
        CHECK_FALSE(library::deserializeCatalog("hello", error));
        CHECK_FALSE(library::deserializeCatalog("", error));
    }
    SUBCASE("another schema")
    {
        std::string other = good;
        other[8] = static_cast<char>(other[8] + 1);
        CHECK_FALSE(library::deserializeCatalog(other, error));
        CHECK(error.find("schema") != std::string::npos);
    }
    SUBCASE("every truncation")
    {
        for (std::size_t size = 0; size < good.size(); size += (size < 200 ? 1 : 97)) {
            CAPTURE(size);
            CHECK_FALSE(library::deserializeCatalog(std::string_view(good).substr(0, size), error));
        }
    }
    SUBCASE("a flipped byte anywhere")
    {
        for (std::size_t at = 0; at < good.size(); at += 13) {
            std::string bad = good;
            bad[at] = static_cast<char>(bad[at] ^ 0x5A);
            CAPTURE(at);
            CHECK_FALSE(library::deserializeCatalog(bad, error));
        }
    }
    SUBCASE("records that point outside the catalog, even with a good checksum")
    {
        Catalog catalog = *scan(collection).catalog;
        REQUIRE(!catalog.files.empty());
        SUBCASE("text")
        {
            catalog.files[0].title.offset = static_cast<std::uint32_t>(catalog.text.size());
            catalog.files[0].title.size = 1;
        }
        SUBCASE("folder")
        {
            catalog.files[0].folder = static_cast<std::uint32_t>(catalog.folders.size());
        }
        SUBCASE("parent")
        {
            catalog.folders.back().parent = static_cast<std::uint32_t>(catalog.folders.size());
        }
        SUBCASE("songs")
        {
            catalog.files[0].header.songs = 0;
        }
        SUBCASE("file range")
        {
            catalog.folders[0].fileCount = static_cast<std::uint32_t>(catalog.files.size() + 1);
        }
        // Records in bounds that don't make a tree, which would lead a later scan around.
        const auto folderNamed = [&catalog](std::string_view path) {
            for (CatalogFolder& folder : catalog.folders) {
                if (catalog.view(folder.path) == path) {
                    return &folder;
                }
            }
            FAIL("no folder " << path);
            return &catalog.folders[0];
        };
        SUBCASE("a folder without a path")
        {
            folderNamed("DOCUMENTS")->path = {};
        }
        SUBCASE("a folder with its parent's path")
        {
            folderNamed("MUSICIANS/H")->path = folderNamed("MUSICIANS")->path;
        }
        SUBCASE("a folder under the wrong parent")
        {
            folderNamed("MUSICIANS/H/Hubbard_Rob")->parent = 0;
        }
        SUBCASE("the root with a path")
        {
            catalog.folders[0].path = folderNamed("MUSICIANS")->path;
        }
        SUBCASE("a file without a name")
        {
            catalog.files[0].name = {};
        }
        SUBCASE("a file in no folder's range")
        {
            const auto folder =
                std::find_if(catalog.folders.begin(), catalog.folders.end(),
                             [](const CatalogFolder& f) { return f.fileCount > 1; });
            REQUIRE(folder != catalog.folders.end());
            ++folder->firstFile;
            --folder->fileCount;
        }
        CHECK_FALSE(library::deserializeCatalog(library::serializeCatalog(catalog), error));
        CHECK_FALSE(error.empty());
    }
}

// Folder links: symbolic links on POSIX systems. Windows needs a privilege or developer
// mode to make them, so there the tests skip when they can't.
bool linkFolder(const fs::path& target, const fs::path& link)
{
    std::error_code ec;
    fs::create_directory_symlink(target, link, ec);
    if (ec) {
        MESSAGE("can't make a folder link here, skipped: " << ec.message());
        return false;
    }
    return true;
}

TEST_CASE("scan: a folder link back to a folder above it is left out")
{
    FakeCollection collection;
    const ScanResult plain = scan(collection);
    SUBCASE("to the root")
    {
        if (!linkFolder(".", collection.root() / "self")) {
            return;
        }
    }
    SUBCASE("to its parent, twice")
    {
        const fs::path folder = collection.root() / "MUSICIANS" / "H";
        if (!linkFolder("..", folder / "up") || !linkFolder("..", folder / "up2")) {
            return;
        }
    }
    const ScanResult looped = scan(collection);
    CHECK(looped.stats.files == plain.stats.files);
    CHECK(looped.stats.folders == plain.stats.folders);
    CHECK(looped.stats.skippedFolders >= 1);
    CHECK_FALSE(looped.skippedFolders.empty());
    CHECK(looped.stats.unreadableFolders == 0);

    // And from a catalog that has them: a later scan keeps them out too.
    const ScanResult again = scan(collection, looped.catalog);
    CHECK(again.stats.files == plain.stats.files);
    CHECK(again.stats.folders == plain.stats.folders);
}

TEST_CASE("scan: a folder link to something that isn't there")
{
    FakeCollection collection;
    test::TempDir outside("flipsid-outside");
    test::TuneSpec extra;
    extra.path = "Extra.sid";
    extra.dataByte = 50;
    const fs::path target = outside.path() / "tunes";
    test::writeBytes(target / extra.path, test::makeTuneFile(extra));
    const fs::path moved = outside.path() / "moved";
    const std::string extraPath = "/ext/Extra.sid";

    SUBCASE("it was there, then it's gone, then it's back")
    {
        if (!linkFolder(target, collection.root() / "ext")) {
            return;
        }
        const ScanResult first = scan(collection);
        REQUIRE(byPath(*first.catalog).count(extraPath) == 1);

        // The folder that holds the link doesn't change: only its target goes.
        fs::rename(target, moved);
        const ScanResult gone = scan(collection, first.catalog);
        CHECK(byPath(*gone.catalog).count(extraPath) == 1); // kept, as the last scan had it
        CHECK(gone.stats.unreadableFolders == 1);
        REQUIRE(gone.unreadableFolders.size() == 1);
        CHECK(gone.unreadableFolders[0] == "ext");

        fs::rename(moved, target);
        const ScanResult back = scan(collection, gone.catalog);
        CHECK(byPath(*back.catalog).count(extraPath) == 1);
        CHECK(back.stats.unreadableFolders == 0);
        CHECK(back.stats.filesRead == 0); // its record was kept
        const ScanResult settled = scan(collection, back.catalog);
        CHECK_FALSE(settled.changed);
    }
    SUBCASE("it wasn't there at first: found when it comes")
    {
        fs::rename(target, moved);
        if (!linkFolder(target, collection.root() / "ext")) {
            return;
        }
        const ScanResult first = scan(collection);
        CHECK(byPath(*first.catalog).count(extraPath) == 0);
        CHECK(first.stats.unreadableFolders == 0); // it can't be told from a link to a file

        fs::rename(moved, target);
        const ScanResult back = scan(collection, first.catalog);
        CHECK(byPath(*back.catalog).count(extraPath) == 1);
        CHECK(back.stats.filesRead == 1);
    }
}

#ifndef _WIN32
// Takes a folder's permissions away while it lives, and gives them back whatever happens.
class NoAccess {
public:
    explicit NoAccess(fs::path folder) : folder_(std::move(folder))
    {
        fs::permissions(folder_, fs::perms::none);
    }
    ~NoAccess() { restore(); }
    NoAccess(const NoAccess&) = delete;
    NoAccess& operator=(const NoAccess&) = delete;

    void restore()
    {
        std::error_code ec;
        fs::permissions(folder_, fs::perms::owner_all | fs::perms::group_read |
                                     fs::perms::group_exec | fs::perms::others_read |
                                     fs::perms::others_exec,
                        ec);
    }
    // Root can read it anyway (the Linux check runs the tests as root).
    bool works() const
    {
        std::error_code ec;
        fs::directory_iterator it(folder_, ec);
        if (!ec) {
            MESSAGE("permissions don't stop this user, skipped");
        }
        return static_cast<bool>(ec);
    }

private:
    fs::path folder_;
};

TEST_CASE("scan: a folder that can't be read keeps what it had and is read again later")
{
    FakeCollection collection;
    const fs::path galway = collection.root() / "MUSICIANS" / "G" / "Galway_Martin";
    const std::string wizball = "/MUSICIANS/G/Galway_Martin/Wizball.sid";
    const ScanResult first = scan(collection);
    REQUIRE(byPath(*first.catalog).count(wizball) == 1);
    library::ScanOptions everyFile;
    everyFile.checkEveryFile = true;

    SUBCASE("it can't be listed")
    {
        NoAccess locked(galway);
        if (!locked.works()) {
            return;
        }
        const ScanResult refused = scan(collection, first.catalog, everyFile);
        CHECK(byPath(*refused.catalog).count(wizball) == 1);
        CHECK(refused.stats.tunes == first.stats.tunes);
        CHECK(refused.stats.unreadableFolders == 1);
        REQUIRE(refused.unreadableFolders.size() == 1);
        CHECK(refused.unreadableFolders[0] == "MUSICIANS/G/Galway_Martin");

        // A plain scan after it's readable again lists it again, without reading the file.
        locked.restore();
        const ScanResult back = scan(collection, refused.catalog);
        CHECK(back.stats.unreadableFolders == 0);
        CHECK(back.stats.tunes == first.stats.tunes);
        CHECK(back.stats.filesRead == 0);
        CHECK(back.stats.foldersListed >= 1);
    }
    SUBCASE("its parent can't be looked into, on a scan that keeps the parent")
    {
        NoAccess locked(galway.parent_path());
        if (!locked.works()) {
            return;
        }
        const ScanResult refused = scan(collection, first.catalog);
        CHECK(byPath(*refused.catalog).count(wizball) == 1);
        CHECK(refused.stats.unreadableFolders == 1);
        locked.restore();
        const ScanResult back = scan(collection, refused.catalog);
        CHECK(back.stats.unreadableFolders == 0);
        CHECK(back.stats.tunes == first.stats.tunes);
    }
    SUBCASE("it couldn't be listed on the first scan")
    {
        ScanResult refused;
        {
            NoAccess locked(galway);
            if (!locked.works()) {
                return;
            }
            refused = scan(collection);
        }
        CHECK(byPath(*refused.catalog).count(wizball) == 0);
        CHECK(refused.stats.unreadableFolders == 1);
        const ScanResult back = scan(collection, refused.catalog);
        CHECK(byPath(*back.catalog).count(wizball) == 1);
        CHECK(back.stats.filesRead == 1);
    }
}
#endif

} // namespace
} // namespace flipsid
