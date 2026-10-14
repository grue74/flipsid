// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Reads the real DOCUMENTS/STIL.txt and BUGlist.txt of a local HVSC copy, spot-checks
// known entries and reports the load time, memory and any oddities. Optional (CLAUDE.md):
// without HVSC, or with a setup that lacks the file, it skips itself (fixtures/skip.h).

#include "fixtures/hvsc_fixture.h"
#include "fixtures/skip.h"

#include <flipsid/library/buglist.h>
#include <flipsid/library/stil.h>

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace flipsid::library {
namespace {

namespace fs = std::filesystem;

// The file under DOCUMENTS/, or an empty path when there's none (skipped).
fs::path findDocument(const char* name)
{
    std::string whyNot;
    const fs::path hvsc = test::findHvsc(whyNot);
    if (hvsc.empty()) {
        MESSAGE("HVSC not found (" << whyNot << "), skipping");
        test::markSkipped();
        return {};
    }
    const fs::path file = hvsc / "DOCUMENTS" / name;
    std::error_code error;
    if (!fs::is_regular_file(file, error)) {
        // Songlengths.md5 alone is a supported setup.
        MESSAGE("HVSC at " << hvsc.string() << " has no DOCUMENTS/" << name << ", skipping");
        test::markSkipped();
        return {};
    }
    return file;
}

double millisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
        .count();
}

TEST_CASE("HVSC STIL.txt loads and has the known entries" * doctest::test_suite("hvsc"))
{
    const fs::path file = findDocument("STIL.txt");
    if (file.empty()) {
        return;
    }

    // Off the calling thread, as the app does it.
    const auto start = std::chrono::steady_clock::now();
    auto pending = std::async(std::launch::async, [file] {
        std::string error;
        std::optional<StilDatabase> stil = StilDatabase::load(file, error);
        return std::make_pair(std::move(stil), error);
    });
    auto [loaded, loadError] = pending.get();
    const double loadMs = millisecondsSince(start);
    REQUIRE_MESSAGE(loaded, loadError);
    const StilDatabase& stil = *loaded;

    const StilStats& stats = stil.stats();
    std::error_code sizeError;
    MESSAGE("STIL v" << stil.hvscVersion() << ": " << fs::file_size(file, sizeError) / 1024
                     << " KB, " << stats.lines << " lines, " << stats.entries << " entries ("
                     << stats.directoryEntries << " directories), " << stats.blocks
                     << " blocks, " << stats.fields << " fields; loaded in " << loadMs
                     << " ms; " << stil.memoryBytes() / 1024 << " KB in memory");
    MESSAGE("oddities: " << (stats.oddities() == 0 ? std::string("none")
                                                   : stats.describeOddities()));

    // HVSC #85 has 18,650 entries; later releases only add.
    CHECK(stats.entries > 18000);
    CHECK(stats.directoryEntries > 200);
    CHECK(stil.hvscVersion() >= 85);
    CHECK(stil.header().starts_with("STIL v"));
    // The format is kept strictly; only a few bytes aren't plain Latin-1 (DESIGN NOTES in
    // the task report). Allow some drift in later releases.
    CHECK(stats.oddities() - stats.c1Bytes < 20);
    CHECK(stats.c1Bytes < 20);

    {
        INFO("Galway's Wizball: comments on some subtunes only");
        const auto wizball = stil.find("/MUSICIANS/G/Galway_Martin/Wizball.sid");
        REQUIRE(wizball);
        CHECK(!wizball->fileBlock());
        CHECK(!wizball->subtune(1));
        const auto title = wizball->subtune(4);
        REQUIRE(title);
        const std::string_view comment = title->first(StilFieldKind::Comment);
        CHECK(comment.starts_with("\"I was working at the Sensible Software office"));
        CHECK(comment.find("\n") != std::string_view::npos);
        // Two quotes in one comment: the break between them stays, the wraps go.
        const std::string reflowed = reflowStilText(comment);
        CHECK(reflowed.find("basking in that Sensi VIBE.\" (MG)\n\"I really worked") !=
              std::string::npos);
        CHECK(reflowed.find("office at the time of the major music creation") !=
              std::string::npos);

        const auto galway = stil.findDirectory(wizball->path());
        REQUIRE(galway);
        CHECK(galway->path() == "/MUSICIANS/G/Galway_Martin/");
        CHECK(galway->fileBlock()->first(StilFieldKind::Comment)
                  .starts_with("Martin Galway's own comments are denoted (MG)."));
    }

    {
        INFO("Hubbard's Commando: a file comment and seven covers in one subtune");
        const auto commando = stil.find("/MUSICIANS/H/Hubbard_Rob/Commando.sid");
        REQUIRE(commando);
        const auto whole = commando->fileBlock();
        REQUIRE(whole);
        CHECK(whole->first(StilFieldKind::Comment)
                  .starts_with("\"There is an interesting story behind Commando."));
        const auto first = commando->subtune(1);
        REQUIRE(first);
        CHECK(first->size() == 14);
        CHECK(first->first(StilFieldKind::Title) ==
              "BGM1 [from the arcade game Commando] (0:00)");
        CHECK(first->first(StilFieldKind::Artist) == "Tamayo Kawamoto");
        CHECK(commando->searchText().find("Level Complete [from the arcade game Commando] "
                                          "(1:16-1:32)") != std::string_view::npos);

        CHECK(stil.findDirectory(commando->path())->searchText().find("(RH)") !=
              std::string_view::npos);
        // The same entry whatever the case.
        CHECK(stil.find("/musicians/h/hubbard_rob/commando.sid")->path() == commando->path());
    }

    {
        INFO("Latin-1 and Windows-1252 text comes out as UTF-8");
        CHECK(stil.find("/DEMOS/A-F/A_Case_for_Two_remix.sid")
                  ->fileBlock()
                  ->first(StilFieldKind::Title) == "Ein Fall f\xC3\xBCr Zwei [from the TV series]");
        CHECK(stil.find("/MUSICIANS/G/Gantar_Peter/Hruske_jabuke_slive.sid")
                  ->fileBlock()
                  ->first(StilFieldKind::Title) == "Hru\xC5\xA1ke, jabuke, slive");
        CHECK(stil.find("/MUSICIANS/C/Clarke_Peter/Scooby_Doo.sid")
                  ->fileBlock()
                  ->first(StilFieldKind::Comment)
                  .find("for \xC2\xA3" "600.") != std::string_view::npos);
    }

    // The entries name files that exist. Only with the whole collection: STIL.txt may be
    // on its own.
    const fs::path hvsc = file.parent_path().parent_path();
    std::error_code existsError;
    if (!fs::is_directory(hvsc / "MUSICIANS", existsError)) {
        MESSAGE("no MUSICIANS/ next to DOCUMENTS/, not checking the paths");
    } else {
        int missing = 0;
        for (const StilEntry entry : stil) {
            // Through char8_t: on Windows a narrow string would be read in the ANSI code page.
            const std::u8string utf8(entry.path().begin(), entry.path().end());
            const fs::path path = hvsc / fs::path(utf8).relative_path();
            const bool exists = entry.isDirectory() ? fs::is_directory(path, existsError)
                                                    : fs::is_regular_file(path, existsError);
            if (!exists && ++missing <= 5) {
                MESSAGE("STIL names a missing " << std::string(entry.path()));
            }
        }
        MESSAGE(missing << " STIL entries name files or directories that don't exist");
        CHECK(missing < 10);
    }
}

TEST_CASE("HVSC BUGlist.txt loads and has the known entries" * doctest::test_suite("hvsc"))
{
    const fs::path file = findDocument("BUGlist.txt");
    if (file.empty()) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    std::string error;
    const std::optional<BugList> bugs = BugList::load(file, error);
    const double loadMs = millisecondsSince(start);
    REQUIRE_MESSAGE(bugs, error);

    const StilStats& stats = bugs->stats();
    MESSAGE("BUGlist as of HVSC " << bugs->hvscVersion() << ": " << stats.entries
                                  << " entries, " << stats.fields << " fields; loaded in "
                                  << loadMs << " ms; " << bugs->memoryBytes() / 1024
                                  << " KB in memory");
    MESSAGE("oddities: " << (stats.oddities() == 0 ? std::string("none")
                                                   : stats.describeOddities()));
    CHECK(bugs->size() > 10);
    CHECK(bugs->hvscVersion() >= 85);
    CHECK(stats.oddities() < 5);

    // Entries that were in #85; a later release may fix them, so only check them there.
    if (bugs->hvscVersion() == 85) {
        const auto walliball = bugs->reports("/MUSICIANS/S/Svensson_Roger/Walliball.sid");
        REQUIRE(walliball.size() == 1);
        CHECK(walliball[0].text == "Subtune #5 falls out of sync upon looping");
        CHECK(walliball[0].credit == "Wilfred");
        CHECK(walliball[0].subtune == 5);
        CHECK(!bugs->listed("/MUSICIANS/S/Svensson_Roger/Walliball.sid", 1));

        const auto digital = bugs->reports("/DEMOS/A-F/Digital_II.sid");
        REQUIRE(digital.size() == 1);
        CHECK(digital[0].text.find("\nplaying \"garbage\"") != std::string_view::npos);
        CHECK(digital[0].credit == "iAN CooG");

        const auto brainball = bugs->reports("/MUSICIANS/C/Cane/Brainball.sid");
        REQUIRE(brainball.size() == 1);
        CHECK(brainball[0].credit.empty());
    }
    CHECK(!bugs->listed("/MUSICIANS/H/Hubbard_Rob/Commando.sid"));
}

} // namespace
} // namespace flipsid::library
