// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// BUGlist.txt parsing (flipsid/library/buglist.h) on a hand-made snippet in HVSC's format.
// library_stil_hvsc_test.cpp reads the real file.

#include <flipsid/library/buglist.h>

#include <doctest/doctest.h>

#include <string>
#include <string_view>

namespace flipsid::library {
namespace {

// As HVSC #85's list looks, plus the per-subtune form STIL uses, which the list may use.
constexpr std::string_view sample = R"(#######################################################################
#   The High Voltage SID Collection (HVSC) Bugged Tunes List          #
#   Last Updated: April 18, 2026                                      #
#######################################################################

##############################
# Bugged tunes as of HVSC 85 #
##############################

/DEMOS/A-F/Digital_II.sid
    BUG: Original has part of the samples overwritten by a ML monitor, hence
         playing "garbage" at some point (0:32-0:33 and 1:02-1:03).
(iAN CooG)

/MUSICIANS/C/Cane/Brainball.sid
    BUG: Wrong notes from 2:00. No known clean version found yet.

/MUSICIANS/S/Svensson_Roger/Walliball.sid
    BUG: Subtune #5 falls out of sync upon looping
(Wilfred)

/MUSICIANS/X/Example/Two.sid
    BUG: Subtune #3 and #4 stop early.
    BUG: Subtune #2, the title tune, has a wrong note.

/MUSICIANS/X/Example/Multi.sid
    BUG: Every subtune is slightly out of tune.
(Someone)
(#2)
    BUG: Falls out of sync upon looping.
(Wilfred)
    BUG: Also a wrong note at 0:12.
(#4)
    BUG: Stops at 1:57.
)";

TEST_CASE("BUGlist: reports with their credits")
{
    const BugList bugs = BugList::parse(sample);
    CHECK(bugs.size() == 5);
    CHECK(bugs.hvscVersion() == 85);
    CHECK(bugs.stats().oddities() == 0);
    CHECK(bugs.entries().header().starts_with("The High Voltage SID Collection (HVSC)"));

    const auto digital = bugs.reports("/DEMOS/A-F/Digital_II.sid");
    REQUIRE(digital.size() == 1);
    CHECK(digital[0].subtune == 0);
    CHECK(digital[0].text ==
          "Original has part of the samples overwritten by a ML monitor, hence\n"
          "playing \"garbage\" at some point (0:32-0:33 and 1:02-1:03).");
    CHECK(digital[0].credit == "iAN CooG");

    const auto brainball = bugs.reports("/MUSICIANS/C/Cane/Brainball.sid");
    REQUIRE(brainball.size() == 1);
    CHECK(brainball[0].credit.empty());

    // The entry itself has the credit lines as fields.
    const auto entry = bugs.find("/demos/a-f/digital_ii.sid");
    REQUIRE(entry);
    CHECK(entry->fileBlock()->first(StilFieldKind::Bug).starts_with("Original has"));
    CHECK(entry->fileBlock()->first(StilFieldKind::Credit) == "iAN CooG");
    CHECK(entry->searchText().ends_with("\niAN CooG"));

    CHECK(bugs.reports("/MUSICIANS/C/Cane/Other.sid").empty());
    CHECK(!bugs.listed("/MUSICIANS/C/Cane/Other.sid"));
    CHECK(bugs.listed("/MUSICIANS/C/Cane/Brainball.sid"));
    CHECK(bugs.listed("/MUSICIANS/C/Cane/Brainball.sid", 3));
}

TEST_CASE("BUGlist: bugs of one subtune")
{
    const BugList bugs = BugList::parse(sample);
    const std::string_view path = "/MUSICIANS/X/Example/Multi.sid";

    const auto all = bugs.reports(path);
    REQUIRE(all.size() == 4);
    CHECK(all[0].subtune == 0);
    CHECK(all[0].credit == "Someone");
    CHECK(all[1].subtune == 2);
    CHECK(all[1].credit == "Wilfred");
    // A credit belongs to the bug above it only.
    CHECK(all[2].subtune == 2);
    CHECK(all[2].text == "Also a wrong note at 0:12.");
    CHECK(all[2].credit.empty());
    CHECK(all[3].subtune == 4);

    // A subtune gets the file's bugs and its own.
    const auto second = bugs.reports(path, 2);
    REQUIRE(second.size() == 3);
    CHECK(second[0].text == "Every subtune is slightly out of tune.");
    CHECK(second[1].text == "Falls out of sync upon looping.");
    const auto third = bugs.reports(path, 3);
    REQUIRE(third.size() == 1);
    CHECK(third[0].subtune == 0);
    CHECK(bugs.reports(path, 4).size() == 2);
}

TEST_CASE("BUGlist: a subtune named at the start of the text")
{
    const BugList bugs = BugList::parse(sample);
    const std::string_view walliball = "/MUSICIANS/S/Svensson_Roger/Walliball.sid";
    const auto all = bugs.reports(walliball);
    REQUIRE(all.size() == 1);
    CHECK(all[0].subtune == 5);
    CHECK(all[0].credit == "Wilfred");
    CHECK(bugs.listed(walliball, 5));
    CHECK(!bugs.listed(walliball, 1));
    CHECK(bugs.reports(walliball, 1).empty());

    // Not a single subtune, or not "#n " right after: about the file.
    const std::string_view two = "/MUSICIANS/X/Example/Two.sid";
    const auto reports = bugs.reports(two, 7);
    REQUIRE(reports.size() == 2);
    CHECK(reports[0].subtune == 0);
    CHECK(reports[1].subtune == 0);
}

TEST_CASE("BUGlist: empty")
{
    const BugList none;
    CHECK(none.empty());
    CHECK(none.reports("/A/x.sid").empty());
    CHECK(BugList::parse("").empty());

    std::string error;
    CHECK(!BugList::load("/nonexistent/flipsid/BUGlist.txt", error));
    CHECK(!error.empty());
}

} // namespace
} // namespace flipsid::library
