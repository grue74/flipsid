// SPDX-License-Identifier: GPL-2.0-or-later
//
// The player panels' logic without ImGui: times shown and typed, tune and engine texts,
// relative seeks, and which engine settings the Engine panel offers.

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/ui/engine_controls.h>
#include <flipsid/ui/format.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <vector>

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

TEST_CASE("ui format: Now Playing says when the file name picked the subtune")
{
    TuneInfo tune;
    tune.path = "/Users/me/Music/Commando.3.sid";
    tune.subtunes = 19;
    tune.startSubtune = 1;

    SUBCASE("nothing without a file name's request")
    {
        CHECK(fileNameSubtuneNote(tune, 1).note.empty());
        tune.request = {3, SubtuneSource::Caller}; // --subtune 3, Play Subtune
        CHECK(fileNameSubtuneNote(tune, 3).note.empty());
        CHECK(fileNameSubtuneNote(tune, 3).tooltip.empty());
    }
    SUBCASE("the file name's subtune, while it's heard")
    {
        tune.request = {3, SubtuneSource::FileName};
        const SubtuneNote note = fileNameSubtuneNote(tune, 3);
        CHECK(note.note == "(from the file name)");
        CHECK(note.tooltip == "The file name, Commando.3.sid, asks for subtune 3.\n"
                              "The tune's own start subtune is 1.");
        CHECK(fileNameSubtuneNote(tune, 1).note.empty()); // moved on to another one
        CHECK(fileNameSubtuneNote(tune, 4).tooltip.empty());

        tune.startSubtune = 3;
        CHECK(fileNameSubtuneNote(tune, 3).tooltip ==
              "The file name, Commando.3.sid, asks for subtune 3.");
    }
    SUBCASE("one the tune hasn't got: the start subtune plays instead")
    {
        tune.path = "C:\\Music\\Commando.30.sid";
        tune.request = {30, SubtuneSource::FileName};
        const SubtuneNote note = fileNameSubtuneNote(tune, 1);
        CHECK(note.note == "(not the file name's 30)");
        CHECK(note.tooltip == "The file name, Commando.30.sid, asks for subtune 30, but the tune "
                              "has 19,\nso it plays its start subtune.");
        CHECK(fileNameSubtuneNote(tune, 2).note.empty());
        CHECK(fileNameSubtuneNote(tune, 19).note.empty());

        tune.path = "Commando.0.sid";
        tune.request = {0, SubtuneSource::FileName};
        CHECK(fileNameSubtuneNote(tune, 1).note == "(not the file name's 0)");
        CHECK(fileNameSubtuneNote(tune, 1).tooltip ==
              "The file name, Commando.0.sid, asks for subtune 0, but subtunes count from 1,\n"
              "so it plays its start subtune.");
    }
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

TEST_CASE("ui format: sample rates in kHz, exactly")
{
    CHECK(sampleRateText(48000) == "48 kHz");
    CHECK(sampleRateText(44100) == "44.1 kHz");
    CHECK(sampleRateText(22050) == "22.05 kHz");
    CHECK(sampleRateText(11025) == "11.025 kHz");
    CHECK(sampleRateText(16000) == "16 kHz");
    CHECK(sampleRateText(192000) == "192 kHz");
    CHECK(sampleRateText(8000) == "8 kHz");
}

TEST_CASE("ui format: why a chip or clock is emulated as it is")
{
    CHECK(chipOriginText(ModelOrigin::Tune, 0) == "from the tune");
    CHECK(chipOriginText(ModelOrigin::Forced, 0) == "forced");
    CHECK(chipOriginText(ModelOrigin::Unknown, 0) == "default; the tune says unknown");
    CHECK(chipOriginText(ModelOrigin::Either, 0) == "default; the tune says either");
    // SID 2 and 3 copy SID 1 where the header doesn't say (libsidplayfp's sidCreate()).
    CHECK(chipOriginText(ModelOrigin::Unknown, 1) == "as SID 1; the tune says unknown");
    CHECK(chipOriginText(ModelOrigin::Either, 2) == "as SID 1; the tune says either");
    CHECK(chipOriginText(ModelOrigin::Tune, 2) == "from the tune");

    CHECK(clockOriginText(ModelOrigin::Tune) == "from the tune");
    CHECK(clockOriginText(ModelOrigin::Forced) == "forced");
    CHECK(clockOriginText(ModelOrigin::Unknown) == "default; the tune says unknown");
    CHECK(clockOriginText(ModelOrigin::Either) == "default; the tune says PAL/NTSC");
}

TEST_CASE("ui format: what the playing session emulates, and why")
{
    PlayerSnapshot s;
    CHECK(emulatedAs(s).empty()); // nothing heard yet

    // Wizball as the defaults play it on a 44.1 kHz device.
    s.sidCount = 1;
    s.chips[0] = ChipModel::Mos6581;
    s.chipOrigins[0] = ModelOrigin::Tune;
    s.clock = ClockMode::Pal;
    s.clockOrigin = ModelOrigin::Tune;
    s.sampleRate = 44100;
    // Still the last tune's session: the new one's header mustn't get its chips.
    CHECK(emulatedAs(s).empty());
    s.tuneHeard = true;
    CHECK(emulatedAs(s) ==
          "reSIDfp, resample \xC2\xB7 6581 (from the tune) \xC2\xB7 PAL (from the tune) \xC2\xB7 44.1 kHz");

    SUBCASE("a header that doesn't say gets the defaults")
    {
        s.chipOrigins[0] = ModelOrigin::Unknown;
        s.clockOrigin = ModelOrigin::Either;
        CHECK(emulatedAs(s) == "reSIDfp, resample \xC2\xB7 6581 (default; the tune says unknown) "
                               "\xC2\xB7 PAL (default; the tune says PAL/NTSC) \xC2\xB7 44.1 kHz");
    }
    SUBCASE("forced chip and clock, reSID with its options")
    {
        s.engine.engine = Engine::ReSid;
        s.engine.sampling = Sampling::Interpolate;
        s.engine.fastSampling = true;
        s.engine.filter = false;
        s.engine.digiBoost = true;
        s.chips[0] = ChipModel::Mos8580;
        s.chipOrigins[0] = ModelOrigin::Forced;
        s.clock = ClockMode::Ntsc;
        s.clockOrigin = ModelOrigin::Forced;
        s.sampleRate = 48000;
        CHECK(emulatedAs(s) == "reSID, interpolate fast, filter off, digi boost \xC2\xB7 8580 (forced) "
                               "\xC2\xB7 NTSC (forced) \xC2\xB7 48 kHz");
    }
    SUBCASE("digi boost and fast sampling only where they apply")
    {
        s.engine.digiBoost = true;    // no 8580 plays
        s.engine.fastSampling = true; // reSIDfp has none
        CHECK(emulatedAs(s).starts_with("reSIDfp, resample \xC2\xB7 6581"));
    }
    SUBCASE("chips that share a reason share it")
    {
        s.sidCount = 2;
        s.chips = {ChipModel::Mos6581, ChipModel::Mos8580, ChipModel::Mos6581};
        s.chipOrigins = {ModelOrigin::Tune, ModelOrigin::Tune, ModelOrigin::Tune};
        CHECK(emulatedAs(s) == "reSIDfp, resample \xC2\xB7 6581 + 8580 (from the tune) "
                               "\xC2\xB7 PAL (from the tune) \xC2\xB7 44.1 kHz");
    }
    SUBCASE("chips with their own reasons get one each")
    {
        s.sidCount = 3;
        s.chips = {ChipModel::Mos8580, ChipModel::Mos8580, ChipModel::Mos6581};
        s.chipOrigins = {ModelOrigin::Tune, ModelOrigin::Unknown, ModelOrigin::Tune};
        CHECK(emulatedAs(s) ==
              "reSIDfp, resample \xC2\xB7 8580 (from the tune) + 8580 (as SID 1; the tune says "
              "unknown) + 6581 (from the tune) \xC2\xB7 PAL (from the tune) \xC2\xB7 44.1 kHz");
    }
    SUBCASE("no rate, no rate part")
    {
        s.sampleRate = 0;
        CHECK(emulatedAs(s) ==
              "reSIDfp, resample \xC2\xB7 6581 (from the tune) \xC2\xB7 PAL (from the tune)");
    }
    SUBCASE("chips show their presets")
    {
        applyPreset(s.engine, Preset6581::R3Soasc);
        CHECK(emulatedAs(s) == "reSIDfp, resample \xC2\xB7 6581R3 (SOASC) (from the tune) "
                               "\xC2\xB7 PAL (from the tune) \xC2\xB7 44.1 kHz");
        // Each chip its own model's; an 8580 preset alone changes nothing for a 6581.
        s.engine.preset6581 = Preset6581::Custom;
        applyPreset(s.engine, Preset8580::R5Soasc);
        s.sidCount = 2;
        s.chips = {ChipModel::Mos6581, ChipModel::Mos8580, ChipModel::Mos6581};
        s.chipOrigins = {ModelOrigin::Forced, ModelOrigin::Forced, ModelOrigin::Forced};
        CHECK(emulatedAs(s) == "reSIDfp, resample \xC2\xB7 6581 custom + 8580R5 (SOASC) (forced) "
                               "\xC2\xB7 PAL (from the tune) \xC2\xB7 44.1 kHz");
    }
}

TEST_CASE("ui format: what plays, with the profile's reasons")
{
    auto tune = std::make_shared<TuneInfo>();
    tune->chips[0] = TuneInfo::Chip::Mos6581;
    tune->clock = TuneInfo::Clock::Unknown;
    PlayerSnapshot s;
    s.tune = tune;
    s.sidCount = 1;
    s.chips[0] = ChipModel::Mos6581;
    s.chipOrigins[0] = ModelOrigin::Forced; // a profile always sets the chip
    s.clock = ClockMode::Pal;
    s.clockOrigin = ModelOrigin::Unknown;
    s.sampleRate = 48000;
    s.engine.engine = Engine::ReSid;
    applyPreset(s.engine, Preset6581::R4Soasc);

    PlayingProfile profile;
    profile.id = "6bf9a649-0ee7-4561-a08f-94079cf2a893";
    profile.name = "My 6581";
    profile.source = ProfileSource::TuneChip;
    profile.clockSource = ClockSource::Preferred;

    // Nothing heard yet: the engine that will play.
    s.requestedEngine.engine = Engine::ReSidFp;
    CHECK(playingStatus(s, profile).line == "reSIDfp resample");
    CHECK(emulatedAs(s, profile).empty());

    s.tuneHeard = true;
    CHECK(emulatedAs(s, profile) ==
          "reSID, resample \xC2\xB7 6581R4 (SOASC) (the profile's) \xC2\xB7 PAL (default; the "
          "tune says unknown) \xC2\xB7 48 kHz");
    // Without a profile, the player's own reasons.
    CHECK(emulatedAs(s).find("(forced)") != std::string::npos);

    const PlayingStatus status = playingStatus(s, profile);
    CHECK(status.line == "My 6581 \xC2\xB7 6581R4 (SOASC) \xC2\xB7 PAL \xC2\xB7 reSID resample");
    CHECK(status.details.starts_with("Profile: My 6581, the default for 6581 tunes\n"));
    CHECK(status.details.find("Chip: 6581R4 (SOASC) (the profile's)\n") != std::string::npos);
    CHECK(status.details.find("Clock: PAL (default; the tune says unknown)\n") != std::string::npos);
    CHECK(status.details.find("Engine: reSID, resample\n") != std::string::npos);
    CHECK(status.details.find("C64 ROMs: none") != std::string::npos);
    CHECK(status.details.find("Comparing") == std::string::npos);

    profile.abEngine = Engine::ReSidFp;
    CHECK(playingStatus(s, profile).details.find("Comparing: playing with reSIDfp") !=
          std::string::npos);

    CHECK(clockSourceText(ClockSource::Profile, tune.get()) == "the profile's");
    CHECK(clockSourceText(ClockSource::Tune, tune.get()) == "from the tune");
    tune->clock = TuneInfo::Clock::Any;
    CHECK(clockSourceText(ClockSource::Preferred, tune.get()) == "default; the tune says PAL/NTSC");
    CHECK(profileSourceText(ProfileSource::UnknownChip, nullptr) == "the default for an unknown chip");
    tune->chips[0] = TuneInfo::Chip::Any;
    CHECK(profileSourceText(ProfileSource::UnknownChip, tune.get()) ==
          "the default for tunes that play on either chip");
    CHECK(profileSourceText(ProfileSource::PlaylistEntry, tune.get()) == "the playlist entry's");
}

TEST_CASE("ui format: a chip model with its preset, and a preset's values")
{
    EngineSettings settings;
    CHECK(chipWithPreset(settings, ChipModel::Mos6581) == "6581");
    CHECK(chipWithPreset(settings, ChipModel::Mos8580) == "8580");
    applyPreset(settings, Preset6581::R4Soasc);
    applyPreset(settings, Preset8580::Custom);
    CHECK(chipWithPreset(settings, ChipModel::Mos6581) == "6581R4 (SOASC)");
    CHECK(chipWithPreset(settings, ChipModel::Mos8580) == "8580 custom");

    const ChipValues r4 = chipPreset(Preset6581::R4Soasc)->values;
    CHECK(chipValuesText(r4, Engine::ReSidFp) == "curve 0.06, strong combined waveforms");
    CHECK(chipValuesText(r4, Engine::ReSid) == "bias -375 mV");
    CHECK(chipValuesText(chipPreset(Preset6581::R3Soasc)->values, Engine::ReSid) ==
          "bias +700 mV");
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
    settings.residBias8580 = -1500.0;
    settings.filter6581Curve = 0.7; // reSIDfp only: not shown
    settings.chip = ChipModel::Mos8580;
    settings.clock = ClockMode::Ntsc;
    settings.digiBoost = true;
    CHECK(engineSummary(settings) == "reSID interpolate fast, dither, filter on, 6581 bias 200 mV, "
                                     "8580 bias -1500 mV, chip 8580, clock NTSC, digi boost");

    settings.engine = Engine::ReSidFp;
    settings.filter = false;
    CHECK(engineSummary(settings) == "reSIDfp interpolate, filter off, 6581 curve 0.70, chip 8580, "
                                     "clock NTSC, digi boost");

    // Presets by name, then the values that differ from the defaults, for this engine.
    settings = EngineSettings{};
    applyPreset(settings, Preset6581::R4Soasc);
    applyPreset(settings, Preset8580::Custom);
    CHECK(engineSummary(settings) ==
          "reSIDfp resample, filter on, 6581R4 (SOASC), 8580 custom, 6581 curve 0.06, 6581 "
          "combined waveforms strong, chip Auto, clock Auto");
    settings.engine = Engine::ReSid;
    CHECK(engineSummary(settings) == "reSID resample, filter on, 6581R4 (SOASC), 8580 custom, "
                                     "6581 bias -375 mV, chip Auto, clock Auto");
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

TEST_CASE("ui format: where a length comes from")
{
    CHECK(lengthSourceText(LengthSource::Songlengths).find("Songlengths.md5") != std::string::npos);
    CHECK(lengthSourceText(LengthSource::Default).find("default") != std::string::npos);
    CHECK(lengthSourceText(LengthSource::None).empty());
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
    CHECK(controls.combinedWaveforms);
    CHECK_FALSE(controls.filterBias);
    CHECK_FALSE(controls.dither);
    CHECK_FALSE(controls.fastSampling);

    settings.engine = Engine::ReSid;
    controls = engineControls(settings, {});
    CHECK_FALSE(controls.filterCurves);
    CHECK_FALSE(controls.combinedWaveforms);
    CHECK(controls.filterBias);
    CHECK(controls.dither);
    CHECK(controls.fastSampling);

    // The same as the engines' own capabilities, so a new engine can't be half wired up.
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid}) {
        settings.engine = engine;
        controls = engineControls(settings, {});
        const EngineCaps caps = engineCaps(engine);
        CHECK(controls.filterCurves == caps.filterCurves);
        CHECK(controls.combinedWaveforms == caps.combinedWaveforms);
        CHECK(controls.filterBias == caps.bias);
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

TEST_CASE("ui engine controls: a slider that moved makes its chip Custom, drawing it doesn't")
{
    EngineSettings settings;
    applyPreset(settings, Preset6581::R2Soasc); // curve 0.37: no float holds it
    applyPreset(settings, Preset8580::R5Soasc);
    const EngineSettings preset = settings;

    // What the slider shows, handed back unmoved.
    CHECK_FALSE(applySliderValue(settings, ChipModel::Mos6581, &ChipValues::filterCurve,
                                 static_cast<float>(settings.filter6581Curve)));
    CHECK_FALSE(applySliderValue(settings, ChipModel::Mos8580, &ChipValues::residBias,
                                 static_cast<float>(settings.residBias8580)));
    CHECK(settings == preset);
    CHECK(settings.filter6581Curve == 0.37);

    // Moved: that model's preset is Custom, the other keeps its own.
    CHECK(applySliderValue(settings, ChipModel::Mos6581, &ChipValues::filterCurve, 0.4f));
    CHECK(settings.filter6581Curve == doctest::Approx(0.4));
    CHECK(settings.preset6581 == Preset6581::Custom);
    CHECK(settings.residBias6581 == 250.0);
    CHECK(settings.preset8580 == Preset8580::R5Soasc);

    CHECK(applySliderValue(settings, ChipModel::Mos8580, &ChipValues::residBias, -1000.0f));
    CHECK(settings.residBias8580 == -1000.0);
    CHECK(settings.preset8580 == Preset8580::Custom);
}

TEST_CASE("ui engine controls: A/B offers the other two engines, and the shortcut toggles")
{
    CHECK(compareEngines(Engine::ReSidFp) == std::array{Engine::ReSid, Engine::Lankila});
    CHECK(compareEngines(Engine::ReSid) == std::array{Engine::ReSidFp, Engine::Lankila});
    CHECK(compareEngines(Engine::Lankila) == std::array{Engine::ReSidFp, Engine::ReSid});
    for (const Engine engine : allEngines) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        const auto others = compareEngines(engine);
        CHECK(std::ranges::find(others, engine) == others.end());
        CHECK(others[0] != others[1]);
        // The shortcut: the first other engine, then back.
        CHECK(toggledCompare(engine, std::nullopt) == others[0]);
        CHECK_FALSE(toggledCompare(engine, others[1]).has_value());
    }
    // reSIDfp and reSID stay each other's first choice, as before Lankila.
    CHECK(toggledCompare(Engine::ReSidFp, std::nullopt) == Engine::ReSid);
    CHECK(toggledCompare(Engine::ReSid, std::nullopt) == Engine::ReSidFp);
}

TEST_CASE("ui engine controls: Lankila offers its own filter values and presets")
{
    EngineSettings settings;
    for (const Engine engine : allEngines) {
        settings.engine = engine;
        CHECK(engineControls(settings, {}).lankilaFilter == engineCaps(engine).lankilaFilter);
    }
    settings.engine = Engine::Lankila;
    const EngineControls controls = engineControls(settings, {});
    CHECK(controls.lankilaFilter);
    CHECK_FALSE(controls.filterCurves);
    CHECK_FALSE(controls.combinedWaveforms);
    CHECK_FALSE(controls.filterBias);
    CHECK_FALSE(controls.dither);
    CHECK_FALSE(controls.fastSampling);
}

template <typename Values>
void checkFields(std::span<const LankilaField<Values>> fields, const Values& defaults,
                 std::size_t expected)
{
    CHECK(fields.size() == expected);
    for (std::size_t i = 0; i < fields.size(); ++i) {
        const LankilaField<Values>& field = fields[i];
        CAPTURE(field.label);
        CHECK(!field.label.empty());
        CHECK(!field.iniName.empty());
        CHECK(!field.help.empty());
        CHECK(field.id[0] == '#');
        CHECK(field.range.min < field.range.max);
        // A field per value, none twice.
        for (std::size_t j = 0; j < i; ++j) {
            CHECK(fields[j].value != field.value);
            CHECK(fields[j].iniName != field.iniName);
        }
        const double value = defaults.*field.value;
        CHECK(value >= field.range.min);
        CHECK(value <= field.range.max);
    }
}

TEST_CASE("ui engine controls: every Lankila value has a field, with its range")
{
    checkFields(lankilaFields6581(), Lankila6581{}, 7);
    checkFields(lankilaFields8580(), Lankila8580{}, 2);
    CHECK(lankilaFields6581()[0].range.min == lankilaRanges6581.attenuation.min);
    CHECK(lankilaFields8580()[1].range.max == lankilaRanges8580.b.max);
}

// What the field shows, read back as ImGui reads it.
template <typename Values>
double shown(const LankilaField<Values>& field, double value)
{
    char text[64];
    // The fields' formats are literals in a table, as ImGui gets them.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    std::snprintf(text, sizeof(text), field.format, value);
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    return std::strtod(text, nullptr);
}

TEST_CASE("ui engine controls: the fields show every preset's values to 0.01 %")
{
    for (const LankilaPreset6581Info& preset : lankilaPresets6581()) {
        for (const LankilaField<Lankila6581>& field : lankilaFields6581()) {
            CAPTURE(preset.info.name);
            CAPTURE(field.label);
            const double value = preset.values.*field.value;
            CHECK(std::abs(shown(field, value) - value) <= 1e-4 * std::abs(value));
        }
    }
    for (const LankilaPreset8580Info& preset : lankilaPresets8580()) {
        for (const LankilaField<Lankila8580>& field : lankilaFields8580()) {
            CAPTURE(preset.info.name);
            CAPTURE(field.label);
            const double value = preset.values.*field.value;
            CHECK(std::abs(shown(field, value) - value) <= 1e-4 * std::abs(value));
        }
    }
}

TEST_CASE("ui engine controls: a typed Lankila value is clamped, and makes its model Custom")
{
    EngineSettings settings;
    const auto grue = lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488");
    const auto trurl = lankilaPresetFromKey(ChipModel::Mos8580, "trurl-8580r5-1489");
    REQUIRE(grue);
    REQUIRE(trurl);
    applyLankilaPreset(settings, ChipModel::Mos6581, *grue);
    applyLankilaPreset(settings, ChipModel::Mos8580, *trurl);
    const EngineSettings preset = settings;

    const auto field6581 = [](std::string_view ini) {
        const auto fields = lankilaFields6581();
        return *std::ranges::find(fields, ini, &LankilaField<Lankila6581>::iniName);
    };
    const auto field8580 = [](std::string_view ini) {
        const auto fields = lankilaFields8580();
        return *std::ranges::find(fields, ini, &LankilaField<Lankila8580>::iniName);
    };

    // The value it had, typed again: no edit.
    CHECK_FALSE(commitLankilaValue(settings, field6581("Type3Offset"), settings.lankila6581.offset));
    CHECK_FALSE(commitLankilaValue(settings, field8580("Type4K"), settings.lankila8580.k));
    // Not a number: ignored.
    CHECK_FALSE(commitLankilaValue(settings, field6581("Type3Steepness"), std::nan("")));
    CHECK(settings == preset);

    // A new value: that model is Custom, the other keeps its preset.
    CHECK(commitLankilaValue(settings, field6581("Type3Offset"), 2.0e8));
    CHECK(settings.lankila6581.offset == 2.0e8);
    CHECK(settings.lankilaPreset6581 == LankilaPreset::Custom);
    CHECK(settings.lankilaPreset8580 == *trurl);
    CHECK(settings.lankila6581.baseResistance == preset.lankila6581.baseResistance);

    // Out of range: clamped to its end, whichever way.
    CHECK(commitLankilaValue(settings, field6581("VoiceNonlinearity"), 0.5));
    CHECK(settings.lankila6581.voiceNonlinearity == lankilaRanges6581.voiceNonlinearity.min);
    CHECK(commitLankilaValue(settings, field6581("Type3BaseResistance"), 1e30));
    CHECK(settings.lankila6581.baseResistance == lankilaRanges6581.baseResistance.max);
    CHECK(commitLankilaValue(settings, field8580("Type4B"), -12.5)); // unstable below 0
    CHECK(settings.lankila8580.b == 0.0);
    CHECK(settings.lankilaPreset8580 == LankilaPreset::Custom);
    CHECK(commitLankilaValue(settings, field8580("Type4K"), INFINITY));
    CHECK(settings.lankila8580.k == lankilaRanges8580.k.max);
    std::string why;
    CHECK(isValid(settings, &why));

    // Clamped to what it already was: no edit.
    CHECK_FALSE(commitLankilaValue(settings, field8580("Type4B"), -1.0));

    // The preset again brings its values back.
    applyLankilaPreset(settings, ChipModel::Mos6581, *grue);
    applyLankilaPreset(settings, ChipModel::Mos8580, *trurl);
    CHECK(settings == preset);
}

TEST_CASE("ui engine controls: a Lankila field left untouched isn't an edit")
{
    // ImGui re-parses the shown, rounded text whenever a field is left (a click in and out,
    // Tab, Escape): that must keep the exact value and the preset.
    for (std::size_t i = 0; i < lankilaPresets6581().size(); ++i) {
        CAPTURE(lankilaPresets6581()[i].info.name);
        EngineSettings settings;
        applyLankilaPreset(settings, ChipModel::Mos6581, static_cast<LankilaPreset>(i));
        const EngineSettings before = settings;
        for (const LankilaField<Lankila6581>& field : lankilaFields6581()) {
            CAPTURE(field.label);
            const double value = settings.lankila6581.*field.value;
            CHECK_FALSE(commitLankilaValue(settings, field, shown(field, value)));
        }
        CHECK(settings == before);
    }
    for (std::size_t i = 0; i < lankilaPresets8580().size(); ++i) {
        CAPTURE(lankilaPresets8580()[i].info.name);
        EngineSettings settings;
        applyLankilaPreset(settings, ChipModel::Mos8580, static_cast<LankilaPreset>(i));
        const EngineSettings before = settings;
        for (const LankilaField<Lankila8580>& field : lankilaFields8580()) {
            CAPTURE(field.label);
            const double value = settings.lankila8580.*field.value;
            CHECK_FALSE(commitLankilaValue(settings, field, shown(field, value)));
        }
        CHECK(settings == before);
    }

    // A typed value the format rounds is kept as typed when its field is left again.
    EngineSettings settings;
    const auto fields = lankilaFields6581();
    const LankilaField<Lankila6581>& attenuation =
        *std::ranges::find(fields, "DistortionRate", &LankilaField<Lankila6581>::iniName);
    CHECK(commitLankilaValue(settings, attenuation, 0.555));
    CHECK(settings.lankila6581.attenuation == 0.555);
    CHECK_FALSE(commitLankilaValue(settings, attenuation, shown(attenuation, 0.555)));
    CHECK(settings.lankila6581.attenuation == 0.555);
}

TEST_CASE("ui engine controls: Lankila's presets group by who measured the chip")
{
    CHECK(lankilaContributor("6581R4AR 3488 (Grue)") == "Grue");
    CHECK(lankilaContributor("6581R3 3984-1 (Alankila)") == "Alankila");
    CHECK(lankilaContributor("6581 (KruLLo)") == "KruLLo");
    CHECK(lankilaContributor("Default").empty());
    CHECK(lankilaContributor("").empty());
    CHECK(lankilaContributor("(x").empty());

    // The ini's order keeps each contributor's presets together, so each group shows once.
    std::vector<std::string_view> groups;
    for (const LankilaPreset6581Info& preset : lankilaPresets6581()) {
        const std::string_view group = lankilaContributor(preset.info.name);
        if (groups.empty() || groups.back() != group) {
            CHECK(std::ranges::find(groups, group) == groups.end());
            groups.push_back(group);
        }
    }
    CHECK(groups.front().empty()); // Default, on its own
    CHECK(std::ranges::find(groups, "Grue") != groups.end());
    CHECK(groups.size() == 9);
}

TEST_CASE("ui format: Lankila's presets, values and cutoffs")
{
    EngineSettings settings;
    settings.engine = Engine::Lankila;
    // The SOASC presets mean nothing to Lankila.
    applyPreset(settings, Preset6581::R4Soasc);
    CHECK(chipWithPreset(settings, ChipModel::Mos6581) == "6581");
    CHECK(engineSummary(settings) == "Lankila resample, filter on, chip Auto, clock Auto");

    const auto grue = lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488");
    REQUIRE(grue);
    applyLankilaPreset(settings, ChipModel::Mos6581, *grue);
    CHECK(chipWithPreset(settings, ChipModel::Mos6581) == "6581R4AR 3488 (Grue)");
    CHECK(chipWithPreset(settings, ChipModel::Mos8580) == "8580");
    CHECK(lankilaValuesText(settings.lankila6581) ==
          "distortion 0.5 / 3.3e6, voice nonlinearity 0.96, Type3 1.45e6 / 1.75e8 / 1.0055 / "
          "10000");
    CHECK(lankilaValuesText(Lankila8580{}) == "Type4 k 5.5, b 20");
    CHECK(engineSummary(settings) ==
          "Lankila resample, filter on, 6581R4AR 3488 (Grue), chip Auto, clock Auto");

    // Hand-edited values are spelled out, since no name says what they are.
    Lankila8580 values;
    values.k = 6.0;
    editLankila8580(settings, values);
    CHECK(chipWithPreset(settings, ChipModel::Mos8580) == "8580 custom");
    CHECK(engineSummary(settings) ==
          "Lankila resample, filter on, 6581R4AR 3488 (Grue), 8580 custom (Type4 k 6, b 20), "
          "chip Auto, clock Auto");

    // Back on reSIDfp, the SOASC preset is what counts again.
    settings.engine = Engine::ReSidFp;
    CHECK(chipWithPreset(settings, ChipModel::Mos6581) == "6581R4 (SOASC)");
    CHECK(engineSummary(settings).find("Grue") == std::string::npos);

    // Every engine has text for every chip.
    for (const Engine engine : allEngines) {
        settings.engine = engine;
        CHECK(!engineSummary(settings).empty());
        CHECK(!chipWithPreset(settings, ChipModel::Mos8580).empty());
    }
}

TEST_CASE("ui format: compact numbers and cutoffs")
{
    CHECK(compactNumber(0.5) == "0.5");
    CHECK(compactNumber(3.3e6) == "3.3e6");
    CHECK(compactNumber(1.2e10) == "1.2e10");
    CHECK(compactNumber(1.0055) == "1.0055");
    CHECK(compactNumber(10000.0) == "10000");
    CHECK(compactNumber(1e-5) == "1e-5");
    CHECK(compactNumber(0.0) == "0");

    CHECK(cutoffText(249.4) == "249 Hz");
    CHECK(cutoffText(2842.0) == "2.84 kHz");
    CHECK(cutoffText(21'040.0) == "21.0 kHz");
    CHECK(cutoffText(std::nan("")) == "?");

    EngineSettings settings;
    // The 8580's line: 5.5 x FC + 20 Hz.
    CHECK(lankilaCutoffsText(settings, ChipModel::Mos8580) == "20 Hz, 5.65 kHz, 11.3 kHz");
    const std::string cutoffs = lankilaCutoffsText(settings, ChipModel::Mos6581);
    CHECK(std::count(cutoffs.begin(), cutoffs.end(), ',') == 2);
}

} // namespace
} // namespace flipsid::ui
