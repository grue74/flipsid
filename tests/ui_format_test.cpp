// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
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
#include <variant>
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

TEST_CASE("ui format: a playlist's length, from its biggest unit down to seconds (#348)")
{
    constexpr std::uint64_t s = 1000;
    constexpr std::uint64_t day = 24 * 60 * 60 * s;
    CHECK(formatDuration(0) == "0 s");
    CHECK(formatDuration(999) == "0 s");
    CHECK(formatDuration(59 * s) == "59 s");
    CHECK(formatDuration(60 * s) == "1 min 0 s");
    CHECK(formatDuration(13 * 60 * s + 5 * s) == "13 min 5 s");
    CHECK(formatDuration(3600 * s) == "1 h 0 min 0 s");
    CHECK(formatDuration(3600 * s + 5 * s) == "1 h 0 min 5 s");
    CHECK(formatDuration(day + 2 * 3600 * s + 13 * 60 * s + 5 * s) == "1 d 2 h 13 min 5 s");
    // A month is 30 days, a year 365.
    CHECK(formatDuration(30 * day) == "1 mo 0 d 0 h 0 min 0 s");
    CHECK(formatDuration(29 * day) == "29 d 0 h 0 min 0 s");
    CHECK(formatDuration(365 * day + 31 * day + s) == "1 y 1 mo 1 d 0 h 0 min 1 s");
    CHECK(formatDuration(3 * 365 * day) == "3 y 0 mo 0 d 0 h 0 min 0 s");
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
        s.engine.sound = defaultSound(Engine::ReSid);
        s.engine.sound.sampling = Sampling::Interpolate;
        std::get<ReSidSettings>(s.engine.sound.values).fastSampling = true;
        s.engine.sound.filter = false;
        s.engine.sound.digiBoost = true;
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
        s.engine.sound.digiBoost = true; // no 8580 plays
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
        auto& fp = std::get<ReSidFpSettings>(s.engine.sound.values);
        applyPreset(fp, Preset6581::R3Soasc);
        CHECK(emulatedAs(s) == "reSIDfp, resample \xC2\xB7 6581R3 (SOASC) (from the tune) "
                               "\xC2\xB7 PAL (from the tune) \xC2\xB7 44.1 kHz");
        // Each chip its own model's; an 8580 preset alone changes nothing for a 6581.
        fp.preset6581 = Preset6581::Custom;
        applyPreset(fp, Preset8580::R5Soasc);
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
    s.engine.sound = defaultSound(Engine::ReSid);
    applyPreset(std::get<ReSidSettings>(s.engine.sound.values), Preset6581::R4Soasc);

    PlayingProfile profile;
    profile.id = "6bf9a649-0ee7-4561-a08f-94079cf2a893";
    profile.name = "My 6581";
    profile.source = ProfileSource::TuneChip;
    profile.clockSource = ClockSource::Preferred;

    // Nothing heard yet: no tune says which profile, and so which engine.
    s.requestedEngine.sound = defaultSound(Engine::ReSidFp);
    CHECK(playingStatus(s, profile).line == "Emulation");
    CHECK(emulatedAs(s, profile).empty());

    s.tuneHeard = true;
    CHECK(emulatedAs(s, profile) ==
          "reSID, resample \xC2\xB7 6581R4 (SOASC) (the profile's) \xC2\xB7 PAL (default; the "
          "tune says unknown) \xC2\xB7 48 kHz");
    // Without a profile, the player's own reasons.
    CHECK(emulatedAs(s).find("(forced)") != std::string::npos);

    const PlayingStatus status = playingStatus(s, profile);
    // The line is the profile's name alone (#333); the rest is the tooltip's.
    CHECK(status.line == "My 6581");
    CHECK(status.details.starts_with("Profile: My 6581, the default for 6581 tunes\n"));
    CHECK(status.details.find("Chip: 6581R4 (SOASC) (the profile's)\n") != std::string::npos);
    CHECK(status.details.find("Clock: PAL (default; the tune says unknown)\n") != std::string::npos);
    CHECK(status.details.find("Engine: reSID, resample\n") != std::string::npos);
    CHECK(status.details.find("C64 ROMs: none") != std::string::npos);
    CHECK(status.details.find("Comparing") == std::string::npos);

    // A draft plays: said in the line and the details.
    profile.modified = true;
    CHECK(playingStatus(s, profile).line == "My 6581 (modified)");
    CHECK(playingStatus(s, profile).details.starts_with(
        "Profile: My 6581 (modified, not saved), the default for 6581 tunes\n"));
    profile.modified = false;

    // Comparing: the compared profile is what's heard.
    profile.comparingId = "3a3403c9-1a2a-47dc-a7a5-c9ded24f207f";
    profile.comparingName = "reSIDfp \xC2\xB7 SOASC 6581R3";
    const PlayingStatus comparing = playingStatus(s, profile);
    CHECK(comparing.line == "reSIDfp \xC2\xB7 SOASC 6581R3");
    CHECK(comparing.details.starts_with(
        "Profile: reSIDfp \xC2\xB7 SOASC 6581R3, compared with \"My 6581\"\n"));
    CHECK(comparing.details.find("Comparing: playing \"reSIDfp \xC2\xB7 SOASC 6581R3\" instead "
                                 "of \"My 6581\"") != std::string::npos);

    // Without a profile the engine stands in.
    CHECK(playingStatus(s, PlayingProfile{}).line == "reSID resample");

    CHECK(clockSourceText(ClockSource::Forced, tune.get()) == "forced (Defaults)");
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
    SidSound sound;
    CHECK(chipWithPreset(sound, ChipModel::Mos6581) == "6581");
    CHECK(chipWithPreset(sound, ChipModel::Mos8580) == "8580");
    auto& fp = std::get<ReSidFpSettings>(sound.values);
    applyPreset(fp, Preset6581::R4Soasc);
    applyPreset(fp, Preset8580::Custom);
    CHECK(chipWithPreset(sound, ChipModel::Mos6581) == "6581R4 (SOASC)");
    CHECK(chipWithPreset(sound, ChipModel::Mos8580) == "8580 custom");

    const SoascValues& r4 = chipPreset(Preset6581::R4Soasc)->values;
    CHECK(chipValuesText(r4.residFp) == "curve 0.06, strong combined waveforms");
    CHECK(chipValuesText(r4.resid) == "bias -375 mV");
    CHECK(chipValuesText(chipPreset(Preset6581::R3Soasc)->values.resid) == "bias +700 mV");
}

TEST_CASE("ui format: engine summaries show the sound's engine and what isn't its default")
{
    EngineSettings settings;
    CHECK(engineSummary(settings) == "reSIDfp resample, filter on, chip Auto, clock Auto");

    settings.sound = defaultSound(Engine::ReSid);
    settings.sound.sampling = Sampling::Interpolate;
    auto& resid = std::get<ReSidSettings>(settings.sound.values);
    resid.fastSampling = true;
    resid.dither = true;
    editChip(resid, ChipModel::Mos6581, ReSidChip{.bias = 200.0});
    editChip(resid, ChipModel::Mos8580, ReSidChip{.bias = -1500.0});
    settings.clock = ClockMode::Ntsc;
    settings.sound.digiBoost = true;
    CHECK(engineSummary(settings) ==
          "reSID interpolate fast, dither, filter on, 6581 custom, 6581 bias 200 mV, 8580 custom, "
          "8580 bias -1500 mV, chip Auto, clock NTSC, digi boost");
    // A forced chip: only that model's, as a profile plays it.
    settings.chip = ChipModel::Mos8580;
    CHECK(engineSummary(settings) == "reSID interpolate fast, dither, filter on, 8580 custom, "
                                     "8580 bias -1500 mV, chip 8580, clock NTSC, digi boost");
    settings.chip = ChipModel::Mos6581;
    settings.stereo = false;
    CHECK(engineSummary(settings) == "reSID interpolate fast, dither, filter on, 6581 custom, "
                                     "6581 bias 200 mV, chip 6581, clock NTSC, mono");

    // Presets by name, then the values that differ from the defaults.
    settings = EngineSettings{};
    applyPreset(std::get<ReSidFpSettings>(settings.sound.values), Preset6581::R4Soasc);
    CHECK(engineSummary(settings) ==
          "reSIDfp resample, filter on, 6581R4 (SOASC), 6581 curve 0.06, 6581 combined waveforms "
          "strong, chip Auto, clock Auto");

    // A profile's sound, for the log.
    CHECK(soundSummary(settings.sound, ChipModel::Mos8580) == "reSIDfp resample, filter on");
    settings.sound.digiBoost = true;
    CHECK(soundSummary(settings.sound, ChipModel::Mos8580) ==
          "reSIDfp resample, filter on, digi boost");
    CHECK(soundSummary(settings.sound, ChipModel::Mos6581) ==
          "reSIDfp resample, filter on, 6581R4 (SOASC), 6581 curve 0.06, 6581 combined waveforms "
          "strong");

    // Values no preset names, only when changed; the 6581 offset only where there's a 6581.
    std::get<ReSidFpSettings>(settings.sound.values).experimental = {
        .dacLeakage = 0.5, .offset6581 = 0.25, .dcbRes = 0.0};
    CHECK(soundSummary(settings.sound, ChipModel::Mos8580) ==
          "reSIDfp resample, filter on, DAC leakage 0.50, digi boost");
    std::get<ReSidFpSettings>(settings.sound.values).experimental.dcbRes = 1.0;
    CHECK(soundSummary(settings.sound, ChipModel::Mos6581) ==
          "reSIDfp resample, filter on, 6581R4 (SOASC), 6581 curve 0.06, 6581 combined waveforms "
          "strong, DAC leakage 0.50, 6581 offset 0.25, DC blocker 1.00");
    SidSound residSound = defaultSound(Engine::ReSid);
    std::get<ReSidSettings>(residSound.values).passband = 15000.0;
    std::get<ReSidSettings>(residSound.values).resamplerGain = 92.0;
    CHECK(soundSummary(residSound, ChipModel::Mos6581) ==
          "reSID resample, passband 15000 Hz, resampler gain 92%, filter on");
    std::get<ReSidSettings>(residSound.values).externalFilter = false;
    CHECK(soundSummary(residSound, ChipModel::Mos6581) ==
          "reSID resample, passband 15000 Hz, resampler gain 92%, no external filter, filter on");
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

TEST_CASE("ui format: volume as 0-100 % by the square law (#452)")
{
    CHECK(percentFromGain(1.0f) == 100);
    CHECK(percentFromGain(0.0f) == 0);
    CHECK(percentFromGain(-1.0f) == 0);
    CHECK(percentFromGain(std::nanf("")) == 0);
    CHECK(percentFromGain(4.0f) == 100); // no boost
    CHECK(percentFromGain(0.25f) == 50);
    CHECK(gainFromPercent(100) == doctest::Approx(1.0f));
    CHECK(gainFromPercent(0) == doctest::Approx(0.0f));
    CHECK(gainFromPercent(50) == doctest::Approx(0.25f));
    CHECK(gainFromPercent(150) == doctest::Approx(1.0f));
    // 50 % is about -12 dB, about half as loud; 70 % about -6 dB.
    CHECK(dbFromGain(gainFromPercent(50)) == doctest::Approx(-12.04f).epsilon(0.001));
    CHECK(dbFromGain(gainFromPercent(71)) == doctest::Approx(-5.95f).epsilon(0.01));
    for (int p = 0; p <= 100; ++p) {
        CHECK(percentFromGain(gainFromPercent(p)) == p);
    }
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
    EngineControls controls = engineControls(defaultSound(Engine::ReSidFp));
    CHECK(controls.filterCurves);
    CHECK(controls.combinedWaveforms);
    CHECK_FALSE(controls.filterBias);
    CHECK_FALSE(controls.dither);
    CHECK_FALSE(controls.fastSampling);
    CHECK_FALSE(controls.lankilaFilter);

    controls = engineControls(defaultSound(Engine::ReSid));
    CHECK_FALSE(controls.filterCurves);
    CHECK_FALSE(controls.combinedWaveforms);
    CHECK(controls.filterBias);
    CHECK(controls.dither);
    CHECK(controls.fastSampling);

    controls = engineControls(defaultSound(Engine::Lankila));
    CHECK(controls.lankilaFilter);
    CHECK_FALSE(controls.filterCurves);
    CHECK_FALSE(controls.filterBias);

    // The same as the engines' own capabilities, so a new engine can't be half wired up.
    for (const Engine engine : allEngines) {
        controls = engineControls(defaultSound(engine));
        const EngineCaps caps = engineCaps(engine);
        CHECK(controls.filterCurves == caps.filterCurves);
        CHECK(controls.combinedWaveforms == caps.combinedWaveforms);
        CHECK(controls.filterBias == caps.bias);
        CHECK(controls.dither == caps.dither);
        CHECK(controls.fastSampling == caps.fastSampling);
        CHECK(controls.lankilaFilter == caps.lankilaFilter);
        CHECK(controls.experimental == caps.experimental);
        CHECK(controls.resampler == caps.resampler);
        CHECK(controls.externalFilter == caps.externalFilter);
    }
    // One Experimental section for each engine that has such values: not Lankila (yet).
    CHECK(engineControls(defaultSound(Engine::ReSidFp)).experimental);
    CHECK(engineControls(defaultSound(Engine::ReSid)).experimental);
    CHECK_FALSE(engineControls(defaultSound(Engine::Lankila)).experimental);
    CHECK(engineControls(defaultSound(Engine::ReSid)).resampler);
    CHECK(engineControls(defaultSound(Engine::ReSid)).externalFilter);
}

TEST_CASE("ui engine controls: the resampler's settings need Resample")
{
    SidSound sound = defaultSound(Engine::ReSid);
    CHECK(engineControls(sound).resampleTuning);
    std::get<ReSidSettings>(sound.values).fastSampling = true; // FASTMEM resamples too
    CHECK(engineControls(sound).resampleTuning);
    sound.sampling = Sampling::Interpolate;
    CHECK_FALSE(engineControls(sound).resampleTuning);
}

TEST_CASE("ui engine controls: a slider for a value no preset names")
{
    double gain = 97.0;
    CHECK_FALSE(applySliderValue(gain, 97.0f));
    double leakage = 0.37; // no float holds it: drawing it mustn't change it
    CHECK_FALSE(applySliderValue(leakage, static_cast<float>(leakage)));
    CHECK(leakage == 0.37);
    CHECK(applySliderValue(leakage, 0.5f));
    CHECK(leakage == 0.5);
}

TEST_CASE("ui engine controls: filter tuning needs the filter")
{
    SidSound sound;
    CHECK(engineControls(sound).filterTuning);
    sound.filter = false;
    CHECK_FALSE(engineControls(sound).filterTuning);
}

TEST_CASE("ui engine controls: a slider that moved makes its chip Custom, drawing it doesn't")
{
    ReSidFpSettings fp;
    applyPreset(fp, Preset6581::R2Soasc); // curve 0.37: no float holds it
    const ReSidFpSettings fpPreset = fp;
    ReSidSettings resid;
    applyPreset(resid, Preset8580::R5Soasc);
    const ReSidSettings residPreset = resid;

    // What the slider shows, handed back unmoved.
    CHECK_FALSE(applySliderValue(fp, ChipModel::Mos6581, &ReSidFpChip::filterCurve,
                                 static_cast<float>(fp.mos6581.filterCurve)));
    CHECK_FALSE(applySliderValue(resid, ChipModel::Mos8580, &ReSidChip::bias,
                                 static_cast<float>(resid.mos8580.bias)));
    CHECK(fp == fpPreset);
    CHECK(resid == residPreset);

    // Moved: that model's preset is Custom, the other keeps its own.
    CHECK(applySliderValue(fp, ChipModel::Mos6581, &ReSidFpChip::filterCurve, 0.4f));
    CHECK(fp.mos6581.filterCurve == doctest::Approx(0.4));
    CHECK(fp.preset6581 == Preset6581::Custom);
    CHECK(fp.preset8580 == Preset8580::Default);

    CHECK(applySliderValue(resid, ChipModel::Mos8580, &ReSidChip::bias, -1000.0f));
    CHECK(resid.mos8580.bias == -1000.0);
    CHECK(resid.preset8580 == Preset8580::Custom);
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
    LankilaSettings settings;
    const auto grue = lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488");
    const auto trurl = lankilaPresetFromKey(ChipModel::Mos8580, "trurl-8580r5-1489");
    REQUIRE(grue);
    REQUIRE(trurl);
    applyLankilaPreset(settings, ChipModel::Mos6581, *grue);
    applyLankilaPreset(settings, ChipModel::Mos8580, *trurl);
    const LankilaSettings preset = settings;

    const auto field6581 = [](std::string_view ini) {
        const auto fields = lankilaFields6581();
        return *std::ranges::find(fields, ini, &LankilaField<Lankila6581>::iniName);
    };
    const auto field8580 = [](std::string_view ini) {
        const auto fields = lankilaFields8580();
        return *std::ranges::find(fields, ini, &LankilaField<Lankila8580>::iniName);
    };

    // The value it had, typed again: no edit.
    CHECK_FALSE(commitLankilaValue(settings, field6581("Type3Offset"), settings.mos6581.offset));
    CHECK_FALSE(commitLankilaValue(settings, field8580("Type4K"), settings.mos8580.k));
    // Not a number: ignored.
    CHECK_FALSE(commitLankilaValue(settings, field6581("Type3Steepness"), std::nan("")));
    CHECK(settings == preset);

    // A new value: that model is Custom, the other keeps its preset.
    CHECK(commitLankilaValue(settings, field6581("Type3Offset"), 2.0e8));
    CHECK(settings.mos6581.offset == 2.0e8);
    CHECK(settings.preset6581 == LankilaPreset::Custom);
    CHECK(settings.preset8580 == *trurl);
    CHECK(settings.mos6581.baseResistance == preset.mos6581.baseResistance);

    // Out of range: clamped to its end, whichever way.
    CHECK(commitLankilaValue(settings, field6581("VoiceNonlinearity"), 0.5));
    CHECK(settings.mos6581.voiceNonlinearity == lankilaRanges6581.voiceNonlinearity.min);
    CHECK(commitLankilaValue(settings, field6581("Type3BaseResistance"), 1e30));
    CHECK(settings.mos6581.baseResistance == lankilaRanges6581.baseResistance.max);
    CHECK(commitLankilaValue(settings, field8580("Type4B"), -12.5)); // unstable below 0
    CHECK(settings.mos8580.b == 0.0);
    CHECK(settings.preset8580 == LankilaPreset::Custom);
    CHECK(commitLankilaValue(settings, field8580("Type4K"), INFINITY));
    CHECK(settings.mos8580.k == lankilaRanges8580.k.max);
    SidSound sound;
    sound.values = settings;
    std::string why;
    CHECK(isValid(sound, &why));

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
        LankilaSettings settings;
        applyLankilaPreset(settings, ChipModel::Mos6581, static_cast<LankilaPreset>(i));
        const LankilaSettings before = settings;
        for (const LankilaField<Lankila6581>& field : lankilaFields6581()) {
            CAPTURE(field.label);
            const double value = settings.mos6581.*field.value;
            CHECK_FALSE(commitLankilaValue(settings, field, shown(field, value)));
        }
        CHECK(settings == before);
    }
    for (std::size_t i = 0; i < lankilaPresets8580().size(); ++i) {
        CAPTURE(lankilaPresets8580()[i].info.name);
        LankilaSettings settings;
        applyLankilaPreset(settings, ChipModel::Mos8580, static_cast<LankilaPreset>(i));
        const LankilaSettings before = settings;
        for (const LankilaField<Lankila8580>& field : lankilaFields8580()) {
            CAPTURE(field.label);
            const double value = settings.mos8580.*field.value;
            CHECK_FALSE(commitLankilaValue(settings, field, shown(field, value)));
        }
        CHECK(settings == before);
    }

    // A typed value the format rounds is kept as typed when its field is left again.
    LankilaSettings settings;
    const auto fields = lankilaFields6581();
    const LankilaField<Lankila6581>& attenuation =
        *std::ranges::find(fields, "DistortionRate", &LankilaField<Lankila6581>::iniName);
    CHECK(commitLankilaValue(settings, attenuation, 0.555));
    CHECK(settings.mos6581.attenuation == 0.555);
    CHECK_FALSE(commitLankilaValue(settings, attenuation, shown(attenuation, 0.555)));
    CHECK(settings.mos6581.attenuation == 0.555);
}

TEST_CASE("ui format: an Ultimate's status bar item: its name, and its state when it doesn't play")
{
    const char* setting = "Which of its SIDs play is the device's own setting. Click for the "
                          "Output panel.";
    StatusItem item = ultimateStatusItem("U64 Elite", "Playing", "", 1);
    CHECK(item.text == "U64 Elite");
    CHECK(item.tooltip == std::string("Plays the tune itself.\n") + setting);
    item = ultimateStatusItem("U64 Elite", "Playing", "", 3);
    CHECK(item.text == "U64 Elite");
    CHECK(item.tooltip == std::string("Plays the tune's 3 SIDs itself.\n") + setting);

    // Active with nothing sent: the name alone.
    for (const char* state : {"", "Idle", "Inactive"}) {
        item = ultimateStatusItem("U64 Elite", state, "", 0);
        CHECK(item.text == "U64 Elite");
        CHECK(item.tooltip == std::string("No tune was sent to it yet.\n") + setting);
    }
    CHECK(ultimateStatusItem("U64 Elite", "Sending", "", 1).text == "U64 Elite: sending");
    CHECK(ultimateStatusItem("U64 Elite", "Sending", "", 1).tooltip == setting);
    CHECK(ultimateStatusItem("U64 Elite", "Checking", "", 1).text == "U64 Elite: checking");
    item = ultimateStatusItem("Party C64", "Failed", "connection refused", 1);
    CHECK(item.text == "Party C64: failed");
    CHECK(item.tooltip == std::string("connection refused\n") + setting);
    item = ultimateStatusItem("Party C64", "Skipped", "the tune ends past $FFFF", 1);
    CHECK(item.text == "Party C64: skipped");
    CHECK(item.tooltip.starts_with("the tune ends past $FFFF\n"));
}

TEST_CASE("ui format: Lankila's presets, values and cutoffs")
{
    EngineSettings settings;
    settings.sound = defaultSound(Engine::Lankila);
    auto& lankila = std::get<LankilaSettings>(settings.sound.values);
    CHECK(chipWithPreset(settings.sound, ChipModel::Mos6581) == "6581");
    CHECK(engineSummary(settings) == "Lankila resample, filter on, chip Auto, clock Auto");

    const auto grue = lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488");
    REQUIRE(grue);
    applyLankilaPreset(lankila, ChipModel::Mos6581, *grue);
    CHECK(chipWithPreset(settings.sound, ChipModel::Mos6581) == "6581R4AR 3488 (Grue)");
    CHECK(chipWithPreset(settings.sound, ChipModel::Mos8580) == "8580");
    CHECK(lankilaValuesText(lankila.mos6581) ==
          "distortion 0.5 / 3.3e6, voice nonlinearity 0.96, Type3 1.45e6 / 1.75e8 / 1.0055 / "
          "10000");
    CHECK(lankilaValuesText(Lankila8580{}) == "Type4 k 5.5, b 20");
    CHECK(engineSummary(settings) ==
          "Lankila resample, filter on, 6581R4AR 3488 (Grue), chip Auto, clock Auto");

    // Hand-edited values are spelled out, since no name says what they are.
    Lankila8580 values;
    values.k = 6.0;
    editLankila8580(lankila, values);
    CHECK(chipWithPreset(settings.sound, ChipModel::Mos8580) == "8580 custom");
    CHECK(engineSummary(settings) ==
          "Lankila resample, filter on, 6581R4AR 3488 (Grue), 8580 custom (Type4 k 6, b 20), "
          "chip Auto, clock Auto");

    // Every engine has text for every chip.
    for (const Engine engine : allEngines) {
        settings.sound = defaultSound(engine);
        CHECK(!engineSummary(settings).empty());
        CHECK(!chipWithPreset(settings.sound, ChipModel::Mos8580).empty());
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

    const LankilaSettings settings;
    // The 8580's line: 5.5 x FC + 20 Hz.
    CHECK(lankilaCutoffsText(settings, ChipModel::Mos8580) == "20 Hz, 5.65 kHz, 11.3 kHz");
    // The 6581's at the builder's defaults, with the attenuation's square root.
    CHECK(lankilaCutoffsText(settings, ChipModel::Mos6581) == "176 Hz, 793 Hz, 14.8 kHz");
}

} // namespace
} // namespace flipsid::ui
