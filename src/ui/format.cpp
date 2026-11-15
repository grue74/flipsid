// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/format.h>

#include <flipsid/engines/lankila_presets.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace flipsid::ui {
namespace {

std::string_view trim(std::string_view text)
{
    const auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (!text.empty() && isSpace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && isSpace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

// Digits only, at most nine of them (plenty for any time, and no overflow).
std::optional<std::uint64_t> parseNumber(std::string_view text)
{
    if (text.empty() || text.size() > 9) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        value = value * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return value;
}

std::string joinChips(std::uint32_t count, const auto& chipAt)
{
    std::string text;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (i > 0) {
            text += " + ";
        }
        text += chipAt(i);
    }
    return text;
}

} // namespace

std::string formatTime(std::uint64_t ms)
{
    const std::uint64_t seconds = ms / 1000;
    char text[32];
    std::snprintf(text, sizeof(text), "%llu:%02u", static_cast<unsigned long long>(seconds / 60),
                  static_cast<unsigned>(seconds % 60));
    return text;
}

std::string formatDuration(std::uint64_t ms)
{
    struct Unit {
        std::uint64_t seconds;
        const char* name;
    };
    constexpr std::uint64_t day = 24 * 60 * 60;
    constexpr Unit units[] = {{365 * day, "y"}, {30 * day, "mo"}, {day, "d"}, {60 * 60, "h"}, {60, "min"}, {1, "s"}};
    std::uint64_t left = ms / 1000;
    std::string text;
    for (const Unit& unit : units) {
        const std::uint64_t count = left / unit.seconds;
        left %= unit.seconds;
        // From the first unit that has any, every smaller one, zeros too; seconds always.
        if (!text.empty() || count != 0 || unit.seconds == 1) {
            if (!text.empty()) {
                text += ' ';
            }
            text += std::to_string(count) + ' ' + unit.name;
        }
    }
    return text;
}

std::optional<std::uint64_t> parseTime(std::string_view text)
{
    text = trim(text);
    if (text.empty()) {
        return std::nullopt;
    }

    std::uint64_t fractionMs = 0;
    if (const auto dot = text.find_first_of(".,"); dot != std::string_view::npos) {
        const std::string_view fraction = text.substr(dot + 1);
        if (fraction.empty() || fraction.size() > 3) {
            return std::nullopt;
        }
        const auto digits = parseNumber(fraction);
        if (!digits) {
            return std::nullopt;
        }
        fractionMs = *digits;
        for (std::size_t i = fraction.size(); i < 3; ++i) {
            fractionMs *= 10;
        }
        text = text.substr(0, dot);
    }

    std::uint64_t fields[3] = {};
    std::size_t count = 0;
    while (true) {
        if (count == 3) {
            return std::nullopt;
        }
        const auto colon = text.find(':');
        const auto value = parseNumber(text.substr(0, colon));
        if (!value) {
            return std::nullopt;
        }
        // Everything after the first field is minutes or seconds of a larger unit.
        if (count > 0 && *value >= 60) {
            return std::nullopt;
        }
        fields[count++] = *value;
        if (colon == std::string_view::npos) {
            break;
        }
        text = text.substr(colon + 1);
    }

    std::uint64_t seconds = 0;
    for (std::size_t i = 0; i < count; ++i) {
        seconds = seconds * 60 + fields[i];
    }
    return seconds * 1000 + fractionMs;
}

std::string shortFormatName(const TuneInfo& tune)
{
    const std::string_view format = tune.format;
    const bool psid = format.find("(PSID)") != std::string_view::npos;
    const bool rsid = format.find("(RSID)") != std::string_view::npos;
    if (psid || rsid) {
        std::string name = psid ? "PSID" : "RSID";
        if (tune.formatVersion > 0) {
            name += " v" + std::to_string(tune.formatVersion);
        }
        return name;
    }
    // libsidplayfp's descriptions end in the short name: "C64 Sidplayer format (MUS)".
    const auto open = format.rfind('(');
    const auto close = format.rfind(')');
    if (open != std::string_view::npos && close != std::string_view::npos && close > open + 1) {
        return std::string(format.substr(open + 1, close - open - 1));
    }
    return format.empty() ? std::string("unknown") : std::string(format);
}

std::string_view chipName(TuneInfo::Chip chip)
{
    switch (chip) {
    case TuneInfo::Chip::Mos6581:
        return "6581";
    case TuneInfo::Chip::Mos8580:
        return "8580";
    case TuneInfo::Chip::Any:
        return "either";
    case TuneInfo::Chip::Unknown:
        break;
    }
    return "unknown";
}

std::string_view chipName(ChipModel chip)
{
    switch (chip) {
    case ChipModel::Auto:
        return "Auto";
    case ChipModel::Mos6581:
        return "6581";
    case ChipModel::Mos8580:
        return "8580";
    }
    return "?";
}

std::string_view clockName(TuneInfo::Clock clock)
{
    switch (clock) {
    case TuneInfo::Clock::Pal:
        return "PAL";
    case TuneInfo::Clock::Ntsc:
        return "NTSC";
    case TuneInfo::Clock::Any:
        return "PAL/NTSC";
    case TuneInfo::Clock::Unknown:
        break;
    }
    return "unknown";
}

std::string_view clockName(ClockMode clock)
{
    switch (clock) {
    case ClockMode::Auto:
        return "Auto";
    case ClockMode::Pal:
        return "PAL";
    case ClockMode::Ntsc:
        return "NTSC";
    }
    return "?";
}

std::string_view samplingName(Sampling sampling)
{
    return sampling == Sampling::Interpolate ? "interpolate" : "resample";
}

std::string_view stateName(PlayState state)
{
    switch (state) {
    case PlayState::Empty:
        return "Nothing loaded";
    case PlayState::Playing:
        return "Playing";
    case PlayState::Paused:
        return "Paused";
    case PlayState::Stopped:
        return "Stopped";
    }
    return "?";
}

namespace {

// The sound's engine, options, and presets and values for `model` (both for Auto) that
// aren't the defaults: everything of engineSummary() but the chip, clock and digi boost.
std::string soundPart(const SidSound& sound, ChipModel model)
{
    std::string text(engineName(sound.engine()));
    text += ' ';
    text += samplingName(sound.sampling);
    const auto* resid = std::get_if<ReSidSettings>(&sound.values);
    if (resid != nullptr && resid->fastSampling) {
        text += " fast";
    }
    if (resid != nullptr && resid->dither) {
        text += ", dither";
    }
    char number[64];
    if (resid != nullptr && resid->passband != ReSidSettings{}.passband) {
        std::snprintf(number, sizeof(number), ", passband %.0f Hz", resid->passband);
        text += number;
    }
    if (resid != nullptr && resid->resamplerGain != ReSidSettings{}.resamplerGain) {
        std::snprintf(number, sizeof(number), ", resampler gain %g%%", resid->resamplerGain);
        text += number;
    }
    if (resid != nullptr && !resid->externalFilter) {
        text += ", no external filter";
    }
    text += sound.filter ? ", filter on" : ", filter off";
    std::vector<ChipModel> models;
    if (model != ChipModel::Mos8580) {
        models.push_back(ChipModel::Mos6581);
    }
    if (model != ChipModel::Mos6581) {
        models.push_back(ChipModel::Mos8580);
    }
    for (const ChipModel half : models) {
        const std::string_view name = chipName(half);
        const bool is8580 = half == ChipModel::Mos8580;
        // A preset names its values; hand-edited Lankila ones are spelled out, since no
        // name does.
        if (presetKey(sound, half) != "default") {
            text += ", " + chipWithPreset(sound, half);
        }
        if (const auto* l = std::get_if<LankilaSettings>(&sound.values)) {
            if ((is8580 ? l->preset8580 : l->preset6581) == LankilaPreset::Custom) {
                text += " (" + (is8580 ? lankilaValuesText(l->mos8580) : lankilaValuesText(l->mos6581)) +
                        ")";
            }
        } else if (const auto* v = std::get_if<ReSidFpSettings>(&sound.values)) {
            const ReSidFpChip& chip = chipValues(*v, half);
            if (chip.filterCurve != ReSidFpChip{}.filterCurve) {
                std::snprintf(number, sizeof(number), ", %.*s curve %.2f",
                              static_cast<int>(name.size()), name.data(), chip.filterCurve);
                text += number;
            }
            if (chip.combinedWaveforms != ReSidFpChip{}.combinedWaveforms) {
                text += ", " + std::string(name) + " combined waveforms ";
                text += combinedWaveformsName(chip.combinedWaveforms);
            }
        } else if (resid != nullptr) {
            const double bias = chipValues(*resid, half).bias;
            if (bias != 0.0) {
                std::snprintf(number, sizeof(number), ", %.*s bias %.0f mV",
                              static_cast<int>(name.size()), name.data(), bias);
                text += number;
            }
        }
    }
    if (const auto* v = std::get_if<ReSidFpSettings>(&sound.values)) {
        const ReSidFpExperimental& x = v->experimental;
        const ReSidFpExperimental d;
        if (x.dacLeakage != d.dacLeakage) {
            std::snprintf(number, sizeof(number), ", DAC leakage %.2f", x.dacLeakage);
            text += number;
        }
        if (model != ChipModel::Mos8580 && x.offset6581 != d.offset6581) {
            std::snprintf(number, sizeof(number), ", 6581 offset %.2f", x.offset6581);
            text += number;
        }
        if (x.dcbRes != d.dcbRes) {
            std::snprintf(number, sizeof(number), ", DC blocker %.2f", x.dcbRes);
            text += number;
        }
    }
    return text;
}

} // namespace

std::string soundSummary(const SidSound& sound, ChipModel model)
{
    std::string text = soundPart(sound, model);
    if (model != ChipModel::Mos6581 && sound.digiBoost) {
        text += ", digi boost";
    }
    return text;
}

std::string engineSummary(const EngineSettings& settings)
{
    std::string text = soundPart(settings.sound, settings.chip);
    text += ", chip ";
    text += chipName(settings.chip);
    text += ", clock ";
    text += clockName(settings.clock);
    if (settings.sound.digiBoost && settings.chip != ChipModel::Mos6581) {
        text += ", digi boost";
    }
    if (!settings.stereo) {
        text += ", mono";
    }
    return text;
}

std::string chipWithPreset(const SidSound& sound, ChipModel model)
{
    const bool is8580 = model == ChipModel::Mos8580;
    const ChipModel half = is8580 ? ChipModel::Mos8580 : ChipModel::Mos6581;
    const std::string chip(chipName(half));
    const std::string_view key = presetKey(sound, half);
    if (key == "default") {
        return chip;
    }
    if (key == "custom") {
        return chip + " custom";
    }
    // The presets' names start with their model, Lankila's too.
    return std::string(presetName(sound, half));
}

std::string chipValuesText(const ReSidFpChip& values)
{
    char text[96];
    std::snprintf(text, sizeof(text), "curve %.2f, %s combined waveforms", values.filterCurve,
                  combinedWaveformsName(values.combinedWaveforms).data());
    return text;
}

std::string chipValuesText(const ReSidChip& values)
{
    char text[64];
    std::snprintf(text, sizeof(text), "bias %+.0f mV", values.bias);
    return text;
}

std::string compactNumber(double value)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.6g", value);
    std::string result(text);
    // printf's "3.3e+06" as the ini writes it: "3.3e6".
    if (const auto e = result.find('e'); e != std::string::npos) {
        std::size_t digits = e + 1;
        const bool negative = digits < result.size() && result[digits] == '-';
        if (digits < result.size() && (result[digits] == '+' || negative)) {
            ++digits;
        }
        std::size_t zeros = digits;
        while (zeros + 1 < result.size() && result[zeros] == '0') {
            ++zeros;
        }
        result = result.substr(0, e + 1) + (negative ? "-" : "") + result.substr(zeros);
    }
    return result;
}

std::string lankilaValuesText(const Lankila6581& values)
{
    return "distortion " + compactNumber(values.attenuation) + " / " +
           compactNumber(values.distortionNonlinearity) + ", voice nonlinearity " +
           compactNumber(values.voiceNonlinearity) + ", Type3 " +
           compactNumber(values.baseResistance) + " / " + compactNumber(values.offset) + " / " +
           compactNumber(values.steepness) + " / " + compactNumber(values.minimumFetResistance);
}

std::string lankilaValuesText(const Lankila8580& values)
{
    return "Type4 k " + compactNumber(values.k) + ", b " + compactNumber(values.b);
}

std::string cutoffText(double hz)
{
    char text[32];
    if (!std::isfinite(hz)) {
        return "?";
    }
    if (hz < 999.5) {
        std::snprintf(text, sizeof(text), "%.0f Hz", hz);
    } else if (hz < 9995.0) {
        std::snprintf(text, sizeof(text), "%.2f kHz", hz / 1000.0);
    } else {
        std::snprintf(text, sizeof(text), "%.1f kHz", hz / 1000.0);
    }
    return text;
}

std::string lankilaCutoffsText(const LankilaSettings& settings, ChipModel model)
{
    std::string text;
    for (const unsigned fc : lankilaCutoffFcs) {
        if (!text.empty()) {
            text += ", ";
        }
        const double hz = model == ChipModel::Mos8580 ? lankilaCutoffHz(settings.mos8580, fc)
                                                      : lankilaCutoffHz(settings.mos6581, fc);
        text += cutoffText(hz);
    }
    return text;
}

std::string headerChips(const TuneInfo& tune)
{
    const std::uint32_t count = std::clamp<std::uint32_t>(tune.sidCount, 1, 3);
    return joinChips(count, [&tune](std::uint32_t i) { return chipName(tune.chips[i]); });
}

std::string playingChips(const PlayerSnapshot& snapshot)
{
    const std::uint32_t count = std::min<std::uint32_t>(snapshot.sidCount, 3);
    return joinChips(count, [&snapshot](std::uint32_t i) { return chipName(snapshot.chips[i]); });
}

std::string sampleRateText(std::uint32_t rate)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%u.%03u", rate / 1000, rate % 1000);
    std::string digits(text);
    while (digits.back() == '0') {
        digits.pop_back();
    }
    if (digits.back() == '.') {
        digits.pop_back();
    }
    return digits + " kHz";
}

std::string chipOriginText(ModelOrigin origin, std::uint32_t chip)
{
    const std::string_view fallback = chip == 0 ? "default" : "as SID 1";
    switch (origin) {
    case ModelOrigin::Tune:
        return "from the tune";
    case ModelOrigin::Forced:
        return "forced";
    case ModelOrigin::Unknown:
        return std::string(fallback) + "; the tune says " +
               std::string(chipName(TuneInfo::Chip::Unknown));
    case ModelOrigin::Either:
        return std::string(fallback) + "; the tune says " +
               std::string(chipName(TuneInfo::Chip::Any));
    }
    return "?";
}

std::string clockOriginText(ModelOrigin origin)
{
    switch (origin) {
    case ModelOrigin::Tune:
        return "from the tune";
    case ModelOrigin::Forced:
        return "forced";
    case ModelOrigin::Unknown:
        return "default; the tune says " + std::string(clockName(TuneInfo::Clock::Unknown));
    case ModelOrigin::Either:
        return "default; the tune says " + std::string(clockName(TuneInfo::Clock::Any));
    }
    return "?";
}

std::string profileSourceText(ProfileSource source, const TuneInfo* tune)
{
    switch (source) {
    case ProfileSource::PlaylistEntry:
        return "the playlist entry's";
    case ProfileSource::Subtune:
        return "the subtune's";
    case ProfileSource::Tune:
        return "the tune's";
    case ProfileSource::TuneChip:
        if (tune != nullptr) {
            return "the default for " + std::string(chipName(tune->chips[0])) + " tunes";
        }
        return "the default for the tune's chip";
    case ProfileSource::UnknownChip:
        if (tune != nullptr && tune->chips[0] == TuneInfo::Chip::Any) {
            return "the default for tunes that play on either chip";
        }
        return "the default for an unknown chip";
    }
    return "?";
}

std::string clockSourceText(ClockSource source, const TuneInfo* tune)
{
    switch (source) {
    case ClockSource::Forced:
        return "forced (Defaults)";
    case ClockSource::Tune:
        return "from the tune";
    case ClockSource::Preferred:
        return "default; the tune says " +
               std::string(clockName(tune != nullptr ? tune->clock : TuneInfo::Clock::Unknown));
    }
    return "?";
}

namespace {

// The engine and its options as heard: "reSIDfp, resample", "reSID, interpolate fast,
// filter off, digi boost".
std::string engineText(const PlayerSnapshot& snapshot, std::uint32_t count)
{
    const SidSound& sound = snapshot.engine.sound;
    std::string text(engineName(sound.engine()));
    text += ", ";
    text += samplingName(sound.sampling);
    if (fastSampling(sound)) {
        text += " fast";
    }
    if (!sound.filter) {
        text += ", filter off";
    }
    const auto first = snapshot.chips.begin();
    if (sound.digiBoost && std::find(first, first + count, ChipModel::Mos8580) != first + count) {
        text += ", digi boost";
    }
    return text;
}

// The chips with their presets, and the reasons: "6581R3 (SOASC) (from the tune)".
std::string chipsText(const PlayerSnapshot& snapshot, std::uint32_t count, bool profile)
{
    std::array<std::string, 3> reasons;
    for (std::uint32_t i = 0; i < count; ++i) {
        reasons[i] = profile ? std::string("the profile's")
                             : chipOriginText(snapshot.chipOrigins[i], i);
    }
    const bool shared = std::all_of(reasons.begin(), reasons.begin() + count,
                                    [&reasons](const std::string& r) { return r == reasons[0]; });
    std::string text;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (i > 0) {
            text += " + ";
        }
        text += chipWithPreset(snapshot.engine.sound, snapshot.chips[i]);
        if (!shared || i == count - 1) {
            text += " (" + (shared ? reasons[0] : reasons[i]) + ")";
        }
    }
    return text;
}

std::string clockReason(const PlayerSnapshot& snapshot, const PlayingProfile& profile)
{
    if (profile.id.empty()) {
        return clockOriginText(snapshot.clockOrigin);
    }
    return clockSourceText(profile.clockSource, snapshot.tune.get());
}

} // namespace

std::string emulatedAs(const PlayerSnapshot& snapshot, const PlayingProfile& profile)
{
    const std::uint32_t count = std::min<std::uint32_t>(snapshot.sidCount, 3);
    if (count == 0 || !snapshot.tuneHeard) {
        return {};
    }
    const std::string_view separator = " \xC2\xB7 "; // middle dot
    std::string text = engineText(snapshot, count);
    text += separator;
    text += chipsText(snapshot, count, !profile.id.empty());
    text += separator;
    text += clockName(snapshot.clock);
    text += " (" + clockReason(snapshot, profile) + ")";
    if (snapshot.sampleRate != 0) {
        text += separator;
        text += sampleRateText(snapshot.sampleRate);
    }
    return text;
}

PlayingStatus playingStatus(const PlayerSnapshot& snapshot, const PlayingProfile& profile)
{
    PlayingStatus status;
    const std::uint32_t count = std::min<std::uint32_t>(snapshot.sidCount, 3);
    if (count == 0 || !snapshot.tuneHeard) {
        // No tune says which profile plays yet, and so which engine (user request,
        // 2026-10-12): the item only says that this computer plays.
        status.line = "Emulation";
        status.details = "This computer plays the next tune. The tune's profile decides the "
                         "chip and the engine.";
        return status;
    }

    // The profile heard: the compared one while comparing.
    const bool comparing = !profile.comparingId.empty();
    const std::string_view heard = comparing ? profile.comparingName : profile.name;
    const bool modified = comparing ? profile.comparingModified : profile.modified;
    if (!profile.id.empty()) {
        status.line += heard;
        if (modified) {
            status.line += " (modified)";
        }
    } else {
        // No profile was resolved (the tests' snapshots): the engine stands in.
        status.line = std::string(engineName(snapshot.engine.sound.engine())) + " " +
                      std::string(samplingName(snapshot.engine.sound.sampling));
    }

    const TuneInfo* tune = snapshot.tune.get();
    if (!profile.id.empty()) {
        status.details += "Profile: " + std::string(heard) +
                          (modified ? " (modified, not saved)" : "") + ", " +
                          (comparing ? "compared with \"" + std::string(profile.name) + "\""
                                     : profileSourceText(profile.source, tune)) +
                          "\n";
    }
    status.details += "Chip: " + chipsText(snapshot, count, !profile.id.empty()) + "\n";
    status.details += "Clock: " + std::string(clockName(snapshot.clock)) + " (" +
                      clockReason(snapshot, profile) + ")\n";
    status.details += "Engine: " + engineText(snapshot, count) + "\n";
    status.details += "C64 ROMs: " + (snapshot.romsInUse.any()
                                          ? romsText(snapshot.romsInUse)
                                          : std::string("none; libsidplayfp's minimal KERNAL "
                                                        "stands in"));
    if (comparing) {
        status.details += "\n\nComparing: playing \"" + std::string(profile.comparingName) +
                          "\" instead of \"" + std::string(profile.name) +
                          "\" (the Engine panel's Back ends it)";
    }
    return status;
}

StatusItem ultimateStatusItem(std::string_view name, std::string_view state,
                              std::string_view message, std::uint32_t tuneSids)
{
    StatusItem item;
    item.text = name;
    const bool playing = state == "Playing";
    if (!playing && !state.empty() && state != "Idle" && state != "Inactive") {
        std::string what(state);
        what[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(what[0])));
        item.text += ": " + what;
    }
    if (!message.empty()) {
        item.tooltip = std::string(message) + "\n";
    } else if (playing) {
        item.tooltip = tuneSids > 1 ? "Plays the tune's " + std::to_string(tuneSids) + " SIDs itself.\n"
                                    : std::string("Plays the tune itself.\n");
    } else if (state.empty() || state == "Idle" || state == "Inactive") {
        item.tooltip = "No tune was sent to it yet.\n";
    }
    // Nothing reads the device's SID configuration, so no socket or chip is named.
    item.tooltip += "Which of its SIDs play is the device's own setting. Click for the "
                    "Output panel.";
    return item;
}

std::uint64_t relativeSeekTarget(std::uint64_t positionMs, std::optional<std::uint64_t> pendingTargetMs,
                                 std::int64_t deltaMs)
{
    const std::uint64_t base = pendingTargetMs.value_or(positionMs);
    if (deltaMs < 0) {
        const auto back = static_cast<std::uint64_t>(-deltaMs);
        return base > back ? base - back : 0;
    }
    return base + static_cast<std::uint64_t>(deltaMs);
}

std::string lengthSourceText(LengthSource source)
{
    switch (source) {
    case LengthSource::Songlengths:
        return "from HVSC's Songlengths.md5";
    case LengthSource::Default:
        return "the default length (File > Settings): Songlengths.md5 doesn't have this tune, "
               "or none is set";
    case LengthSource::None:
        break;
    }
    return {};
}

SubtuneNote fileNameSubtuneNote(const TuneInfo& tune, std::uint32_t subtune)
{
    const SubtuneRequest& request = tune.request;
    if (request.source != SubtuneSource::FileName) {
        return {};
    }
    std::string_view name = tune.path;
    if (const auto slash = name.find_last_of("/\\"); slash != std::string_view::npos) {
        name.remove_prefix(slash + 1);
    }
    const std::string asks =
        "The file name, " + std::string(name) + ", asks for subtune " + std::to_string(request.subtune);
    if (tune.requestInRange()) {
        if (subtune != request.subtune) {
            return {};
        }
        std::string tooltip = asks + ".";
        if (tune.startSubtune != request.subtune) {
            tooltip += "\nThe tune's own start subtune is " + std::to_string(tune.startSubtune) + ".";
        }
        return {"(from the file name)", std::move(tooltip)};
    }
    if (subtune != tune.startSubtune) {
        return {};
    }
    const std::string why = request.subtune == 0
                                ? std::string("subtunes count from 1")
                                : "the tune has " + std::to_string(tune.subtunes);
    return {"(not the file name's " + std::to_string(request.subtune) + ")",
            asks + ", but " + why + ",\nso it plays its start subtune."};
}

std::uint64_t msUntilNextSecond(std::uint64_t positionMs)
{
    return 1000 - positionMs % 1000;
}

int percentFromGain(float gain)
{
    if (!(gain > 0.0f)) {
        return 0;
    }
    return std::clamp(static_cast<int>(std::lround(std::sqrt(gain) * 100.0f)), 0, 100);
}

float gainFromPercent(int percent)
{
    const float p = static_cast<float>(std::clamp(percent, 0, 100)) / 100.0f;
    return p * p;
}

float gainFromDb(float db)
{
    return std::pow(10.0f, db / 20.0f);
}

float dbFromGain(float gain)
{
    if (!(gain > 0.0f)) {
        return minVolumeDb;
    }
    return std::clamp(20.0f * std::log10(gain), minVolumeDb, maxVolumeDb);
}

} // namespace flipsid::ui
