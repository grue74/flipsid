// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Playlists to and from .m3u files (ui/playlist_m3u.h, #155, #317): what's exported comes
// back as it was, on the fake collection (no HVSC needed).

#include "fixtures/fake_collection.h"
#include "fixtures/fake_library.h"
#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>
#include <flipsid/playlist/m3u.h>
#include <flipsid/playlist/playlist.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/playlist_m3u.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace flipsid::ui {
namespace {

using test::FakeCollection;
using test::TuneSpec;

// The default tunes, and one that starts on its second subtune: what a playlist file
// leaves out mustn't be taken for the start subtune when the entry was subtune 1.
std::vector<TuneSpec> tunesWithLateStart()
{
    std::vector<TuneSpec> tunes = test::defaultTunes();
    TuneSpec late;
    late.path = "MUSICIANS/T/Tel_Jeroen/Late_Start.sid";
    late.title = "Late Start";
    late.author = "Jeroen Tel";
    late.songs = 3;
    late.startSong = 2;
    late.lengths = "0:10 0:20 0:30";
    late.dataByte = 7;
    tunes.push_back(late);
    return tunes;
}

struct Fixture {
    FakeCollection collection{tunesWithLateStart()};
    std::shared_ptr<const library::LibraryIndex> index = test::buildFakeIndex(collection);
    // A tune that isn't in the collection, as dropped from somewhere else.
    test::TempDir elsewhere{"flipsid-m3u"};
    std::filesystem::path outside = elsewhere.path() / "Own Tunes" / "Outside.sid";

    Fixture()
    {
        TuneSpec spec;
        spec.title = "Outside";
        spec.author = "Somebody";
        spec.songs = 4;
        spec.startSong = 3;
        spec.dataByte = 99;
        test::writeBytes(outside, test::makeTuneFile(spec));
    }

    PlaylistEntry entry(std::string_view hvscPath, std::uint32_t subtune) const
    {
        return playlistEntry(*index, test::tuneAt(*index, hvscPath), subtune);
    }

    PlaylistEntry outsideEntry(std::uint32_t subtune, const library::LibraryIndex* with) const
    {
        auto tune = wholeTuneFromFile(with, outside);
        REQUIRE(tune);
        tune->entry.subtune = subtune;
        return tune->entry;
    }

    // Every kind of entry a playlist has, some twice, in an order worth keeping.
    Playlist playlist() const
    {
        Playlist p;
        p.name = "Round trip: best of";
        p.entries = {
            entry("/MUSICIANS/H/Hubbard_Rob/Commando.sid", 3),
            entry("/MUSICIANS/H/Hubbard_Rob/Commando.sid", 1),
            entry("/MUSICIANS/G/Galway_Martin/Wizball.sid", 1), // its only subtune
            entry("/MUSICIANS/T/Tel_Jeroen/Late_Start.sid", 1), // not its start subtune
            entry("/MUSICIANS/T/Tel_Jeroen/Late_Start.sid", 2),
            outsideEntry(1, index.get()),
            outsideEntry(4, index.get()),
            entry("/MUSICIANS/H/Hubbard_Rob/Delta.sid", 2),
            entry("/my tunes/Filter Copy.sid", 1), // the user's own folder, a space in it
            entry("/DEMOS/0-9/2SID_Demo.sid", 1),  // "Mörk" as its author
            entry("/GAMES/A-F/Ace.sid", 1),
            entry("/MUSICIANS/H/Hubbard_Rob/Commando.sid", 3), // again
        };
        // What M3U has no line for (#322): an entry's own length, in and outside the
        // collection, and a member this version only carries.
        p.entries[0].lengthMs = 83'500;
        p.entries[5].lengthMs = 12'345;
        p.entries[3].extra = R"({"overrides":{"engine":{"filter":false}}})";
        // What it plays with here (#158).
        p.entries[3].profile = "9f1c";
        p.entries[4].chip = 8580;
        return p;
    }
};

// Out as a file's text and in again, as Export Playlist and Import Playlist do it.
struct RoundTrip {
    std::string text;
    M3uExport exported;
    M3u parsed;
    M3uImport imported;
};

RoundTrip roundTrip(const Playlist& playlist, const library::LibraryIndex* exportIndex, bool fullPaths,
                    const library::LibraryIndex* importIndex, const std::filesystem::path& folder)
{
    RoundTrip trip;
    trip.exported = tracksForM3u(playlist, exportIndex, fullPaths);
    trip.text = serializeM3u(playlist.name, trip.exported.tracks);
    trip.parsed = parseM3u(trip.text);
    trip.imported = entriesFromM3u(trip.parsed, importIndex, folder);
    return trip;
}

TEST_CASE("a playlist exported as .m3u and imported again is the same playlist")
{
    const Fixture f;
    const Playlist playlist = f.playlist();
    // Where the file is saved doesn't matter: not in the collection, not by the tunes.
    const test::TempDir saved{"flipsid-m3u-saved"};

    for (const bool fullPaths : {false, true}) {
        CAPTURE(fullPaths);
        const RoundTrip trip = roundTrip(playlist, f.index.get(), fullPaths, f.index.get(), saved.path());
        CAPTURE(trip.text);
        CHECK(trip.exported.pathless == 0);
        CHECK(trip.imported.notFound.empty());
        CHECK(trip.imported.badSubtunes.empty());
        CHECK(trip.parsed.name == playlist.name);
        // Every entry whole: the tune (MD5), its subtune, both paths, title and author,
        // and their order.
        REQUIRE(trip.imported.entries.size() == playlist.entries.size());
        for (std::size_t i = 0; i < playlist.entries.size(); ++i) {
            CAPTURE(i);
            CHECK(trip.imported.entries[i].md5.hex() == playlist.entries[i].md5.hex());
            CHECK(trip.imported.entries[i].subtune == playlist.entries[i].subtune);
            CHECK(trip.imported.entries[i].hvscPath == playlist.entries[i].hvscPath);
            CHECK(trip.imported.entries[i].file == playlist.entries[i].file);
            CHECK(trip.imported.entries[i].title == playlist.entries[i].title);
            CHECK(trip.imported.entries[i].author == playlist.entries[i].author);
        }
        CHECK(trip.imported.entries == playlist.entries);

        // And once more from what came back: the same file.
        Playlist again;
        again.name = trip.parsed.name;
        again.entries = trip.imported.entries;
        CHECK(serializeM3u(again.name, tracksForM3u(again, f.index.get(), fullPaths).tracks) == trip.text);
    }
}

TEST_CASE("an exported .m3u file names its tunes as asked")
{
    const Fixture f;
    Playlist playlist;
    playlist.name = "Three";
    playlist.entries = {f.entry("/MUSICIANS/H/Hubbard_Rob/Commando.sid", 2),
                        f.entry("/MUSICIANS/G/Galway_Martin/Wizball.sid", 1),
                        f.entry("/MUSICIANS/T/Tel_Jeroen/Late_Start.sid", 1),
                        f.outsideEntry(3, f.index.get())};
    const std::string outside = fileio::utf8FromPath(f.outside);

    SUBCASE("an entry's own length is the one written (#320)")
    {
        Playlist own = playlist;
        own.entries[0].lengthMs = 83'500;
        const M3uExport exported = tracksForM3u(own, f.index.get(), false);
        REQUIRE(exported.tracks.size() == 4);
        CHECK(exported.tracks[0].seconds == 84);
        CHECK(exported.tracks[1].seconds == 330);
    }
    SUBCASE("collection paths: as Phosphor has them, the whole path only outside it")
    {
        const M3uExport exported = tracksForM3u(playlist, f.index.get(), false);
        CHECK(serializeM3u(playlist.name, exported.tracks) ==
              "#EXTM3U\n"
              "#PLAYLIST:Three\n"
              "#EXTINF:61,Rob Hubbard - Commando\n" // 1:01.288
              "#FLIPSID:{\"md5\":\"" + playlist.entries[0].md5.hex() + "\"}\n"
              "#PHOSPHOR:song=2\n"
              "MUSICIANS/H/Hubbard_Rob/Commando.sid\n"
              "#EXTINF:330,Martin Galway - Wizball\n" // one subtune: no tag
              "#FLIPSID:{\"md5\":\"" + playlist.entries[1].md5.hex() + "\"}\n"
              "MUSICIANS/G/Galway_Martin/Wizball.sid\n"
              "#EXTINF:10,Jeroen Tel - Late Start\n" // subtune 1 is said: it starts on 2
              "#FLIPSID:{\"md5\":\"" + playlist.entries[2].md5.hex() + "\"}\n"
              "#PHOSPHOR:song=1\n"
              "MUSICIANS/T/Tel_Jeroen/Late_Start.sid\n"
              "#EXTINF:-1,Somebody - Outside\n" // no length known
              "#FLIPSID:{\"md5\":\"" + playlist.entries[3].md5.hex() + "\"}\n"
              "#PHOSPHOR:song=3\n" +
                  outside + "\n");
    }
    SUBCASE("full paths: every tune's file on this computer")
    {
        const M3uExport exported = tracksForM3u(playlist, f.index.get(), true);
        REQUIRE(exported.tracks.size() == 4);
        for (std::size_t i = 0; i < 4; ++i) {
            CHECK(exported.tracks[i].path == playlist.entries[i].file);
            CHECK(fileio::pathFromUtf8(exported.tracks[i].path).is_absolute());
        }
        CHECK(exported.tracks[0].subtune == 2);
        CHECK(exported.tracks[1].subtune == 0);
    }
}

TEST_CASE("an .m3u file's #FLIPSID lines bring back what M3U has no line for (#322)")
{
    const Fixture f;
    const test::TempDir saved{"flipsid-m3u-saved"};
    const PlaylistEntry delta = f.entry("/MUSICIANS/H/Hubbard_Rob/Delta.sid", 2);
    const std::string md5 = delta.md5.hex();

    SUBCASE("a tune that was moved is found by its MD5")
    {
        const M3uImport imported = entriesFromM3u(
            parseM3u("#FLIPSID:{\"md5\":\"" + md5 + "\",\"lengthMs\":4000}\n"
                     "#PHOSPHOR:song=2\n"
                     "Old Folder/Renamed.sid\n"),
            f.index.get(), saved.path());
        CHECK(imported.notFound.empty());
        REQUIRE(imported.entries.size() == 1);
        PlaylistEntry expected = delta;
        expected.lengthMs = 4000;
        CHECK(imported.entries[0] == expected);
    }
    SUBCASE("the path wins when it leads to a tune: another player may have edited the line")
    {
        const M3uImport imported = entriesFromM3u(
            parseM3u("#FLIPSID:{\"md5\":\"" + md5 + "\",\"lengthMs\":4000}\n"
                     "MUSICIANS/G/Galway_Martin/Wizball.sid\n"),
            f.index.get(), saved.path());
        REQUIRE(imported.entries.size() == 1);
        CHECK(imported.entries[0].hvscPath == "/MUSICIANS/G/Galway_Martin/Wizball.sid");
        CHECK(imported.entries[0].lengthMs == 4000);
    }
    SUBCASE("a line that isn't an entry is passed over, the tune still found by its path")
    {
        for (const char* line : {"#FLIPSID:not json\n", "#FLIPSID:{\"lengthMs\":4000}\n", "#FLIPSID:[1]\n"}) {
            CAPTURE(line);
            const M3uImport imported = entriesFromM3u(
                parseM3u(std::string(line) + "#PHOSPHOR:song=2\nMUSICIANS/H/Hubbard_Rob/Delta.sid\n"),
                f.index.get(), saved.path());
            REQUIRE(imported.entries.size() == 1);
            CHECK(imported.entries[0] == delta);
        }
    }
    SUBCASE("without the tune anywhere, the MD5 alone isn't an entry")
    {
        const M3uImport imported = entriesFromM3u(
            parseM3u("#FLIPSID:{\"md5\":\"" + std::string(32, 'e') + "\"}\nGone.sid\n"), f.index.get(),
            saved.path());
        CHECK(imported.entries.empty());
        CHECK(imported.notFound == std::vector<std::string>{"Gone.sid"});
    }
}

TEST_CASE("an exported .m3u file plays the same on another computer's collection")
{
    const Fixture here;
    const Fixture there; // the same tunes under another root
    REQUIRE(here.collection.root() != there.collection.root());
    Playlist playlist = here.playlist();
    // Only what both have: the tune from outside the collection stays behind.
    std::erase_if(playlist.entries, [](const PlaylistEntry& e) { return e.hvscPath.empty(); });
    const test::TempDir saved{"flipsid-m3u-saved"};

    SUBCASE("collection paths")
    {
        const RoundTrip trip =
            roundTrip(playlist, here.index.get(), false, there.index.get(), saved.path());
        CHECK(trip.imported.notFound.empty());
        REQUIRE(trip.imported.entries.size() == playlist.entries.size());
        for (std::size_t i = 0; i < playlist.entries.size(); ++i) {
            CAPTURE(i);
            const PlaylistEntry& in = trip.imported.entries[i];
            CHECK(in.md5.hex() == playlist.entries[i].md5.hex());
            CHECK(in.subtune == playlist.entries[i].subtune);
            CHECK(in.hvscPath == playlist.entries[i].hvscPath);
            CHECK(in.title == playlist.entries[i].title);
            CHECK(in.author == playlist.entries[i].author);
            // The file is the other collection's.
            CHECK(in.file == there.entry(in.hvscPath, in.subtune).file);
        }
    }
    SUBCASE("full paths that lead nowhere there: by the part from HVSC's folders on")
    {
        M3uExport exported = tracksForM3u(playlist, here.index.get(), true);
        // As Windows would have written them.
        std::vector<std::string> expected;
        std::vector<M3uTrack> tracks;
        for (std::size_t i = 0; i < playlist.entries.size(); ++i) {
            const std::string& hvscPath = playlist.entries[i].hvscPath;
            if (!hvscPath.starts_with("/MUSICIANS/") && !hvscPath.starts_with("/GAMES/") &&
                !hvscPath.starts_with("/DEMOS/")) {
                continue; // the user's own folder isn't HVSC's
            }
            M3uTrack track = exported.tracks[i];
            track.path = "D:\\Music\\C64Music" + hvscPath;
            std::ranges::replace(track.path, '/', '\\');
            tracks.push_back(track);
            expected.push_back(hvscPath + "#" + std::to_string(playlist.entries[i].subtune));
        }
        const M3uImport imported =
            entriesFromM3u(parseM3u(serializeM3u("x", tracks)), there.index.get(), saved.path());
        CHECK(imported.notFound.empty());
        std::vector<std::string> got;
        for (const PlaylistEntry& e : imported.entries) {
            got.push_back(e.hvscPath + "#" + std::to_string(e.subtune));
        }
        CHECK(got == expected);
    }
}

TEST_CASE("a playlist goes out and comes back without a collection too")
{
    const Fixture f;
    Playlist playlist;
    playlist.name = "No library";
    // Entries as made without an index: the file and what its header says.
    playlist.entries = {f.outsideEntry(2, nullptr), f.outsideEntry(1, nullptr), f.outsideEntry(4, nullptr)};
    const test::TempDir saved{"flipsid-m3u-saved"};

    for (const bool fullPaths : {false, true}) {
        CAPTURE(fullPaths);
        const RoundTrip trip = roundTrip(playlist, nullptr, fullPaths, nullptr, saved.path());
        CAPTURE(trip.text);
        CHECK(trip.exported.pathless == 0);
        CHECK(trip.imported.entries == playlist.entries);
    }

    SUBCASE("an entry that only knows its HVSC path can't be written with a full path")
    {
        PlaylistEntry hint = f.entry("/MUSICIANS/H/Hubbard_Rob/Delta.sid", 2);
        hint.file.clear();
        Playlist one;
        one.entries = {hint};
        const M3uExport full = tracksForM3u(one, nullptr, true);
        CHECK(full.tracks.empty());
        CHECK(full.pathless == 1);
        // Its path in the collection is still worth writing.
        const M3uExport relative = tracksForM3u(one, nullptr, false);
        REQUIRE(relative.tracks.size() == 1);
        CHECK(relative.tracks[0].path == "MUSICIANS/H/Hubbard_Rob/Delta.sid");
        CHECK(relative.tracks[0].subtune == 2);
    }
}

TEST_CASE("a playlist file saved by its tunes finds them from its own folder")
{
    const Fixture f;
    // No collection: the paths are relative to the file, as most players write them.
    const M3u m3u = parseM3u("Own Tunes/Outside.sid\n"
                             "#PHOSPHOR:song=4\n"
                             "./Own Tunes/../Own Tunes/Outside.sid\n"
                             "Own Tunes/Missing.sid\n");
    const M3uImport imported = entriesFromM3u(m3u, nullptr, f.elsewhere.path());
    CHECK(imported.notFound == std::vector<std::string>{"Own Tunes/Missing.sid"});
    REQUIRE(imported.entries.size() == 2);
    CHECK(imported.entries[0] == f.outsideEntry(3, nullptr)); // untagged: its start subtune
    CHECK(imported.entries[1] == f.outsideEntry(4, nullptr));
}

TEST_CASE("importing an .m3u file picks the subtune")
{
    const Fixture f;
    const M3u m3u = parseM3u("MUSICIANS/T/Tel_Jeroen/Late_Start.sid\n"        // none: the start one
                             "#PHOSPHOR:song=3\n"
                             "MUSICIANS/T/Tel_Jeroen/Late_Start.sid\n"
                             "musicians/t/tel_jeroen/late_start.SID?1\n"      // any case, a suffix
                             "#PHOSPHOR:song=9\n"
                             "MUSICIANS/T/Tel_Jeroen/Late_Start.sid\n"        // it has 3
                             "/MUSICIANS/G/Galway_Martin/Wizball.sid\n"
                             "No/Such/Tune.sid\n");
    const M3uImport imported = entriesFromM3u(m3u, f.index.get(), f.elsewhere.path());
    const std::string late = "/MUSICIANS/T/Tel_Jeroen/Late_Start.sid";
    REQUIRE(imported.entries.size() == 5);
    CHECK(imported.entries[0] == f.entry(late, 2));
    CHECK(imported.entries[1] == f.entry(late, 3));
    CHECK(imported.entries[2] == f.entry(late, 1));
    CHECK(imported.entries[3] == f.entry(late, 2));
    CHECK(imported.entries[4] == f.entry("/MUSICIANS/G/Galway_Martin/Wizball.sid", 1));
    CHECK(imported.notFound == std::vector<std::string>{"No/Such/Tune.sid"});
    REQUIRE(imported.badSubtunes.size() == 1);
    CHECK(imported.badSubtunes[0].subtune == 9);
}

TEST_CASE("a dropped copy of a collection tune is the collection's tune (#351)")
{
    const Fixture f;
    const TuneSpec& commando = f.collection.tunes()[0]; // MUSICIANS/H/Hubbard_Rob/Commando.sid
    std::vector<std::uint8_t> bytes = test::makeTuneFile(commando);
    const std::filesystem::path copy = f.elsewhere.path() / "Downloads" / "Commando copy.sid";
    test::writeBytes(copy, bytes);
    const std::string collectionFile =
        fileio::utf8FromPath(f.collection.root() / "MUSICIANS" / "H" / "Hubbard_Rob" / "Commando.sid");

    SUBCASE("found by its MD5: the collection's path, file, title and subtunes")
    {
        const auto tune = wholeTuneFromFile(f.index.get(), copy);
        REQUIRE(tune);
        CHECK(tune->entry.md5 == FakeCollection::md5Of(commando));
        CHECK(tune->entry.hvscPath == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
        CHECK(fileio::pathFromUtf8(tune->entry.file) == fileio::pathFromUtf8(collectionFile));
        CHECK(tune->entry.title == commando.title);
        CHECK(tune->songs == commando.songs);
    }
    SUBCASE("another version (one byte changed) is a tune of its own (#355)")
    {
        bytes.back() ^= 0xFF;
        test::writeBytes(copy, bytes);
        const auto tune = wholeTuneFromFile(f.index.get(), copy);
        REQUIRE(tune);
        CHECK(tune->entry.hvscPath.empty());
        CHECK(tune->entry.file == fileio::utf8FromPath(copy));
    }
    SUBCASE("with Songlengths.md5 alone: its HVSC path, and the copy is what plays")
    {
        // A tune that starts on its second subtune, so the header's start is seen.
        const TuneSpec& late = f.collection.tunes().back(); // Late_Start.sid
        REQUIRE(late.startSong == 2);
        const std::filesystem::path lateCopy = f.elsewhere.path() / "Downloads" / "Late copy.sid";
        test::writeBytes(lateCopy, test::makeTuneFile(late));
        const auto lengthsOnly =
            test::buildFakeIndex(f.collection, test::FakeLibraryOptions::songLengthsOnly());
        const auto tune = wholeTuneFromFile(lengthsOnly.get(), lateCopy);
        REQUIRE(tune);
        CHECK(tune->entry.hvscPath == "/MUSICIANS/T/Tel_Jeroen/Late_Start.sid");
        CHECK(tune->entry.file == fileio::utf8FromPath(lateCopy));
        // Songlengths.md5 has no header: the copy's own gives its names and subtunes.
        CHECK(tune->entry.title == late.title);
        CHECK(tune->entry.author == late.author);
        CHECK(tune->songs == late.songs);
        CHECK(tune->startSong == 2);
    }
    SUBCASE("without a collection: the copy, as dropped")
    {
        const auto tune = wholeTuneFromFile(nullptr, copy);
        REQUIRE(tune);
        CHECK(tune->entry.hvscPath.empty());
        CHECK(tune->entry.file == fileio::utf8FromPath(copy));
        CHECK(tune->entry.title == commando.title); // from its header
    }
    SUBCASE("a tune the collection doesn't have stays where it is")
    {
        const auto tune = wholeTuneFromFile(f.index.get(), f.outside);
        REQUIRE(tune);
        CHECK(tune->entry.hvscPath.empty());
        CHECK(tune->entry.file == fileio::utf8FromPath(f.outside));
        CHECK(tune->songs == 4);
    }
}

} // namespace
} // namespace flipsid::ui
