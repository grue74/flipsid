// SPDX-License-Identifier: GPL-2.0-or-later
//
// The player panels' logic without ImGui: times shown and typed, tune and engine texts,
// relative seeks, and which engine settings the Engine panel offers.

#include <flipsid/ui/engine_controls.h>
#include <flipsid/ui/format.h>

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <optional>

namespace flipsid::ui {
namespace {

TEST_CASE("ui format: times show as m:ss, rounded down, minutes past an hour")
{
    CHECK(formatTime(0) == "0:00");
    CHECK(formatTime(999) == "0:00");
    CHECK(formatTime(1000) == "0:01");
    CHECK(formatTime(59'999) == "0:59");
    CHECK(formatTime(60'000) == "1:00");
    CHECK(formatTime(83'500) == "1:23");
    CHECK(formatTime(3'599'000) == "59:59");
    CHECK(formatTime(4'503'000) == "75:03"); // like Songlengths.md5, not 1:15:03
}

TEST_CASE("ui format: go-to times parse")
{
    CHECK(parseTime("1:30") == 90'000u);
    CHECK(parseTime("0:05") == 5'000u);
    CHECK(parseTime("90") == 90'000u); // a lone number is seconds
    CHECK(parseTime("0") == 0u);
    CHECK(parseTime("75:03") == 4'503'000u);
    CHECK(parseTime("1:02:03") == 3'723'000u);
    CHECK(parseTime("1:30.5") == 90'500u);
    CHECK(parseTime("1:30.25") == 90'250u);
    CHECK(parseTime("1:30.125") == 90'125u);
    CHECK(parseTime("1:30,5") == 90'500u); // a decimal comma
    CHECK(parseTime("12.5") == 12'500u);
    CHECK(parseTime("  2:00  ") == 120'000u);
    CHECK(parseTime("1:5") == 65'000u); // one-digit seconds are still clear
}

TEST_CASE("ui format: go-to times that don't parse")
{
    for (const char* text : {"", " ", ":", "1:", ":30", "1:60", "1:75", "1:60:00", "1:2:3:4",
                             "-5", "+5", "1m30", "abc", "1:30.", "1:30.1234", "1.5:00", "1 30",
                             "1::30", "1234567890"}) {
        CAPTURE(text);
        CHECK_FALSE(parseTime(text).has_value());
    }
}

TEST_CASE("ui format: formatted times parse back to the start of their second")
{
    for (const std::uint64_t ms : {0ull, 1'000ull, 61'999ull, 3'600'000ull, 4'503'250ull}) {
        CAPTURE(ms);
        CHECK(parseTime(formatTime(ms)) == ms / 1000 * 1000);
    }
}

TEST_CASE("ui format: short format names")
{
    TuneInfo tune;
    tune.format = "PlaySID one-file format (PSID)";
    tune.formatVersion = 2;
    CHECK(shortFormatName(tune) == "PSID v2");
    tune.format = "Real C64 one-file format (RSID)";
    tune.formatVersion = 3;
    CHECK(shortFormatName(tune) == "RSID v3");
    tune.formatVersion = 0;
    CHECK(shortFormatName(tune) == "RSID");
    tune.format = "C64 Stereo Sidplayer format (MUS+STR)";
    CHECK(shortFormatName(tune) == "MUS+STR");
    tune.format = "Tape image file (PRG)";
    CHECK(shortFormatName(tune) == "PRG");
    tune.format = "something new";
    CHECK(shortFormatName(tune) == "something new");
    tune.format.clear();
    CHECK(shortFormatName(tune) == "unknown");
}

TEST_CASE("ui format: chips of the header and of what plays")
{
    TuneInfo tune;
    tune.sidCount = 1;
    tune.chips = {TuneInfo::Chip::Mos8580, TuneInfo::Chip::Unknown, TuneInfo::Chip::Unknown};
    CHECK(headerChips(tune) == "8580");
    tune.sidCount = 2;
    tune.chips[1] = TuneInfo::Chip::Any;
    CHECK(headerChips(tune) == "8580 + either");
    tune.sidCount = 0; // not parsed: still one chip
    CHECK(headerChips(tune) == "8580");

    PlayerSnapshot snapshot;
    CHECK(playingChips(snapshot).empty());
    snapshot.sidCount = 3;
    snapshot.chips = {ChipModel::Mos6581, ChipModel::Mos8580, ChipModel::Mos6581};
    CHECK(playingChips(snapshot) == "6581 + 8580 + 6581");
}

TEST_CASE("ui format: engine summaries show what applies to the engine")
{
    EngineSettings settings;
    CHECK(engineSummary(settings) == "reSIDfp resample, filter on, chip Auto, clock Auto");

    settings.engine = Engine::ReSid;
    settings.sampling = Sampling::Interpolate;
    settings.fastSampling = true;
    settings.dither = true;
    settings.residBias6581 = 200.0;
    settings.filter6581Curve = 0.7; // reSIDfp only: not shown
    settings.chip = ChipModel::Mos8580;
    settings.clock = ClockMode::Ntsc;
    settings.digiBoost = true;
    CHECK(engineSummary(settings) == "reSID interpolate fast, dither, filter on, 6581 bias 200 mV, "
                                     "chip 8580, clock NTSC, digi boost");

    settings.engine = Engine::ReSidFp;
    settings.filter = false;
    CHECK(engineSummary(settings) == "reSIDfp interpolate, filter off, 6581 curve 0.70, chip 8580, "
                                     "clock NTSC, digi boost");
}

TEST_CASE("ui format: relative seeks add up while a seek is on its way, and stop at 0")
{
    CHECK(relativeSeekTarget(30'000, std::nullopt, 10'000) == 40'000u);
    CHECK(relativeSeekTarget(30'000, std::nullopt, -10'000) == 20'000u);
    CHECK(relativeSeekTarget(4'000, std::nullopt, -10'000) == 0u);
    CHECK(relativeSeekTarget(10'000, std::nullopt, -10'000) == 0u);
    // Pressed again before the first seek is heard: from its target, not the old position.
    CHECK(relativeSeekTarget(30'000, 40'000, 10'000) == 50'000u);
    CHECK(relativeSeekTarget(30'000, 40'000, -10'000) == 30'000u);
}

TEST_CASE("ui format: the next whole second")
{
    CHECK(msUntilNextSecond(0) == 1000u);
    CHECK(msUntilNextSecond(1) == 999u);
    CHECK(msUntilNextSecond(83'500) == 500u);
    CHECK(msUntilNextSecond(83'999) == 1u);
}

TEST_CASE("ui format: volume in decibels")
{
    CHECK(gainFromDb(0.0f) == doctest::Approx(1.0f));
    CHECK(gainFromDb(-6.0206f) == doctest::Approx(0.5f).epsilon(0.001));
    CHECK(gainFromDb(-40.0f) == doctest::Approx(0.01f));
    CHECK(dbFromGain(1.0f) == doctest::Approx(0.0f));
    CHECK(dbFromGain(0.5f) == doctest::Approx(-6.0206f).epsilon(0.001));
    CHECK(dbFromGain(0.0f) == doctest::Approx(minVolumeDb));
    CHECK(dbFromGain(1e-9f) == doctest::Approx(minVolumeDb));
    CHECK(dbFromGain(4.0f) == doctest::Approx(maxVolumeDb)); // the slider stops at 0 dB
    CHECK(dbFromGain(std::nanf("")) == doctest::Approx(minVolumeDb));
    for (const float db : {-40.0f, -23.5f, -3.0f, 0.0f}) {
        CHECK(dbFromGain(gainFromDb(db)) == doctest::Approx(db).epsilon(0.0001));
    }
}

TEST_CASE("ui engine controls: each engine offers only its own settings")
{
    EngineSettings settings;
    settings.engine = Engine::ReSidFp;
    EngineControls controls = engineControls(settings, {});
    CHECK(controls.filterCurves);
    CHECK_FALSE(controls.bias6581);
    CHECK_FALSE(controls.dither);
    CHECK_FALSE(controls.fastSampling);

    settings.engine = Engine::ReSid;
    controls = engineControls(settings, {});
    CHECK_FALSE(controls.filterCurves);
    CHECK(controls.bias6581);
    CHECK(controls.dither);
    CHECK(controls.fastSampling);

    // The same as the engines' own capabilities, so a new engine can't be half wired up.
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid}) {
        settings.engine = engine;
        controls = engineControls(settings, {});
        const EngineCaps caps = engineCaps(engine);
        CHECK(controls.filterCurves == caps.filterCurves);
        CHECK(controls.bias6581 == caps.bias);
        CHECK(controls.dither == caps.dither);
        CHECK(controls.fastSampling == caps.fastSampling);
    }
}

TEST_CASE("ui engine controls: filter tuning needs the filter")
{
    EngineSettings settings;
    CHECK(engineControls(settings, {}).filterTuning);
    settings.filter = false;
    CHECK_FALSE(engineControls(settings, {}).filterTuning);
    settings.engine = Engine::ReSid;
    CHECK_FALSE(engineControls(settings, {}).filterTuning);
}

TEST_CASE("ui engine controls: chip-specific settings know whether the tune uses them")
{
    EngineSettings settings;
    // Nothing playing: everything may matter for the next tune.
    EngineControls controls = engineControls(settings, {});
    CHECK(controls.uses6581);
    CHECK(controls.uses8580);

    const std::array<ChipModel, 1> sid8580{ChipModel::Mos8580};
    controls = engineControls(settings, sid8580);
    CHECK_FALSE(controls.uses6581);
    CHECK(controls.uses8580);

    const std::array<ChipModel, 2> mixed{ChipModel::Mos6581, ChipModel::Mos8580};
    controls = engineControls(settings, mixed);
    CHECK(controls.uses6581);
    CHECK(controls.uses8580);

    // A forced chip decides, whatever still plays during the switch to it.
    settings.chip = ChipModel::Mos6581;
    controls = engineControls(settings, sid8580);
    CHECK(controls.uses6581);
    CHECK_FALSE(controls.uses8580);
    settings.chip = ChipModel::Mos8580;
    controls = engineControls(settings, {});
    CHECK_FALSE(controls.uses6581);
    CHECK(controls.uses8580);
}

TEST_CASE("ui engine controls: the A/B toggle swaps the engine and keeps the rest")
{
    EngineSettings settings;
    settings.sampling = Sampling::Interpolate;
    settings.dither = true;
    settings.residBias6581 = -300.0;
    settings.filter6581Curve = 0.3;
    settings.chip = ChipModel::Mos8580;

    const EngineSettings b = toggledEngine(settings);
    CHECK(b.engine == Engine::ReSid);
    EngineSettings expected = settings;
    expected.engine = Engine::ReSid;
    CHECK(b == expected);
    CHECK(toggledEngine(b) == settings); // a round trip loses nothing
}

} // namespace
} // namespace flipsid::ui
