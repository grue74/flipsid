// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/engine_controls.h>

#include <flipsid/engines/lankila_presets.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace flipsid::ui {

EngineControls engineControls(const SidSound& sound)
{
    const EngineCaps caps = engineCaps(sound.engine());
    EngineControls controls;
    controls.fastSampling = caps.fastSampling;
    controls.dither = caps.dither;
    controls.filterCurves = caps.filterCurves;
    controls.combinedWaveforms = caps.combinedWaveforms;
    controls.filterBias = caps.bias;
    controls.lankilaFilter = caps.lankilaFilter;
    controls.filterTuning = sound.filter;
    controls.experimental = caps.experimental;
    controls.resampler = caps.resampler;
    controls.externalFilter = caps.externalFilter;
    controls.resampleTuning = sound.sampling == Sampling::Resample;
    return controls;
}

namespace {

bool containsIgnoringCase(std::string_view text, std::string_view part)
{
    const auto lower = [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    };
    return std::ranges::search(text, part, [&](char a, char b) { return lower(a) == lower(b); })
               .begin() != text.end() ||
           part.empty();
}

} // namespace

std::vector<PickerRow> profilePickerRows(const ProfileSet& set, std::string_view playingId,
                                         std::string_view filter, std::optional<Engine> only)
{
    std::vector<PickerRow> rows;
    for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        bool header = false;
        for (const Engine engine : allEngines) {
            if (only && *only != engine) {
                continue;
            }
            for (const Profile& saved : set.profiles()) {
                // As it plays: a draft may have another engine, model or name.
                const Profile& profile = *set.playable(saved.id);
                if (profile.sound.engine() != engine || profile.model != model ||
                    !containsIgnoringCase(profile.name, filter)) {
                    continue;
                }
                if (!header) {
                    rows.push_back({nullptr, engine, model, false, false});
                    header = true;
                }
                rows.push_back({&profile, engine, model, set.modified(profile.id),
                                profile.id == playingId});
            }
        }
    }
    return rows;
}

std::size_t movePickerCursor(std::span<const PickerRow> rows, std::size_t cursor, int delta)
{
    std::vector<std::size_t> entries;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].profile != nullptr) {
            entries.push_back(i);
        }
    }
    if (entries.empty()) {
        return rows.size();
    }
    const auto count = static_cast<long long>(entries.size());
    long long position = 0;
    if (cursor >= rows.size()) {
        // No cursor yet: Down starts at the first, Up at the last.
        position = delta > 0 ? -1 : count;
    } else {
        // A header stands just before its group's first entry.
        const auto at = std::ranges::lower_bound(entries, cursor);
        position = static_cast<long long>(at - entries.begin());
        if (at == entries.end() || (*at != cursor && delta > 0)) {
            --position;
        }
    }
    position = std::clamp<long long>(position + delta, 0, count - 1);
    return entries[static_cast<std::size_t>(position)];
}

std::size_t pickerRowOf(std::span<const PickerRow> rows, std::string_view id)
{
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].profile != nullptr && rows[i].profile->id == id) {
            return i;
        }
    }
    return rows.size();
}

std::optional<std::string> compareCandidate(const ProfileSet& set, std::string_view playingId,
                                            std::string_view lastCompared)
{
    if (!lastCompared.empty() && lastCompared != playingId && set.find(lastCompared) != nullptr) {
        return std::string(lastCompared);
    }
    const Profile* playing = set.playable(playingId);
    const std::vector<PickerRow> rows = profilePickerRows(set, playingId);
    std::vector<const Profile*> entries;
    for (const PickerRow& row : rows) {
        if (row.profile != nullptr) {
            entries.push_back(row.profile);
        }
    }
    const auto at = std::ranges::find(entries, playingId, &Profile::id);
    const std::size_t start = at == entries.end() ? 0 : static_cast<std::size_t>(at - entries.begin()) + 1;
    // The playing profile's model first: its group's next, then any other.
    for (const bool sameModel : {true, false}) {
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const Profile* candidate = entries[(start + i) % entries.size()];
            if (candidate->id == playingId) {
                continue;
            }
            if (!sameModel || playing == nullptr || candidate->model == playing->model) {
                return candidate->id;
            }
        }
    }
    return std::nullopt;
}

namespace {

// The formats show the presets' values to better than 0.01 % (ui_format_test.cpp checks),
// not exactly: commit() tells the shown, rounded value from an edit.
constexpr LankilaField<Lankila6581> fields6581[] = {
    {"##attenuation", "Attenuation", "DistortionRate", "",
     "Scales the filter loop's feedback on every cycle. It moves the cutoff of every filter "
     "mode by its square root (0.5 plays at 0.71x the fitted curve, shown under Cutoff) and "
     "the resonance's Q by the inverse (0.71 at 0.5, 0.5 at 1), so 1 brings the cutoff to "
     "the fitted curve but halves the resonance; it isn't \"as measured\". The presets and "
     "their resonance were tuned at 0.5.",
     "%.2f", &Lankila6581::attenuation, lankilaRanges6581.attenuation},
    {"##distortion", "Distortion point", "DistortionPoint", "",
     "Above this level the 6581's output (every voice, after the volume) rises only half as "
     "fast: lower values make loud passages distort sooner. In the model's own units.",
     "%.0f",
     &Lankila6581::distortionNonlinearity, lankilaRanges6581.distortionNonlinearity},
    {"##voiceNonlinearity", "Voice nonlinearity", "VoiceNonlinearity", "",
     "How unevenly the chip's DACs weigh their bits (each weighs 2 \xC3\x97 this times the "
     "one below): 1 is an even, linear DAC, 0.96 the measured 6581s. It bends the waveforms, "
     "the envelopes' volume steps and the cutoff curve.",
     "%.6f", &Lankila6581::voiceNonlinearity, lankilaRanges6581.voiceNonlinearity},
    {"##baseResistance", "Base resistance", "Type3BaseResistance", "ohm",
     "Sets the filter's lowest cutoff, at FC 0: higher values lower it (the default's is "
     "about 180 Hz at the default attenuation). The resistor in parallel with the cutoff "
     "FET.",
     "%.0f",
     &Lankila6581::baseResistance, lankilaRanges6581.baseResistance},
    {"##offset", "Offset", "Type3Offset", "ohm",
     "Scales the cutoff FET's resistance at every FC value: lower values raise the cutoff "
     "across the range, so the curve starts climbing at a lower FC. The FET's resistance "
     "at FC 0.",
     "%.0f",
     &Lankila6581::offset, lankilaRanges6581.offset},
    {"##steepness", "Steepness", "Type3Steepness", "",
     "How fast the cutoff climbs as FC rises: each step of the FC DAC divides the FET's "
     "resistance by this. 1 would make FC do nothing. It also sets how much loud signals "
     "through the filter raise the cutoff.",
     "%.6f", &Lankila6581::steepness, lankilaRanges6581.steepness},
    {"##minimumFet", "Minimum FET", "Type3MinimumFETResistance", "ohm",
     "Sets the filter's highest cutoff, near FC 2047: lower values let it reach higher (the "
     "default's is about 15 kHz at the default attenuation). The least the FET's "
     "resistance gets to.",
     "%.1f",
     &Lankila6581::minimumFetResistance, lankilaRanges6581.minimumFetResistance},
};

constexpr LankilaField<Lankila8580> fields8580[] = {
    {"##k", "Slope (k)", "Type4K", "Hz",
     "How far each FC step moves the 8580's cutoff: it's a straight line, k \xC3\x97 FC + "
     "b, so the default reaches about 11.3 kHz at FC 2047.",
     "%.2f", &Lankila8580::k, lankilaRanges8580.k},
    {"##b", "Offset (b)", "Type4B", "Hz",
     "The 8580's cutoff at FC 0, where the line k \xC3\x97 FC + b starts.", "%.1f",
     &Lankila8580::b,
     lankilaRanges8580.b},
};

template <typename Values>
bool commit(LankilaSettings& settings, Values values, const LankilaField<Values>& field,
            double typed, void (*edit)(LankilaSettings&, const Values&))
{
    if (std::isnan(typed)) {
        return false;
    }
    // ImGui re-parses the field's text whenever it's left, typed in or not (Escape and Tab
    // too), so leaving it untouched hands back the shown, rounded value: no edit. Typing
    // exactly that rounded number is no edit either, which is harmless.
    char shown[64];
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    // The fields' formats are literals in the table above.
    std::snprintf(shown, sizeof(shown), field.format, values.*field.value);
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    if (typed == std::strtod(shown, nullptr)) {
        return false;
    }
    values.*field.value = std::clamp(typed, field.range.min, field.range.max);
    const LankilaSettings before = settings;
    edit(settings, values);
    return !(settings == before);
}

} // namespace

std::span<const LankilaField<Lankila6581>> lankilaFields6581()
{
    return fields6581;
}

std::span<const LankilaField<Lankila8580>> lankilaFields8580()
{
    return fields8580;
}

bool commitLankilaValue(LankilaSettings& settings, const LankilaField<Lankila6581>& field,
                        double typed)
{
    return commit(settings, settings.mos6581, field, typed, &editLankila6581);
}

bool commitLankilaValue(LankilaSettings& settings, const LankilaField<Lankila8580>& field,
                        double typed)
{
    return commit(settings, settings.mos8580, field, typed, &editLankila8580);
}

namespace {

template <typename Settings, typename Chip>
bool applySlider(Settings& settings, ChipModel model, double Chip::*field, float value)
{
    Chip values = chipValues(settings, model);
    if (value == static_cast<float>(values.*field)) {
        return false;
    }
    values.*field = value;
    editChip(settings, model, values);
    return true;
}

} // namespace

bool applySliderValue(ReSidFpSettings& settings, ChipModel model, double ReSidFpChip::*field,
                      float value)
{
    return applySlider(settings, model, field, value);
}

bool applySliderValue(ReSidSettings& settings, ChipModel model, double ReSidChip::*field,
                      float value)
{
    return applySlider(settings, model, field, value);
}

bool applySliderValue(double& setting, float value)
{
    if (value == static_cast<float>(setting)) {
        return false;
    }
    setting = value;
    return true;
}

} // namespace flipsid::ui
