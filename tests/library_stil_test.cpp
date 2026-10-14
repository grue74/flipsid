// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// STIL.txt parsing (flipsid/library/stil.h) on small hand-made snippets in HVSC's format.
// library_stil_hvsc_test.cpp reads the real file.

#include "fixtures/temp_dir.h"

#include <flipsid/library/stil.h>

#include <doctest/doctest.h>

#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::library {
namespace {

// The real file has CRLF line ends.
std::string crlf(std::string_view text)
{
    std::string out;
    for (const char c : text) {
        if (c == '\n') {
            out += '\r';
        }
        out += c;
    }
    return out;
}

std::vector<std::string> fieldTexts(StilBlock block)
{
    std::vector<std::string> texts;
    for (const StilField field : block) {
        texts.emplace_back(std::string(fieldLabel(field.kind)) + ": " + std::string(field.text));
    }
    return texts;
}

// Written as STIL.faq describes it, with every field kind, covers with timestamps, a
// directory entry, section headers and the file header.
constexpr std::string_view sample = R"(##############################################################################
#
#  STIL v85 - SID Tune Information List (June 28, 2026)
#
#  If you want to contribute to the STIL, read the STIL.faq first.
#
##############################################################################


### /MUSICIANS/ ##############################################################

### /MUSICIANS/C/Crowther_Antony #############################################

/MUSICIANS/C/Crowther_Antony/
COMMENT: Antony Crowther's own comments are denoted (AC).

/MUSICIANS/C/Crowther_Antony/From_Ratt_To_You.sid
COMMENT: The tune names are listed, if they were given a name, the remaining
         tunes were just called Tune 35, Tune 27 etc., and have been left out
         of this STIL entry.
(#1)
   NAME: Jolly
(#13)
   NAME: Tocca
 AUTHOR: Antony Crowther
  TITLE: Toccata from Toccata and Fugue in D Minor (BWV 565) (0:00)
 ARTIST: Johann Sebastian Bach
  TITLE: Ghostbusters [from the movie] (1:02-1:30)
 ARTIST: Ray Parker, Jr.
COMMENT: Called 'G-Bust' in the original Crowther demo.

/MUSICIANS/C/Crowther_Antony/Single.sid
  TITLE: Airwolf Theme [from the TV series]
 ARTIST: Sylvester Levay

### END OF STIL ###
)";

TEST_CASE("STIL: entries, blocks and fields as the format describes them")
{
    const StilDatabase stil = StilDatabase::parse(crlf(sample));
    REQUIRE(stil.size() == 3);
    CHECK(stil.stats().oddities() == 0);
    CHECK(stil.stats().describeOddities().empty());
    CHECK(stil.stats().entries == 3);
    CHECK(stil.stats().directoryEntries == 1);
    CHECK(stil.stats().blocks == 5);
    CHECK(stil.stats().fields == 12);
    CHECK(stil.stats().sectionHeaders == 3);

    const auto entry = stil.find("/MUSICIANS/C/Crowther_Antony/From_Ratt_To_You.sid");
    REQUIRE(entry);
    CHECK(entry->path() == "/MUSICIANS/C/Crowther_Antony/From_Ratt_To_You.sid");
    CHECK(!entry->isDirectory());
    REQUIRE(entry->size() == 3);

    // The comment before "(#1)" is about the whole file; its lines keep their breaks.
    const auto file = entry->fileBlock();
    REQUIRE(file);
    CHECK(file->subtune() == 0);
    REQUIRE(file->size() == 1);
    CHECK((*file)[0].kind == StilFieldKind::Comment);
    CHECK((*file)[0].text ==
          "The tune names are listed, if they were given a name, the remaining\n"
          "tunes were just called Tune 35, Tune 27 etc., and have been left out\n"
          "of this STIL entry.");

    const auto first = entry->subtune(1);
    REQUIRE(first);
    CHECK(first->subtune() == 1);
    CHECK(fieldTexts(*first) == std::vector<std::string>{"NAME: Jolly"});
    CHECK(!entry->subtune(2));

    // Several covers in one subtune: the fields stay in file order, timestamps included.
    const auto covers = entry->subtune(13);
    REQUIRE(covers);
    CHECK(fieldTexts(*covers) ==
          std::vector<std::string>{
              "NAME: Tocca",
              "AUTHOR: Antony Crowther",
              "TITLE: Toccata from Toccata and Fugue in D Minor (BWV 565) (0:00)",
              "ARTIST: Johann Sebastian Bach",
              "TITLE: Ghostbusters [from the movie] (1:02-1:30)",
              "ARTIST: Ray Parker, Jr.",
              "COMMENT: Called 'G-Bust' in the original Crowther demo.",
          });
    CHECK(covers->first(StilFieldKind::Title) ==
          "Toccata from Toccata and Fugue in D Minor (BWV 565) (0:00)");
    CHECK(covers->first(StilFieldKind::Bug).empty());

    // Blocks come in file order.
    std::vector<unsigned> subtunes;
    for (const StilBlock block : *entry) {
        subtunes.push_back(block.subtune());
    }
    CHECK(subtunes == std::vector<unsigned>{0, 1, 13});

    // A single-tune file has only the file's block.
    const auto single = stil.find("/MUSICIANS/C/Crowther_Antony/Single.sid");
    REQUIRE(single);
    REQUIRE(single->size() == 1);
    CHECK(single->fileBlock()->first(StilFieldKind::Artist) == "Sylvester Levay");
    CHECK(single->subtune(0)->subtune() == 0);
}

TEST_CASE("STIL: the header and the HVSC version")
{
    const StilDatabase stil = StilDatabase::parse(sample);
    CHECK(stil.hvscVersion() == 85);
    CHECK(stil.header() ==
          "STIL v85 - SID Tune Information List (June 28, 2026)\n"
          "If you want to contribute to the STIL, read the STIL.faq first.");

    CHECK(StilDatabase::parse("/A/b.sid\nCOMMENT: x\n").hvscVersion() == 0);
    CHECK(StilDatabase::parse("/A/b.sid\nCOMMENT: x\n").header().empty());
}

TEST_CASE("STIL: lookup by path")
{
    const StilDatabase stil = StilDatabase::parse(sample);
    const std::string_view path = "/MUSICIANS/C/Crowther_Antony/Single.sid";
    CHECK(stil.find(path)->path() == path);
    // ASCII case, Windows separators and a missing leading '/' don't matter.
    CHECK(stil.find("/musicians/c/crowther_antony/SINGLE.SID")->path() == path);
    CHECK(stil.find("\\MUSICIANS\\C\\Crowther_Antony\\Single.sid")->path() == path);
    CHECK(stil.find("MUSICIANS/C/Crowther_Antony/Single.sid")->path() == path);

    CHECK(!stil.find(""));
    CHECK(!stil.find("/"));
    CHECK(!stil.find("/MUSICIANS/C/Crowther_Antony/Single.si"));
    CHECK(!stil.find("/MUSICIANS/C/Crowther_Antony/Single.sidx"));
    CHECK(!stil.find("/A/Single.sid"));
    CHECK(!stil.find("/ZZZ/after_everything.sid"));

    // The directory's entry, from a tune in it or from the directory itself.
    const auto directory = stil.findDirectory(path);
    REQUIRE(directory);
    CHECK(directory->isDirectory());
    CHECK(directory->path() == "/MUSICIANS/C/Crowther_Antony/");
    CHECK(directory->fileBlock()->first(StilFieldKind::Comment) ==
          "Antony Crowther's own comments are denoted (AC).");
    CHECK(stil.findDirectory("/MUSICIANS/C/Crowther_Antony/")->path() ==
          "/MUSICIANS/C/Crowther_Antony/");
    CHECK(stil.findDirectory("musicians\\c\\crowther_antony\\x.sid"));
    CHECK(!stil.findDirectory("/MUSICIANS/H/Hubbard_Rob/Commando.sid"));
    CHECK(!stil.findDirectory("Single.sid"));
}

TEST_CASE("STIL: entries are sorted by path, ignoring case")
{
    const StilDatabase stil = StilDatabase::parse("/b/Two.sid\nCOMMENT: 2\n\n"
                                                  "/B/one.sid\nCOMMENT: 1\n\n"
                                                  "/a/Z.sid\nCOMMENT: 0\n");
    std::vector<std::string_view> paths;
    for (const StilEntry entry : stil) {
        paths.push_back(entry.path());
    }
    CHECK(paths == std::vector<std::string_view>{"/a/Z.sid", "/B/one.sid", "/b/Two.sid"});
    CHECK(std::distance(stil.begin(), stil.end()) == 3);
    CHECK(stil[1].path() == "/B/one.sid");
}

TEST_CASE("STIL: search text is every field of the entry")
{
    const StilDatabase stil = StilDatabase::parse(sample);
    const auto entry = stil.find("/MUSICIANS/C/Crowther_Antony/From_Ratt_To_You.sid");
    REQUIRE(entry);
    const std::string_view text = entry->searchText();
    CHECK(text.starts_with("The tune names are listed"));
    CHECK(text.find("\nJolly\nTocca\nAntony Crowther\nToccata from") != std::string_view::npos);
    CHECK(text.ends_with("\nCalled 'G-Bust' in the original Crowther demo."));
    // No labels or paths.
    CHECK(text.find("NAME") == std::string_view::npos);
    CHECK(text.find("From_Ratt") == std::string_view::npos);

    CHECK(stil.find("/MUSICIANS/C/Crowther_Antony/Single.sid")->searchText() ==
          "Airwolf Theme [from the TV series]\nSylvester Levay");
}

TEST_CASE("STIL: text is converted to UTF-8")
{
    // STIL is Latin-1 ("f\xFCr"). HVSC #85 has a few bytes in 0x80-0x9F that only make
    // sense as Windows-1252 ("Hru\x9Ake"); 0x81 is undefined there. A line that is valid
    // UTF-8 already is kept.
    const std::string text = "/A/Latin.sid\n"
                             "  TITLE: Ein Fall f\xFCr Zwei\n"
                             " ARTIST: Hru\x9Ake \x81 \xA3" "600\n"
                             "COMMENT: Caf\xC3\xA9 \xE2\x82\xAC\n"
                             "         S\xF8ren\tand\x01" "control\n";
    const StilDatabase stil = StilDatabase::parse(text);
    const auto entry = stil.find("/A/Latin.sid");
    REQUIRE(entry);
    const StilBlock block = *entry->fileBlock();
    CHECK(block.first(StilFieldKind::Title) == "Ein Fall f\xC3\xBCr Zwei");
    CHECK(block.first(StilFieldKind::Artist) == "Hru\xC5\xA1ke \xEF\xBF\xBD \xC2\xA3" "600");
    CHECK(block.first(StilFieldKind::Comment) ==
          "Caf\xC3\xA9 \xE2\x82\xAC\nS\xC3\xB8ren and control");
    CHECK(stil.stats().c1Bytes == 2);
    CHECK(stil.stats().utf8Lines == 1);
    CHECK(stil.stats().controlChars == 2);
}

TEST_CASE("STIL: line ends and a byte order mark")
{
    const std::string lf = "\xEF\xBB\xBF/A/x.sid\nCOMMENT: one\n         two\n";
    const std::string mixed = "/A/x.sid\r\nCOMMENT: one\r         two";
    for (const std::string& text : {lf, mixed, crlf(lf)}) {
        const StilDatabase stil = StilDatabase::parse(text);
        CAPTURE(text);
        REQUIRE(stil.size() == 1);
        CHECK(stil[0].path() == "/A/x.sid");
        CHECK(stil[0].fileBlock()->first(StilFieldKind::Comment) == "one\ntwo");
        CHECK(stil.stats().oddities() == 0);
    }
}

TEST_CASE("STIL: empty input")
{
    const StilDatabase none;
    CHECK(none.empty());
    CHECK(!none.find("/A/x.sid"));
    CHECK(none.begin() == none.end());
    CHECK(none.hvscVersion() == 0);

    const StilDatabase parsed = StilDatabase::parse("");
    CHECK(parsed.empty());
    CHECK(parsed.stats().lines == 0);
    CHECK(!parsed.find("/A/x.sid"));
}

TEST_CASE("STIL: oddities are tolerated and counted")
{
    SUBCASE("labels out of line, unknown labels and stray lines are kept")
    {
        const StilDatabase stil = StilDatabase::parse("/A/x.sid\n"
                                                      "TITLE: Not right-aligned\n"
                                                      "   DATE: 1987\n"
                                                      "COMMENT: Line one\n"
                                                      "    four spaces\n"
                                                      "column zero\n"
                                                      "              deeper\n");
        const auto block = stil.find("/A/x.sid")->fileBlock();
        REQUIRE(block);
        CHECK(fieldTexts(*block) == std::vector<std::string>{
                                        "TITLE: Not right-aligned",
                                        "COMMENT: DATE: 1987",
                                        "COMMENT: Line one\nfour spaces\ncolumn zero\n     deeper",
                                    });
        CHECK(stil.stats().misalignedLabels == 1);
        CHECK(stil.stats().unknownLabels == 1);
        CHECK(stil.stats().misindentedLines == 1);
        CHECK(stil.stats().strayLines == 1);
        CHECK(stil.stats().oddities() == 4);
        CHECK(stil.stats().describeOddities() ==
              "misalignedLabels=1 unknownLabels=1 misindentedLines=1 strayLines=1");
    }

    SUBCASE("a blank line inside an entry")
    {
        const StilDatabase stil = StilDatabase::parse("/A/x.sid\n"
                                                      "COMMENT: Paragraph one.\n"
                                                      "\n"
                                                      "         Paragraph two.\n"
                                                      "\n"
                                                      "(#2)\n"
                                                      "   NAME: Two\n"
                                                      "\n"
                                                      "/A/y.sid\n"
                                                      "   NAME: Y\n");
        const auto entry = stil.find("/A/x.sid");
        REQUIRE(entry);
        CHECK(entry->fileBlock()->first(StilFieldKind::Comment) ==
              "Paragraph one.\n\nParagraph two.");
        CHECK(entry->subtune(2)->first(StilFieldKind::Name) == "Two");
        CHECK(stil.find("/A/y.sid"));
        // The blank lines before "/A/y.sid" end an entry, as they should.
        CHECK(stil.stats().blankLinesInEntries == 2);
    }

    SUBCASE("subtune markers out of order, empty or bad")
    {
        const StilDatabase stil = StilDatabase::parse("/A/x.sid\n"
                                                      "(#3)\n"
                                                      "   NAME: Three\n"
                                                      "(#2)\n"
                                                      "   NAME: Two\n"
                                                      "(#4)\n"
                                                      "(#0)\n"
                                                      "   NAME: Zero\n"
                                                      "COMMENT: dropped with it\n"
                                                      "(#257)\n"
                                                      "   NAME: Too many\n"
                                                      "(#x)\n"
                                                      "(#5)\n"
                                                      "   NAME: Five\n"
                                                      "(#6) \n"
                                                      "         right after a marker\n");
        const auto entry = stil.find("/A/x.sid");
        REQUIRE(entry);
        std::vector<unsigned> subtunes;
        for (const StilBlock block : *entry) {
            subtunes.push_back(block.subtune());
        }
        CHECK(subtunes == std::vector<unsigned>{3, 2, 5, 6});
        CHECK(!entry->fileBlock());
        CHECK(entry->subtune(6)->first(StilFieldKind::Comment) == "right after a marker");
        CHECK(stil.stats().unsortedSubtunes == 1);
        CHECK(stil.stats().emptyBlocks == 1);
        CHECK(stil.stats().badSubtuneMarkers == 3);
        CHECK(stil.stats().skippedLines == 3);
        CHECK(stil.stats().strayLines == 1);
    }

    SUBCASE("lines outside entries, empty entries and fields, duplicates")
    {
        const StilDatabase stil = StilDatabase::parse("Some text before any entry\n"
                                                      "COMMENT: also outside\n"
                                                      "/A/empty.sid\n"
                                                      "\n"
                                                      "/A/x.sid\n"
                                                      "COMMENT:\n"
                                                      "\n"
                                                      "### /A/ ###\n"
                                                      "   NAME: after a section header\n"
                                                      "/a/X.sid\n"
                                                      "   NAME: the second x\n");
        CHECK(stil.size() == 1);
        CHECK(!stil.find("/A/empty.sid"));
        const auto entry = stil.find("/A/x.sid");
        REQUIRE(entry);
        // The first of two entries for one path wins.
        CHECK(entry->path() == "/A/x.sid");
        CHECK(fieldTexts(*entry->fileBlock()) == std::vector<std::string>{"COMMENT: "});
        CHECK(stil.stats().orphanLines == 3);
        CHECK(stil.stats().emptyEntries == 1);
        CHECK(stil.stats().emptyFields == 1);
        CHECK(stil.stats().duplicatePaths == 1);
        CHECK(stil.stats().entries == 1);
        CHECK(stil.stats().fields == 1);
    }

    SUBCASE("long lines")
    {
        const std::string longComment = "COMMENT: " + std::string(82, 'x');
        const StilDatabase stil = StilDatabase::parse("/A/x.sid\n" + longComment + "\n");
        CHECK(stil.stats().longLines == 1);
        CHECK(stil.find("/A/x.sid")->fileBlock()->first(StilFieldKind::Comment).size() == 82);
    }
}

TEST_CASE("STIL: load from a file")
{
    const test::TempDir dir;
    const std::filesystem::path file = dir / "STIL.txt";
    {
        std::ofstream out(file, std::ios::binary);
        out << crlf(sample);
    }
    std::string error;
    const std::optional<StilDatabase> stil = StilDatabase::load(file, error);
    REQUIRE(stil);
    CHECK(error.empty());
    CHECK(stil->size() == 3);
    CHECK(stil->hvscVersion() == 85);
    CHECK(stil->memoryBytes() > 0);

    CHECK(!StilDatabase::load(dir / "missing.txt", error));
    CHECK(!error.empty());
    error.clear();
    CHECK(!StilDatabase::load(dir.path(), error));
    CHECK(error == "it's a folder, not a file");
}

TEST_CASE("STIL: reflowing wrapped text")
{
    // Wrapped at about 75 columns: joined.
    CHECK(reflowStilText("The tune names are listed, if they were given a name, the remaining\n"
                         "tunes were just called Tune 35, Tune 27 etc., and have been left out\n"
                         "of this STIL entry.") ==
          "The tune names are listed, if they were given a name, the remaining tunes were "
          "just called Tune 35, Tune 27 etc., and have been left out of this STIL entry.");

    // "Remix" would have fitted after "boys.", so that break was meant.
    CHECK(reflowStilText("\"We were all in the office at the time, working on the game with the\n"
                         "boys.\" (MG)\n"
                         "Remix of /MUSICIANS/G/Galway_Martin/Wizball.sid") ==
          "\"We were all in the office at the time, working on the game with the boys.\" (MG)\n"
          "Remix of /MUSICIANS/G/Galway_Martin/Wizball.sid");

    // A break before a word that starts in lower case continues the sentence, even when
    // the word would have fitted.
    CHECK(reflowStilText("A sample from \"Try Again\" by Aaliyah, performed\n"
                         "by Timbaland, which was a hit in 2000 on both sides of the sea.") ==
          "A sample from \"Try Again\" by Aaliyah, performed by Timbaland, which was a hit in "
          "2000 on both sides of the sea.");

    // Short lines are verse, indented lines a list; blank lines stay.
    CHECK(reflowStilText("It's plain to see\nYou Comm-o-dored me") ==
          "It's plain to see\nYou Comm-o-dored me");
    CHECK(reflowStilText("Instruments:\n  Moon harps\n  Jews harp") ==
          "Instruments:\n  Moon harps\n  Jews harp");
    CHECK(reflowStilText("One.\n\nTwo.") == "One.\n\nTwo.");

    // Widths count characters, not UTF-8 bytes: the second line is 60 characters (66
    // bytes), so "Tal" would have fitted within the widest line's 64.
    CHECK(reflowStilText(std::string(64, 'y') + "\n" + std::string(56, 'x') +
                         " \xC3\xA4\xC3\xB6\xC3\xBC\nTal") ==
          std::string(64, 'y') + " " + std::string(56, 'x') + " \xC3\xA4\xC3\xB6\xC3\xBC\nTal");

    CHECK(reflowStilText("").empty());
    CHECK(reflowStilText("One line.") == "One line.");
}

TEST_CASE("STIL: a TITLE's time says when the covered tune plays")
{
    const auto open = stilTitleTime("Traz (3:27)");
    REQUIRE(open);
    CHECK(open->title == "Traz");
    CHECK(open->startMs == 207'000);
    CHECK_FALSE(open->endMs);

    const auto stretch = stilTitleTime("Kaljinka (0:15-1:01) ");
    REQUIRE(stretch);
    CHECK(stretch->title == "Kaljinka");
    CHECK(stretch->startMs == 15'000);
    CHECK(stretch->endMs == std::optional<std::uint32_t>(61'000));

    const auto hours = stilTitleTime("Ingame [from Bubble Bobble] (1:02:03)");
    REQUIRE(hours);
    CHECK(hours->title == "Ingame [from Bubble Bobble]");
    CHECK(hours->startMs == 3'723'000);

    // Not times: other parentheses, and a TITLE without any.
    CHECK_FALSE(stilTitleTime("Commando"));
    CHECK_FALSE(stilTitleTime("Theme (Remix)"));
    CHECK_FALSE(stilTitleTime("Theme (1:5)"));
    CHECK_FALSE(stilTitleTime("Theme (1:75)"));
    CHECK_FALSE(stilTitleTime("Theme (:05)"));
    CHECK_FALSE(stilTitleTime("Theme (1:05-)"));
}

} // namespace

} // namespace flipsid::library
