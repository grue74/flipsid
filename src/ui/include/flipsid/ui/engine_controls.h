// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Which emulation settings the Engine panel offers, and its profile picker's rows and
// keys. Only what the profile's engine can do is shown (EngineCaps), so the basic player
// stays simple (CLAUDE.md: advanced settings stay out of the way): the chip presets are
// offered, and the settings they're made of sit under "Advanced". Plain logic, unit-tested.

#pragma once

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/profiles/profile_store.h>

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::ui {

struct EngineControls {
    // Shown at all.
    bool fastSampling = false; // reSID
    bool dither = false;       // reSID
    bool filterCurves = false;      // reSIDfp's 6581 and 8580 filter curves
    bool combinedWaveforms = false; // reSIDfp's, per model
    bool filterBias = false;        // reSID's 6581 and 8580 filter biases
    // Lankila's own presets instead of the SOASC ones, and its filter values under Advanced.
    bool lankilaFilter = false;
    // The filter curves and biases only change anything with the filter on; they're
    // greyed out without it.
    bool filterTuning = false;
    // The engine's values for experimenting, in a section of their own after Advanced:
    // reSIDfp's ReSidFpExperimental; reSID's resampler and external filter.
    bool experimental = false;
    // reSID's resampler passband and gain, greyed out unless the sound resamples
    // (resampleTuning).
    bool resampler = false;
    bool resampleTuning = false;
    // reSID's external filter switch.
    bool externalFilter = false;
};

// A profile's sound plays one model (the profile's), so only its rows are offered.
EngineControls engineControls(const SidSound& sound);

// Every engine, in the order the Engine panel offers them.
inline constexpr std::array<Engine, 4> allEngines{Engine::ReSidFp, Engine::ReSid, Engine::Lankila,
                                                  Engine::Grue};

// One line of the profile picker (DESIGN §4.2, §5): a chip model's header ("6581"), or a
// profile as it plays (its draft when it has one).
struct PickerRow {
    const Profile* profile = nullptr; // null: a header
    Engine engine = Engine::ReSidFp;
    ChipModel model = ChipModel::Mos6581;
    bool modified = false; // it has a draft
    bool playing = false;
};

// The picker's rows: every 6581 profile, then every 8580 one, so a profile for the tune's
// chip is easy to find, each model under its header. Within a model, by engine in the
// panel's order, then in list order. `filter` keeps the profiles whose names contain it,
// ignoring case; a model left empty loses its header. `engine` keeps only that engine's
// (the picker's engine buttons, the user, 2026-12-15); none: every engine. The pointers
// last until the set changes.
std::vector<PickerRow> profilePickerRows(const ProfileSet& set, std::string_view playingId,
                                         std::string_view filter = {},
                                         std::optional<Engine> engine = std::nullopt);

// The picker's cursor after a key: `delta` rows of profiles on (headers skipped), clamped
// to the first and last: +-1 for the arrows, +-a page for PageUp/PageDown, +-rows.size()
// for Home and End. A cursor on a header stands just before its group; rows.size() (none
// yet) before the first profile going down and after the last going up. Returns
// rows.size() when there's no profile at all.
std::size_t movePickerCursor(std::span<const PickerRow> rows, std::size_t cursor, int delta);

// The row of a profile, or rows.size().
std::size_t pickerRowOf(std::span<const PickerRow> rows, std::string_view id);

// The debug action's "compare with" (the Engine panel's picker until #244): the profile
// last compared, while it exists and isn't the one playing, else the profile after the
// playing one in the picker (its model first, wrapping). nullopt when there's no other.
std::optional<std::string> compareCandidate(const ProfileSet& set, std::string_view playingId,
                                            std::string_view lastCompared);

// One of Lankila's filter values as the Engine panel's Advanced section edits it: typed
// into a field, checked against its range when the field is left.
template <typename Values>
struct LankilaField {
    const char* id;             // the field's ImGui id
    std::string_view label;     // the row's label: "Base resistance"
    std::string_view iniName;   // sidplay2.ini's key: "Type3BaseResistance"
    std::string_view unit;      // shown after the field: "ohm" (the fonts have no Greek), "Hz", or none
    std::string_view help;      // what it does, for the tooltip
    const char* format;         // printf format for the field; shows every preset exactly
    double Values::*value;
    ValueRange range;
};
std::span<const LankilaField<Lankila6581>> lankilaFields6581();
std::span<const LankilaField<Lankila8580>> lankilaFields8580();

// A value typed into a field: clamped to its range (a typed number can be anything), and
// set as a hand edit (editLankila6581/8580()), so that model's preset becomes Custom when
// the value changed. Not a number, or the current value as the field's format shows it
// (what ImGui hands back when the field is left untouched): ignored. Returns whether the
// settings changed.
bool commitLankilaValue(LankilaSettings& settings, const LankilaField<Lankila6581>& field,
                        double typed);
bool commitLankilaValue(LankilaSettings& settings, const LankilaField<Lankila8580>& field,
                        double typed);

// A slider's value for one of a model's settings (a curve or a bias; the slider works in
// float). A hand edit, so it makes the model's preset Custom, but only when the value
// moved: a preset's 0.37, which a float can't hold, mustn't become an edit just by being
// drawn. Returns whether the settings changed.
bool applySliderValue(ReSidFpSettings& settings, ChipModel model, double ReSidFpChip::*field,
                      float value);
bool applySliderValue(ReSidSettings& settings, ChipModel model, double ReSidChip::*field,
                      float value);
// The same for a value no preset names (reSID's passband and gain, reSIDfp's experimental
// values): only set when it moved, and no preset to make Custom.
bool applySliderValue(double& setting, float value);

} // namespace flipsid::ui
