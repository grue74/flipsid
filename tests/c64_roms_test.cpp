// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The C64 ROMs (core/player's c64_roms.h): finding them in a folder, and handing them to
// sessions. Made-up images of the right sizes stand in for the real ones, which are
// copyrighted; the tests with the real ROMs (and a BASIC tune from HVSC) are in the "hvsc"
// suite and skip without them.

#include "fixtures/engine_fixture.h"
#include "fixtures/hvsc_fixture.h"
#include "fixtures/player_fixture.h"
#include "fixtures/psid_fixture.h"
#include "fixtures/roms_fixture.h"
#include "fixtures/skip.h"
#include "fixtures/temp_dir.h"

#include <flipsid/log/log.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/player/c64_roms.h>
#include <flipsid/player/player.h>
#include <flipsid/player/session.h>
#include <flipsid/player/tune_files.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace flipsid {
namespace {

namespace fs = std::filesystem;

fs::path utf8Path(const std::string& text)
{
    return fs::path(std::u8string(text.begin(), text.end()));
}

// loadC64Roms() takes UTF-8; path::string() would be the ANSI code page on Windows.
std::string utf8(const fs::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

// A file of `size` bytes, all `fill`, so tests can tell which file was read.
void writeImage(const fs::path& path, std::size_t size, std::uint8_t fill)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    const std::vector<char> data(size, static_cast<char>(fill));
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

bool endsWith(const std::string& text, const std::string& end)
{
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

TEST_CASE("C64 ROMs: VICE's layout is found, preferring the C64's last revisions")
{
    test::TempDir dir;
    writeImage(dir / "C64" / "kernal-901227-01.bin", kernalRomSize, 1);
    writeImage(dir / "C64" / "kernal-901227-03.bin", kernalRomSize, 3);
    writeImage(dir / "C64" / "basic-901226-01.bin", basicRomSize, 4);
    writeImage(dir / "C64" / "chargen-906143-02.bin", chargenRomSize, 5); // Japanese: not taken
    writeImage(dir / "C64" / "chargen-901225-01.bin", chargenRomSize, 6);
    writeImage(dir / "C128" / "kernal-318020-05.bin", 16384, 7);

    const C64Roms roms = loadC64Roms(utf8(dir.path()));
    CHECK(roms.problems.empty());
    REQUIRE(roms.kernal.present());
    REQUIRE(roms.basic.present());
    REQUIRE(roms.chargen.present());
    CHECK(roms.kernal.data.size() == kernalRomSize);
    CHECK(roms.kernal.data[0] == 3);
    CHECK(roms.basic.data[0] == 4);
    CHECK(roms.chargen.data.size() == chargenRomSize);
    CHECK(roms.chargen.data[0] == 6);
    CHECK(endsWith(roms.kernal.file, "kernal-901227-03.bin"));
    // libsidplayfp doesn't know images of all threes; they're used anyway.
    CHECK(roms.kernal.description == "Unknown Rom");
    CHECK(roms.any());

    // Pointing at the C64 folder itself works too.
    const C64Roms direct = loadC64Roms(utf8(dir / "C64"));
    CHECK(direct.kernal.data == roms.kernal.data);
    CHECK(direct.problems.empty());
}

TEST_CASE("C64 ROMs: old names in a flat folder, any case")
{
    test::TempDir dir;
    writeImage(dir / "KERNAL", kernalRomSize, 1);
    writeImage(dir / "Basic.ROM", basicRomSize, 2);
    writeImage(dir / "chargen.bin", chargenRomSize, 3);
    const C64Roms roms = loadC64Roms(utf8(dir.path()));
    CHECK(roms.problems.empty());
    CHECK(roms.kernal.present());
    CHECK(roms.basic.present());
    CHECK(roms.chargen.present());
}

TEST_CASE("C64 ROMs: a file of the wrong size is skipped for the next one")
{
    test::TempDir dir;
    writeImage(dir / "C64" / "kernal-901227-03.bin", 8000, 3);
    writeImage(dir / "C64" / "kernal-901227-02.bin", kernalRomSize, 2);
    writeImage(dir / "C64" / "basic-901226-01.bin", 16384, 1);
    const C64Roms roms = loadC64Roms(utf8(dir.path()));
    REQUIRE(roms.kernal.present());
    CHECK(roms.kernal.data[0] == 2);
    CHECK_FALSE(roms.basic.present());
    CHECK_FALSE(roms.chargen.present());
    const auto mentions = [&](const std::string& part) {
        return std::ranges::any_of(roms.problems, [&](const std::string& problem) {
            return problem.find(part) != std::string::npos;
        });
    };
    CHECK(mentions("kernal-901227-03.bin (8000 bytes, not 8192)"));
    CHECK(mentions("basic-901226-01.bin (16384 bytes, not 8192)"));
    CHECK(mentions("CHARGEN: not found"));
}

TEST_CASE("C64 ROMs: no folder, a missing folder, a folder without ROMs")
{
    const C64Roms none = loadC64Roms("");
    CHECK_FALSE(none.any());
    CHECK(none.problems.empty());

    test::TempDir dir;
    const C64Roms missing = loadC64Roms(utf8(dir / "nowhere"));
    CHECK_FALSE(missing.any());
    REQUIRE(missing.problems.size() == 1);
    CHECK(missing.problems[0].find("isn't a folder") != std::string::npos);

    const C64Roms empty = loadC64Roms(utf8(dir.path()));
    CHECK_FALSE(empty.any());
    CHECK(empty.problems.size() == 3);
}

TEST_CASE("C64 ROMs: a folder with a non-ASCII name")
{
    test::TempDir dir;
    const std::string name = "Käyttäjä ROMit 日本";
    writeImage(dir.path() / utf8Path(name) / "C64" / "basic-901226-01.bin", basicRomSize, 9);
    const C64Roms roms = loadC64Roms(utf8(dir.path()) + "/" + name);
    REQUIRE(roms.basic.present());
    CHECK(roms.basic.data[0] == 9);
    CHECK(roms.basic.file.find(name) != std::string::npos);
}

TEST_CASE("C64 ROMs: the names of what's in use")
{
    CHECK(romsText({}) == "none");
    CHECK(romsText({.kernal = true}) == "KERNAL");
    CHECK(romsText({.kernal = true, .basic = true}) == "KERNAL and BASIC");
    CHECK(romsText({.kernal = true, .basic = true, .chargen = true}) == "KERNAL, BASIC and CHARGEN");
    CHECK(romsText({.basic = true, .chargen = true}) == "BASIC and CHARGEN");
}

TEST_CASE("C64 ROMs: a session gets them, and a PSID sounds the same with them")
{
    // BASIC and CHARGEN only: a made-up KERNAL would crash the tune, and a PSID uses
    // neither of the other two.
    test::TempDir dir;
    writeImage(dir / "C64" / "basic-901226-01.bin", basicRomSize, 0xEA);
    writeImage(dir / "C64" / "chargen-901225-01.bin", chargenRomSize, 0x55);
    const C64Roms roms = loadC64Roms(utf8(dir.path()));

    TuneFiles files;
    files.name = "tune.sid";
    files.data = test::makePsid();
    SessionParams params;
    params.files = &files;
    params.subtune = 1;
    params.sampleRate = 48000;
    params.channels = 2;
    params.powerOnDelay = 100;
    params.roms = &roms;
    // Classic reSID: reSIDfp's sessions aren't bit-identical to each other (a dither table
    // shared by every chip in the process).
    params.settings.sound = defaultSound(Engine::ReSid);
    std::string error;
    const std::unique_ptr<Session> session = Session::create(params, error);
    REQUIRE_MESSAGE(session != nullptr, error);
    CHECK(session->info().roms == RomsInUse{.kernal = false, .basic = true, .chargen = true});

    const auto render = [](Session& s) {
        std::vector<float> out;
        while (out.size() < 48000 * 2) {
            if (s.stagedFrames() == 0) {
                REQUIRE(s.refill());
            }
            out.insert(out.end(), s.stagedData(), s.stagedData() + s.stagedFrames() * 2);
            s.consume(s.stagedFrames());
        }
        out.resize(48000 * 2);
        return out;
    };
    const std::vector<float> withRoms = render(*session);

    params.roms = nullptr;
    const std::unique_ptr<Session> plain = Session::create(params, error);
    REQUIRE(plain != nullptr);
    CHECK(plain->info().roms == RomsInUse{});
    const std::vector<float> without = render(*plain);
    std::size_t first = 0;
    while (first < without.size() && withRoms[first] == without[first]) {
        ++first;
    }
    CHECK_MESSAGE(withRoms == without, "first difference at frame " << first / 2);
}

TEST_CASE("C64 ROMs: the player reads them on its worker and says what it uses")
{
    log::setStderrEcho(false);
    test::TempDir dir;
    writeImage(dir / "C64" / "basic-901226-01.bin", basicRomSize, 0xEA);
    writeImage(dir / "C64" / "chargen-901225-01.bin", chargenRomSize, 0x55);
    {
        AudioOutput output(AudioOutput::Backend::Null);
        AudioOutput::OpenParams params;
        params.sampleRate = 48000;
        REQUIRE(output.open(params));
        REQUIRE(output.start());
        Player player(output);
        CHECK(player.snapshot().roms == nullptr);

        player.setRomDirectory(utf8(dir.path()));
        player.load(test::makePsid(), "tune.sid");
        REQUIRE(test::waitForSnapshot(player, [](const PlayerSnapshot& s) {
            return s.tuneHeard && !s.busy;
        }));
        const PlayerSnapshot& s = player.snapshot();
        REQUIRE(s.roms != nullptr);
        CHECK(s.roms->directory == utf8(dir.path()));
        CHECK(s.roms->basic.present());
        CHECK_FALSE(s.roms->kernal.present());
        CHECK(s.romsInUse == RomsInUse{.kernal = false, .basic = true, .chargen = true});
        REQUIRE(s.tune != nullptr);
        CHECK_FALSE(s.tune->basic);

        // None from now on: the next session (a subtune change) has none.
        player.setRomDirectory("");
        player.selectSubtune(1);
        REQUIRE(test::waitForSnapshot(player, [](const PlayerSnapshot& snap) {
            return !snap.busy && !snap.romsInUse.any();
        }));
        CHECK(player.snapshot().roms != nullptr);
        CHECK_FALSE(player.snapshot().roms->any());
    }
    log::setStderrEcho(true);
}

// A BASIC RSID: an empty BASIC program at $0801, RUN by the player (no init or play).
std::vector<std::uint8_t> makeBasicRsid()
{
    std::vector<std::uint8_t> file = test::makePsid();
    file.resize(0x7C);
    std::memcpy(file.data(), "RSID", 4);
    const auto put16 = [&file](std::size_t offset, unsigned value) {
        file[offset] = static_cast<std::uint8_t>(value >> 8);
        file[offset + 1] = static_cast<std::uint8_t>(value & 0xFF);
    };
    put16(0x08, 0);      // load address in the data
    put16(0x0A, 0);      // init: none, it's RUN
    put16(0x0C, 0);      // play: none
    put16(0x12, 0);
    put16(0x14, 0);      // speed: RSIDs have none
    put16(0x76, 0x0016); // BASIC, PAL, 6581
    // $0801: a program whose first line link is 0, its end.
    for (const std::uint8_t byte : std::initializer_list<std::uint8_t>{0x01, 0x08, 0x00, 0x00, 0x00}) {
        file.push_back(byte);
    }
    return file;
}

TEST_CASE("C64 ROMs: a BASIC tune doesn't start without them")
{
    log::setStderrEcho(false);
    {
        AudioOutput output(AudioOutput::Backend::Null);
        AudioOutput::OpenParams params;
        params.sampleRate = 48000;
        REQUIRE(output.open(params));
        REQUIRE(output.start());
        Player player(output);
        player.load(makeBasicRsid(), "basic.sid");
        REQUIRE(test::waitForSnapshot(player, [](const PlayerSnapshot& s) {
            return s.errorCount > 0 && !s.busy;
        }));
        const PlayerSnapshot& s = player.snapshot();
        CHECK(s.lastError.find("BASIC") != std::string::npos);
        CHECK(s.lastError.find("ROMs") != std::string::npos);
        CHECK(s.tune == nullptr);
        CHECK(s.state != PlayState::Playing);
    }
    log::setStderrEcho(true);
}

TEST_CASE("C64 ROMs: flipSID's own are found beside the app, or not at all")
{
    test::TempDir dir;
    const std::string empty = utf8(dir / "empty");
    fs::create_directories(utf8Path(empty));
    const std::string own = utf8(dir / "Resources" / "roms");
    fs::create_directories(utf8Path(own) / "C64");
    CHECK(findBundledRoms({}).empty());
    CHECK(findBundledRoms({"", empty, utf8(dir / "missing")}).empty());
    CHECK(findBundledRoms({empty, own}) == own);
    // The repository's own set, which the build copies beside the app.
    CHECK(findBundledRoms({std::string(FLIPSID_SOURCE_DIR) + "/assets/roms"}) ==
          std::string(FLIPSID_SOURCE_DIR) + "/assets/roms");
    CHECK(loadC64Roms(std::string(FLIPSID_SOURCE_DIR) + "/assets/roms").problems.empty());
}

TEST_CASE("C64 ROMs: VICE's C64 ROMs are found and recognised" * doctest::test_suite("hvsc"))
{
    std::string whyNot;
    const fs::path dir = test::findRomDirectory(whyNot);
    if (dir.empty()) {
        MESSAGE("C64 ROMs not found (" << whyNot << "), skipping");
        test::markSkipped();
        return;
    }
    const C64Roms roms = loadC64Roms(utf8(dir));
    CHECK(roms.problems.empty());
    CHECK(roms.kernal.description == "C64 KERNAL third revision");
    CHECK(roms.basic.description == "C64 BASIC V2");
    CHECK(roms.chargen.description == "C64 character generator");
}

// The AC RMS of a session's first `seconds`, left channel, in 16-bit units.
double renderRms(const TuneFiles& files, const C64Roms* roms, double seconds, std::string& error)
{
    SessionParams params;
    params.files = &files;
    params.subtune = 0;
    params.sampleRate = 48000;
    params.channels = 2;
    params.powerOnDelay = powerOnDelayFor("basic");
    params.roms = roms;
    const std::unique_ptr<Session> session = Session::create(params, error);
    if (session == nullptr) {
        return -1.0;
    }
    const auto frames = static_cast<std::size_t>(seconds * params.sampleRate);
    std::vector<short> left;
    left.reserve(frames);
    while (left.size() < frames) {
        if (session->stagedFrames() == 0 && !session->refill()) {
            error = session->failure();
            break; // a jam: what came before counts
        }
        const std::size_t n = std::min(session->stagedFrames(), frames - left.size());
        for (std::size_t i = 0; i < n; ++i) {
            left.push_back(static_cast<short>(std::lround(session->stagedData()[i * 2] * 32767.0f)));
        }
        session->consume(n);
    }
    return test::acRms(left);
}

TEST_CASE("C64 ROMs: a BASIC tune plays only with them" * doctest::test_suite("hvsc"))
{
    std::string whyNot;
    const fs::path tune =
        test::findHvscTune("/DEMOS/Commodore/Commodore_Users_Guide_PAL_BASIC.sid", whyNot);
    const fs::path romDir = tune.empty() ? fs::path() : test::findRomDirectory(whyNot);
    if (tune.empty() || romDir.empty()) {
        MESSAGE("HVSC or the C64 ROMs not found (" << whyNot << "), skipping");
        test::markSkipped();
        return;
    }
    TuneFiles files;
    std::string error;
    REQUIRE_MESSAGE(readTuneFile(utf8(tune), files, error), error);
    {
        std::string ignored;
        REQUIRE(parseTune(files, ignored) != nullptr); // records companions, like the player
    }

    const C64Roms roms = loadC64Roms(utf8(romDir));
    REQUIRE(roms.basic.present());
    REQUIRE(roms.kernal.present());

    // The tune is 6 s long (Songlengths.md5), a short melody from the C64 User's Guide.
    std::string withoutError;
    const double without = renderRms(files, nullptr, 6.0, withoutError);
    std::string withError;
    const double with = renderRms(files, &roms, 6.0, withError);
    MESSAGE("RMS without ROMs " << without << " (" << withoutError << "), with " << with << " ("
                                << withError << ")");
    CHECK(without < 50.0);
    CHECK(with > 500.0);
    CHECK(withError.empty());
}

} // namespace
} // namespace flipsid
