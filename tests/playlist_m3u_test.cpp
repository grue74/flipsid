// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/playlist: reading .m3u playlists (m3u.h, #155).

#include <flipsid/playlist/m3u.h>

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

namespace flipsid {
namespace {

using Entries = std::vector<M3uEntry>;

TEST_CASE("parseM3u reads a Phosphor playlist")
{
    const M3u m3u = parseM3u("#EXTM3U\n"
                             "MUSICIANS/H/Hubbard_Rob/Commando.sid\n"
                             "#PHOSPHOR:song=12\n"
                             "MUSICIANS/H/Hubbard_Rob/Delta.sid\n"
                             "MUSICIANS/G/Galway_Martin/Wizball.sid\n");
    CHECK(m3u.name.empty());
    // The tag is for the path after it, and only that one.
    CHECK(m3u.entries == Entries{{"MUSICIANS/H/Hubbard_Rob/Commando.sid", 0},
                                 {"MUSICIANS/H/Hubbard_Rob/Delta.sid", 12},
                                 {"MUSICIANS/G/Galway_Martin/Wizball.sid", 0}});
}

TEST_CASE("parseM3u takes the lines as editors and players leave them")
{
    SUBCASE("CRLF, a byte order mark, blank lines and spaces around")
    {
        const M3u m3u = parseM3u("\xEF\xBB\xBF#EXTM3U\r\n\r\n  A/One.sid  \r\n\tB/Two.sid\r\n");
        CHECK(m3u.entries == Entries{{"A/One.sid", 0}, {"B/Two.sid", 0}});
    }
    SUBCASE("no line end after the last path, and no #EXTM3U")
    {
        CHECK(parseM3u("A/One.sid").entries == Entries{{"A/One.sid", 0}});
    }
    SUBCASE("#EXTINF and comments nobody knows are passed over")
    {
        const M3u m3u = parseM3u("#EXTM3U\n#EXTINF:183,Rob Hubbard - Commando\nCommando.sid\n"
                                 "#EXTVLCOPT:start-time=3\n# a note\nDelta.sid\n");
        CHECK(m3u.entries == Entries{{"Commando.sid", 0}, {"Delta.sid", 0}});
    }
    SUBCASE("nothing at all")
    {
        CHECK(parseM3u("").entries.empty());
        CHECK(parseM3u("#EXTM3U\n\n").entries.empty());
    }
    SUBCASE("names with spaces and UTF-8 stay as they are")
    {
        CHECK(parseM3u("My Tunes/Sm\xC3\xB6rg\xC3\xA5s bord.sid\n").entries ==
              Entries{{"My Tunes/Sm\xC3\xB6rg\xC3\xA5s bord.sid", 0}});
    }
}

TEST_CASE("parseM3u reads the playlist's name from #PLAYLIST")
{
    CHECK(parseM3u("#EXTM3U\n#PLAYLIST: Top 100 \nA.sid\n").name == "Top 100");
    CHECK(parseM3u("#extm3u\n#playlist:lower\n").name == "lower");
}

TEST_CASE("parseM3u reads the #PHOSPHOR tag forgivingly")
{
    CHECK(parseM3u("#phosphor: song = 3\nA.sid\n").entries == Entries{{"A.sid", 0}}); // not a number
    CHECK(parseM3u("#phosphor:song=3\nA.sid\n").entries == Entries{{"A.sid", 3}});
    CHECK(parseM3u("#PHOSPHOR:loop=1, song=7\nA.sid\n").entries == Entries{{"A.sid", 7}});
    CHECK(parseM3u("#PHOSPHOR:song=x\nA.sid\n").entries == Entries{{"A.sid", 0}});
    CHECK(parseM3u("#PHOSPHOR:song=99999\nA.sid\n").entries == Entries{{"A.sid", 0}});
    // A comment between the tag and its path doesn't lose it.
    CHECK(parseM3u("#PHOSPHOR:song=2\n#EXTINF:1,x\nA.sid\nB.sid\n").entries ==
          Entries{{"A.sid", 2}, {"B.sid", 0}});
}

TEST_CASE("parseM3u keeps a #FLIPSID line for the next path (#322)")
{
    const M3u m3u = parseM3u("#EXTM3U\n"
                             "#EXTINF:5,x\n"
                             "#FLIPSID: {\"md5\":\"ab\",\"lengthMs\":5000} \n"
                             "#PHOSPHOR:song=2\n"
                             "A.sid\n"
                             "B.sid\n"
                             "#flipsid:{}\n"
                             "C.sid\n");
    CHECK(m3u.entries == Entries{{"A.sid", 2, "{\"md5\":\"ab\",\"lengthMs\":5000}"},
                                 {"B.sid", 0, ""},
                                 {"C.sid", 0, "{}"}});

    // Written before #PHOSPHOR, which stays right before the path.
    const std::vector<M3uTrack> tracks = {{"A.sid", 2, "T", 5, "{\"md5\":\"ab\"}"}};
    CHECK(serializeM3u("", tracks) ==
          "#EXTM3U\n#EXTINF:5,T\n#FLIPSID:{\"md5\":\"ab\"}\n#PHOSPHOR:song=2\nA.sid\n");
    CHECK(parseM3u(serializeM3u("", tracks)).entries == Entries{{"A.sid", 2, "{\"md5\":\"ab\"}"}});
}

TEST_CASE("parseM3u reads a subtune written after the tune's extension")
{
    CHECK(parseM3u("M/Delta.sid?12\n").entries == Entries{{"M/Delta.sid", 12}});
    CHECK(parseM3u("M/Delta.sid?#12\n").entries == Entries{{"M/Delta.sid", 12}});
    CHECK(parseM3u("M/Delta.sid#12\n").entries == Entries{{"M/Delta.sid", 12}});
    CHECK(parseM3u("M/Delta.SID?subtune=3\n").entries == Entries{{"M/Delta.SID", 3}});
    CHECK(parseM3u("M/Delta.sid?song=3\n").entries == Entries{{"M/Delta.sid", 3}});
    CHECK(parseM3u("Tune.mus?2\n").entries == Entries{{"Tune.mus", 2}});
    // Its own subtune wins over a tag before it.
    CHECK(parseM3u("#PHOSPHOR:song=2\nA.sid?5\n").entries == Entries{{"A.sid", 5}});

    SUBCASE("what isn't a subtune stays in the path")
    {
        CHECK(parseM3u("M/What?.sid\n").entries == Entries{{"M/What?.sid", 0}});
        CHECK(parseM3u("M/Tune.sid?x\n").entries == Entries{{"M/Tune.sid?x", 0}});
        CHECK(parseM3u("M/Tune #3.sid\n").entries == Entries{{"M/Tune #3.sid", 0}});
        CHECK(parseM3u("M/a.sid#1/Tune.sid\n").entries == Entries{{"M/a.sid#1/Tune.sid", 0}});
        // "Tune.3.sid" (#208) is the importer's to read.
        CHECK(parseM3u("M/Tune.3.sid\n").entries == Entries{{"M/Tune.3.sid", 0}});
    }
}

TEST_CASE("parseM3u reads file URLs and Windows paths")
{
    CHECK(parseM3u("file:///home/me/C64Music/My%20Tunes/A%23.sid\n").entries ==
          Entries{{"/home/me/C64Music/My Tunes/A#.sid", 0}});
    CHECK(parseM3u("file://localhost/home/me/A.sid\n").entries == Entries{{"/home/me/A.sid", 0}});
    CHECK(parseM3u("file:///C:/Music/A.sid?2\n").entries == Entries{{"C:/Music/A.sid", 2}});
    CHECK(parseM3u("C:\\C64Music\\MUSICIANS\\H\\Hubbard_Rob\\Delta.sid\n").entries ==
          Entries{{"C:/C64Music/MUSICIANS/H/Hubbard_Rob/Delta.sid", 0}});
    // Only URLs are decoded: a '%' in a plain path is the file's.
    CHECK(parseM3u("M/100%20.sid\n").entries == Entries{{"M/100%20.sid", 0}});
    // A '%' that isn't an escape stays.
    CHECK(parseM3u("file:///a/100%.sid\n").entries == Entries{{"/a/100%.sid", 0}});
}

TEST_CASE("serializeM3u writes what parseM3u and other players read")
{
    const std::vector<M3uTrack> tracks = {
        {"MUSICIANS/H/Hubbard_Rob/Commando.sid", 0, "Rob Hubbard - Commando", 183},
        {"MUSICIANS/H/Hubbard_Rob/Delta.sid", 12, "Rob Hubbard - Delta", std::nullopt},
        {"/home/me/My Tunes/A.sid", 2, "", std::nullopt},
        {"B.sid", 0, "", 0},
    };
    const std::string text = serializeM3u(" Top 100 ", tracks);
    // The subtune right before its path, after #EXTINF: Phosphor's place for it.
    CHECK(text == "#EXTM3U\n"
                  "#PLAYLIST:Top 100\n"
                  "#EXTINF:183,Rob Hubbard - Commando\n"
                  "MUSICIANS/H/Hubbard_Rob/Commando.sid\n"
                  "#EXTINF:-1,Rob Hubbard - Delta\n"
                  "#PHOSPHOR:song=12\n"
                  "MUSICIANS/H/Hubbard_Rob/Delta.sid\n"
                  "#PHOSPHOR:song=2\n"
                  "/home/me/My Tunes/A.sid\n"
                  "#EXTINF:0,\n"
                  "B.sid\n");

    const M3u back = parseM3u(text);
    CHECK(back.name == "Top 100");
    CHECK(back.entries == Entries{{"MUSICIANS/H/Hubbard_Rob/Commando.sid", 0},
                                 {"MUSICIANS/H/Hubbard_Rob/Delta.sid", 12},
                                 {"/home/me/My Tunes/A.sid", 2},
                                 {"B.sid", 0}});

    SUBCASE("nothing to write is still a playlist")
    {
        CHECK(serializeM3u("", {}) == "#EXTM3U\n");
    }
    SUBCASE("a line end in a name or a title doesn't make a line")
    {
        const std::vector<M3uTrack> odd = {{"A.sid", 0, "Two\nlines", std::nullopt}};
        CHECK(serializeM3u("A\r\nname", odd) == "#EXTM3U\n#PLAYLIST:A  name\n#EXTINF:-1,Two lines\nA.sid\n");
    }
}

TEST_CASE("playlistFileName makes a file's name of a playlist's")
{
    CHECK(playlistFileName("HVSC Favorite Top 100") == "HVSC Favorite Top 100");
    CHECK(playlistFileName("AC/DC: best?") == "AC_DC_ best_");
    CHECK(playlistFileName(" .hidden. ") == "hidden");
    CHECK(playlistFileName("a\\b\"c<d>e|f*g\th") == "a_b_c_d_e_f_g_h");
    CHECK(playlistFileName("Sm\xC3\xB6rg\xC3\xA5s") == "Sm\xC3\xB6rg\xC3\xA5s");
    CHECK(playlistFileName("") == "playlist");
    CHECK(playlistFileName("...") == "playlist");
    // Windows' device names, a length that fits every file system, bytes that aren't UTF-8.
    CHECK(playlistFileName("con") == "con_");
    CHECK(playlistFileName("COM3.mix") == "COM3_.mix");
    CHECK(playlistFileName("Console") == "Console");
    CHECK(playlistFileName(std::string(150, 'a')).size() == maxPlaylistFileNameBytes);
    const std::string umlauts = playlistFileName(std::string(99, 'a') + "\xC3\xB6\xC3\xB6");
    CHECK(umlauts == std::string(99, 'a')); // not half an "ö"
    CHECK(playlistFileName("Caf\xE9") == "Caf_");
}

TEST_CASE("playlistNameFromFile makes a name of a file's name")
{
    CHECK(playlistNameFromFile("/lists/HVSC_Favorite_Top_100.m3u") == "HVSC Favorite Top 100");
    CHECK(playlistNameFromFile("Zyron___Coloured_Fields__The__1995_.m3u") ==
          "Zyron Coloured Fields The 1995");
    CHECK(playlistNameFromFile("C:\\lists\\My Best_Of.m3u8") == "My Best_Of"); // its own spaces
    CHECK(playlistNameFromFile("noextension") == "noextension");
    CHECK(playlistNameFromFile(".m3u") == ".m3u");
    CHECK(playlistNameFromFile("___.m3u").empty());
    CHECK(playlistNameFromFile("").empty());
}

} // namespace
} // namespace flipsid
