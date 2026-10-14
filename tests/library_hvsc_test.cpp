// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library on the local HVSC copy (optional: skipped without it): the real
// Songlengths.md5, and every tune's MD5 and header against Songlengths.md5 and
// libsidplayfp. Prints how long each part takes, which means something only in a Release
// build.

#include "fixtures/hvsc_fixture.h"
#include "fixtures/skip.h"
#include "fixtures/tune_info_check.h"

#include <flipsid/library/library_index.h>
#include <flipsid/library/md5.h>
#include <flipsid/library/song_lengths.h>
#include <flipsid/library/tune_info.h>

#include <doctest/doctest.h>
#include <sidplayfp/SidTune.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

double secondsSince(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

// Lines that look like entries, counted without the parser.
std::size_t countEntryLines(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::string line;
    std::size_t count = 0;
    while (std::getline(in, line)) {
        if (line.size() > 33 && line[32] == '=' && library::Md5::fromHex(line.substr(0, 32))) {
            ++count;
        }
    }
    return count;
}

TEST_CASE("Songlengths.md5 from HVSC" * doctest::test_suite("hvsc"))
{
    std::string whyNot;
    const fs::path hvsc = test::findHvsc(whyNot);
    if (hvsc.empty()) {
        MESSAGE("HVSC not found (" << whyNot << "), skipping");
        test::markSkipped();
        return;
    }
    const fs::path file = library::songLengthsPath(hvsc);

    const library::SongLengthsLoad load = library::loadSongLengths(file);
    REQUIRE_MESSAGE(load.database, load.error);
    const library::SongLengths& db = *load.database;
    MESSAGE("Songlengths.md5: " << db.size() << " tunes, " << load.stats.lengths
                                << " lengths, loaded in " << load.seconds * 1000.0 << " ms, "
                                << db.memoryBytes() / 1024 << " KB");
    CHECK(db.size() == countEntryLines(file));
    CHECK(load.stats.badLines == 0);
    CHECK(load.stats.badLengths == 0);
    CHECK(load.stats.duplicates == 0);

    // In every HVSC since #68, and unlikely to change.
    const library::Md5 commando = *library::Md5::fromHex("6d019ecba831a9f853675aac29a61c10");
    CHECK(db.pathHint(commando) == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(db.lengthMs(commando, 1) == 235594u);
    CHECK(db.lengthsMs(commando).size() == 19);

    // The same on a thread of its own, as the app loads it.
    const auto start = Clock::now();
    library::SongLengthsLoader loader(file);
    while (!loader.ready() && secondsSince(start) < 30.0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(loader.ready());
    const library::SongLengthsLoad background = loader.take();
    REQUIRE(background.database);
    CHECK(background.database->size() == db.size());
    MESSAGE("on a thread of its own: ready after " << secondsSince(start) * 1000.0 << " ms");
}

bool readFile(const fs::path& path, std::vector<std::uint8_t>& data)
{
    std::error_code error;
    const std::uintmax_t size = fs::file_size(path, error);
    if (error) {
        return false;
    }
    data.resize(static_cast<std::size_t>(size));
    std::ifstream in(path, std::ios::binary);
    in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
    return in.gcount() == static_cast<std::streamsize>(size);
}

std::vector<fs::path> findTunes(const fs::path& hvsc)
{
    std::vector<fs::path> files;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(hvsc, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::string extension = it->path().extension().string();
        for (char& c : extension) {
            c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        }
        if (extension == ".sid" && it->is_regular_file(error)) {
            files.push_back(it->path());
        }
    }
    return files;
}

TEST_CASE("every HVSC tune's MD5 and header" * doctest::test_suite("hvsc"))
{
    std::string whyNot;
    const fs::path hvsc = test::findHvsc(whyNot);
    if (hvsc.empty()) {
        MESSAGE("HVSC not found (" << whyNot << "), skipping");
        test::markSkipped();
        return;
    }
    const library::SongLengthsLoad load = library::loadSongLengths(library::songLengthsPath(hvsc));
    REQUIRE_MESSAGE(load.database, load.error);
    const library::SongLengths& db = *load.database;

    // Songlengths.md5 alone is a supported setup; a partial copy tests what it has.
    const std::vector<fs::path> files = findTunes(hvsc);
    if (files.empty()) {
        MESSAGE("HVSC has no tunes (" << hvsc.string() << " has only Songlengths.md5?), skipping");
        test::markSkipped();
        return;
    }
    MESSAGE("HVSC: " << hvsc.string() << ", " << files.size() << " tunes");

    // Each file is read once. Our side (hash and parse, as a scan would) and
    // libsidplayfp's (createMD5New() and every header field) are timed apart.
    std::vector<std::uint8_t> data;
    std::size_t bytes = 0;
    std::size_t unreadable = 0;
    std::size_t unparsed = 0;
    // Files the user keeps in folders of their own (C64Music/custom/, say) may be anything,
    // a 4SID tune that neither parser takes: counted, not failed.
    std::size_t notTunesElsewhere = 0;
    std::size_t outsideDatabase = 0;
    std::size_t wrongPath = 0;
    std::size_t compared = 0;
    std::size_t rejected = 0;
    double readSeconds = 0.0;
    double hashSeconds = 0.0;
    double parseSeconds = 0.0;
    double libsidplayfpSeconds = 0.0;
    for (const fs::path& file : files) {
        CAPTURE(file.string());
        const std::string hvscPath = "/" + file.lexically_relative(hvsc).generic_string();
        const bool inHvscFolders = library::categoryOf(hvscPath) != library::Category::Other;
        auto step = Clock::now();
        const bool read = readFile(file, data);
        readSeconds += secondsSince(step);
        if (!read) {
            ++unreadable;
            continue;
        }
        bytes += data.size();

        step = Clock::now();
        const library::Md5 md5 = library::hvscMd5(data);
        hashSeconds += secondsSince(step);
        step = Clock::now();
        library::TuneHeaderError headerError = library::TuneHeaderError::None;
        const bool parsed = library::parseTuneHeader(data, &headerError).has_value();
        parseSeconds += secondsSince(step);
        if (!parsed && inHvscFolders) {
            ++unparsed;
            MESSAGE(file.string() << ": " << library::describe(headerError));
        } else if (!parsed) {
            ++notTunesElsewhere;
        }

        // Every tune in HVSC's own folders is in Songlengths.md5, under its path.
        if (!db.contains(md5)) {
            if (inHvscFolders) {
                ++outsideDatabase;
                MESSAGE(hvscPath << ": MD5 " << md5.hex() << " isn't in Songlengths.md5");
            }
        } else if (db.pathHint(md5) != hvscPath) {
            // A copy outside HVSC's folders (HVSC #85 has no duplicates of its own) shares
            // the original's entry.
            if (++wrongPath <= 10) {
                MESSAGE(hvscPath << " is in Songlengths.md5 as " << db.pathHint(md5));
            }
        }

        step = Clock::now();
        SidTune tune(data.data(), static_cast<std::uint_least32_t>(data.size()));
        if (!tune.getStatus()) {
            ++rejected;
            MESSAGE(file.string() << ": libsidplayfp: " << tune.statusString());
            continue;
        }
        char libMd5[SidTune::MD5_LENGTH + 1] = {};
        REQUIRE(tune.createMD5New(libMd5) != nullptr);
        CHECK(md5.hex() == libMd5);
        if (test::checkAgainstLibsidplayfp(data)) {
            ++compared;
        }
        libsidplayfpSeconds += secondsSince(step);
    }
    MESSAGE((bytes / (1024 * 1024)) << " MB: read " << readSeconds << " s, hash " << hashSeconds
                                  << " s, parse " << parseSeconds
                                  << " s; libsidplayfp and the checks " << libsidplayfpSeconds
                                  << " s");
    CHECK(unreadable == 0);
    CHECK(unparsed == 0);
    MESSAGE(notTunesElsewhere << " files outside HVSC's own folders aren't tunes to our parser");
    CHECK(outsideDatabase == 0);
    MESSAGE(wrongPath << " tunes are in Songlengths.md5 under another path");
    MESSAGE("libsidplayfp: " << compared << " compared, " << rejected << " rejected");
    CHECK(compared + rejected == files.size() - unreadable);
}

} // namespace
} // namespace flipsid
