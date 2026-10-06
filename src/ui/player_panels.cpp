// SPDX-License-Identifier: GPL-2.0-or-later
//
// The player's panels: Engine and Output, and Tune Info's rows for what plays
// (main_window.h). The transport is the top bar's (top_bar.cpp).

#include "widgets.h"

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/ui/engine_controls.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/main_window.h>

#include <imgui.h>
#include <imgui_internal.h> // ImGuiComboFlags_CustomPreview, BeginComboPreview()

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>
#include <type_traits>

namespace flipsid::ui {
namespace {

using widgets::rowLabel;
using widgets::textDim;

void textWrapped(std::string_view text)
{
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
}

std::string subtuneText(const PlayerSnapshot& player)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%u / %u", player.subtune,
                  player.tune ? player.tune->subtunes : 0u);
    return text;
}

// labels: every label the table may show, so its first column keeps one width when rows
// come and go (e.g. the Engine panel's rows for each engine). Empty: fit what's shown.
bool beginDetailsTable(const char* id, std::initializer_list<const char*> labels = {})
{
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit)) {
        return false;
    }
    float labelWidth = 0.0f;
    for (const char* label : labels) {
        labelWidth = std::max(labelWidth, ImGui::CalcTextSize(label).x);
    }
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, labelWidth);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

// The filter curve and bias sliders: they show the dragged value while held and apply
// when released (MainWindow::profileDraft_).
bool releasedSlider(const char* id, float& value, float min, float max, const char* format,
                    bool& active)
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::SliderFloat(id, &value, min, max, format, ImGuiSliderFlags_AlwaysClamp);
    active = active || ImGui::IsItemActive();
    return ImGui::IsItemDeactivatedAfterEdit();
}

constexpr const char* notUsedNote = "(not used by this tune)";

// A full-width combo that shows `preview`, and after it a dim "(not used by this tune)"
// when the setting doesn't apply to what plays. items() draws the list and returns whether
// the user picked something else; tooltip() the combo's own tooltip.
bool notedCombo(const char* id, std::string_view preview, bool used,
                const std::function<bool()>& items, const std::function<std::string()>& tooltip,
                ImGuiComboFlags flags = ImGuiComboFlags_None)
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool picked = false;
    if (ImGui::BeginCombo(id, nullptr, ImGuiComboFlags_CustomPreview | flags)) {
        picked = items();
        ImGui::EndCombo();
    }
    // Before the preview, which is drawn into the combo afterwards and becomes the last item.
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
    if (ImGui::BeginComboPreview()) {
        ImGui::TextUnformatted(preview.data(), preview.data() + preview.size());
        if (!used) {
            textDim(notUsedNote);
        }
        ImGui::EndComboPreview();
    }
    if (hovered) {
        ImGui::SetTooltip("%s", tooltip().c_str());
    }
    return picked;
}

// The values the engine uses from a preset or a model's settings, for tooltips.
std::string valuesLine(const ChipValues& values, Engine engine)
{
    return std::string(engineName(engine)) + ": " + chipValuesText(values, engine);
}

// A chip model's preset: picking one sets its values for both engines. Custom can't be
// picked; it's what a hand edit under "Advanced" makes.
template <typename Preset, std::size_t N>
bool presetCombo(const char* id, EngineSettings& settings, Preset current,
                 const std::array<Preset, N>& presets, bool used)
{
    constexpr ChipModel model =
        std::is_same_v<Preset, Preset6581> ? ChipModel::Mos6581 : ChipModel::Mos8580;
    const auto items = [&] {
        bool picked = false;
        for (const Preset preset : presets) {
            const ChipPreset& p = *chipPreset(preset);
            // The names are literals, so data() is null-terminated.
            if (ImGui::Selectable(p.name.data(), preset == current) && preset != current) {
                applyPreset(settings, preset);
                picked = true;
            }
            if (preset == current) {
                ImGui::SetItemDefaultFocus();
            }
            ImGui::SetItemTooltip("%s\n%s", p.about.data(),
                                  valuesLine(p.values, settings.engine).c_str());
        }
        ImGui::Selectable("Custom", current == Preset::Custom, ImGuiSelectableFlags_Disabled);
        ImGui::SetItemTooltip("Made by changing this chip's settings under Advanced");
        return picked;
    };
    const auto tooltip = [&] {
        const ChipPreset* p = chipPreset(current);
        const std::string about = p != nullptr ? std::string(p->about)
                                               : std::string("Changed by hand under Advanced");
        return about + "\n" + valuesLine(chipValues(settings, model), settings.engine) +
               "\n\nThe SOASC presets are fitted to the chips SOASC recorded HVSC with, one "
               "per revision.";
    };
    return notedCombo(id, presetName(current), used, items, tooltip);
}

// Lankila's presets for a model: each sets the model's values. Grouped by who measured the
// chip, in the ini's order; Custom can't be picked, like the SOASC presets' (presetCombo()).
bool lankilaPresetCombo(const char* id, EngineSettings& settings, ChipModel model)
{
    const bool is6581 = model == ChipModel::Mos6581;
    const LankilaPreset current = is6581 ? settings.lankilaPreset6581 : settings.lankilaPreset8580;
    const std::size_t count = is6581 ? lankilaPresets6581().size() : lankilaPresets8580().size();
    const auto info = [&](std::size_t i) -> const LankilaPresetInfo& {
        return is6581 ? lankilaPresets6581()[i].info : lankilaPresets8580()[i].info;
    };
    // A preset's values and where they put the cutoff, for its tooltip.
    const auto valuesText = [&](const EngineSettings& values) {
        return (is6581 ? lankilaValuesText(values.lankila6581)
                       : lankilaValuesText(values.lankila8580)) +
               "\nCutoff at FC 0, 1024, 2047: " + lankilaCutoffsText(values, model);
    };
    const auto items = [&] {
        bool picked = false;
        std::string_view group;
        for (std::size_t i = 0; i < count; ++i) {
            const LankilaPresetInfo& p = info(i);
            const std::string_view contributor = lankilaContributor(p.name);
            if (contributor != group) {
                group = contributor;
                ImGui::SeparatorText(std::string(contributor).c_str());
            }
            const auto preset = static_cast<LankilaPreset>(i);
            ImGui::PushID(static_cast<int>(i));
            // The names are literals, so data() is null-terminated.
            if (ImGui::Selectable(p.name.data(), preset == current) && preset != current) {
                applyLankilaPreset(settings, model, preset);
                picked = true;
            }
            if (preset == current) {
                ImGui::SetItemDefaultFocus();
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                EngineSettings values = settings;
                applyLankilaPreset(values, model, preset);
                ImGui::SetTooltip("%s\n%s%s%s", p.about.data(), valuesText(values).c_str(),
                                  p.section.empty() ? "" : "\nsidplay2.ini: ",
                                  p.section.data());
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        ImGui::Selectable("Custom", current == LankilaPreset::Custom, ImGuiSelectableFlags_Disabled);
        ImGui::SetItemTooltip("Made by changing this chip's values under Advanced");
        return picked;
    };
    const auto tooltip = [&] {
        const LankilaPresetInfo* p = nullptr;
        if (is6581 && lankilaPreset6581(current) != nullptr) {
            p = &lankilaPreset6581(current)->info;
        } else if (!is6581 && lankilaPreset8580(current) != nullptr) {
            p = &lankilaPreset8580(current)->info;
        }
        const std::string about =
            p != nullptr ? std::string(p->about) : std::string("Changed by hand under Advanced");
        return about + "\n" + valuesText(settings) +
               "\n\nsidplay2-fp's community presets, each fitted to one real chip's measured "
               "cutoff curve.";
    };
    // 23 presets in 9 groups: room for most of them without scrolling.
    return notedCombo(id, lankilaPresetName(model, current), true, items, tooltip,
                      ImGuiComboFlags_HeightLargest);
}

// One of Lankila's values, typed: applies when the field is left, clamped to its range.
// The model's preset becomes Custom when the value changed. editingFrame: set to the frame
// count while the field is active.
template <typename Values>
bool lankilaValueRow(const LankilaField<Values>& field, EngineSettings& settings,
                     const Values& values, bool filter, int& editingFrame)
{
    rowLabel(std::string(field.label).c_str(), true);
    // Without the filter only the voice nonlinearity still does something (the DACs).
    bool filterOnly = true;
    if constexpr (std::is_same_v<Values, Lankila6581>) {
        filterOnly = field.value != &Lankila6581::voiceNonlinearity;
    }
    ImGui::BeginDisabled(filterOnly && !filter);
    // Room for a unit on every row, so the fields line up.
    const float unitWidth = ImGui::CalcTextSize("Hz").x + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 4.0f,
                                     ImGui::GetContentRegionAvail().x - unitWidth));
    double value = values.*field.value;
    // ImGui applies a typed number when the field is left (LiveEditOnInputScalar is off),
    // and only then returns true.
    const bool typed = ImGui::InputDouble(field.id, &value, 0.0, 0.0, field.format,
                                          ImGuiInputTextFlags_CharsScientific);
    if (ImGui::IsItemActive()) {
        editingFrame = ImGui::GetFrameCount();
    }
    char range[96];
    std::snprintf(range, sizeof(range), "%s to %s", compactNumber(field.range.min).c_str(),
                  compactNumber(field.range.max).c_str());
    ImGui::SetItemTooltip("%s\nsidplay2.ini's %s, from %s%s%s.\nType a value (3.3e6 works too); it "
                          "applies when you press Enter or leave the field.",
                          std::string(field.help).c_str(), std::string(field.iniName).c_str(),
                          range, field.unit.empty() ? "" : " ", std::string(field.unit).c_str());
    if (!field.unit.empty()) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        textDim(field.unit);
    }
    ImGui::EndDisabled();
    return typed && commitLankilaValue(settings, field, value);
}

// reSIDfp's combined waveforms strength for a model.
bool waveformsCombo(const char* id, EngineSettings& settings, ChipModel model, bool used)
{
    ChipValues values = chipValues(settings, model);
    static constexpr CombinedWaveforms strengths[] = {
        CombinedWaveforms::Weak, CombinedWaveforms::Average, CombinedWaveforms::Strong};
    static constexpr const char* names[] = {"Weak", "Average", "Strong"};
    const auto index = static_cast<std::size_t>(
        std::ranges::find(strengths, values.combinedWaveforms) - std::begin(strengths));
    const std::string_view preview = index < std::size(names) ? names[index] : "?";
    const auto items = [&] {
        bool picked = false;
        for (std::size_t i = 0; i < std::size(strengths); ++i) {
            if (ImGui::Selectable(names[i], i == index) && i != index) {
                values.combinedWaveforms = strengths[i];
                editChipValues(settings, model, values);
                picked = true;
            }
        }
        return picked;
    };
    const auto tooltip = [] {
        return std::string("Combined waveforms: how strongly two waveforms played together pull "
                           "each other's bits down.\nEach strength is fitted to one sampled "
                           "chip. A tune with a 6581 gets the 6581's on all its chips.");
    };
    return notedCombo(id, preview, used, items, tooltip);
}

} // namespace

std::optional<LikeRequest> toggledLike(const PlayerSnapshot& player, const LikedSongs* liked)
{
    if (liked == nullptr || !player.tune || !player.tuneHeard || player.subtune == 0) {
        return std::nullopt;
    }
    const auto md5 = library::Md5::fromHex(player.tune->md5);
    if (!md5) {
        return std::nullopt;
    }
    return LikeRequest{*md5, player.subtune, !liked->contains(*md5, player.subtune),
                       player.tune->path};
}

void drawPlayingRows(const PlayerSnapshot& player, float labelWidth)
{
    const TuneInfo* tune = player.tune.get();
    if (tune == nullptr || !ImGui::BeginTable("playing", 2, ImGuiTableFlags_SizingFixedFit)) {
        return;
    }
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, labelWidth);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
    // Inter's digits are tabular (DESIGN §5.5), so times and counts don't jitter.
    rowLabel("Subtune");
    ImGui::TextUnformatted(subtuneText(player).c_str());
    // Until the tune is heard, player.subtune may still be the last tune's.
    const SubtuneNote fileNameNote =
        player.tuneHeard ? fileNameSubtuneNote(*tune, player.subtune) : SubtuneNote{};
    if (!fileNameNote.note.empty()) {
        ImGui::SameLine();
        textDim(fileNameNote.note);
        ImGui::SetItemTooltip("%s", fileNameNote.tooltip.c_str());
    } else if (tune->subtunes > 1 && tune->startSubtune != player.subtune) {
        ImGui::SameLine();
        ImGui::TextDisabled("(start %u)", tune->startSubtune);
    }

    rowLabel("Time");
    ImGui::TextUnformatted(formatTime(player.positionMs).c_str());
    if (player.lengthMs > 0) {
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextUnformatted((" / " + formatTime(player.lengthMs)).c_str());
        std::string tooltip = "The length: " + lengthSourceText(player.lengthSource) + ".";
        if (player.songEnd.playForever) {
            tooltip += "\nPlay forever is on, so it plays on past it.";
        }
        ImGui::SetItemTooltip("%s", tooltip.c_str());
        if (player.lengthSource == LengthSource::Default || player.songEnd.playForever) {
            ImGui::SameLine();
            textDim(player.songEnd.playForever ? "playing forever" : "default length");
        }
    }

    // Heard without the ROMs it needs: say so where it's noticed, the silence.
    if (player.tuneHeard && tune->basic && !player.romsInUse.basic) {
        rowLabel("Needs");
        ImGui::PushStyleColor(ImGuiCol_Text, widgets::errorColor());
        textWrapped("the C64's BASIC and KERNAL ROMs: choose their folder in File > Settings");
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("A BASIC program, which libsidplayfp can't run without the real "
                              "ROMs. They're copyrighted, so flipSID can't include them; VICE "
                              "comes with them.");
    }
    ImGui::EndTable();
}

void MainWindow::drawEngine(const PlayerSnapshot& player, const ProfilesView& view,
                            Commands& commands)
{
    if (!ImGui::Begin(enginePanelName, &showEngine_)) {
        ImGui::End();
        return;
    }
    if (view.profiles == nullptr) {
        textDim("No SID profiles.");
        ImGui::End();
        return;
    }
    const ProfileSet& set = *view.profiles;

    // The panel follows what plays: a new tune (or a changed default) shows its profile,
    // until another is picked here.
    if (view.playing.id != followedProfile_) {
        followedProfile_ = view.playing.id;
        if (!followedProfile_.empty()) {
            editedProfile_ = followedProfile_;
            profileDraft_.reset();
        }
    }
    const Profile* edited = set.find(editedProfile_);
    if (edited == nullptr) {
        edited = &set.builtIns()[0];
        editedProfile_ = edited->id;
    }
    if (profileDraft_ && profileDraft_->id != edited->id) {
        profileDraft_.reset();
    }
    Profile profile = profileDraft_.value_or(*edited);
    const bool builtIn = isBuiltIn(profile.id);
    bool changed = false;
    bool released = false;
    bool dragging = false;

    // Which profile, and what can be done with it.
    {
        const float buttons = ImGui::CalcTextSize("Duplicate").x + ImGui::CalcTextSize("Delete").x +
                              ImGui::GetStyle().FramePadding.x * 4.0f +
                              ImGui::GetStyle().ItemSpacing.x * 2.0f;
        ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - buttons, 80.0f));
        const auto label = [&](const Profile& p) {
            return p.id == view.playing.id ? p.name + "  \xE2\x96\xB6" : p.name; // ▶ playing
        };
        if (ImGui::BeginCombo("##profile", label(profile).c_str())) {
            const auto item = [&](const Profile& p) {
                ImGui::PushID(p.id.c_str());
                if (ImGui::Selectable(label(p).c_str(), p.id == profile.id) && p.id != profile.id) {
                    editedProfile_ = p.id;
                    profileDraft_.reset();
                }
                ImGui::SetItemTooltip("%s profile%s", modelKey(p.model).data(),
                                      p.id == view.playing.id ? ", playing" : "");
                ImGui::PopID();
            };
            for (const Profile& p : set.builtIns()) {
                item(p);
            }
            if (!set.userProfiles().empty()) {
                ImGui::Separator();
            }
            for (const Profile& p : set.userProfiles()) {
                item(p);
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("The SID profile to show here: the playing one (\xE2\x96\xB6) "
                              "until another is picked");
        ImGui::SameLine();
        if (ImGui::Button("Duplicate")) {
            commands.duplicateProfile = profile.id;
        }
        ImGui::SetItemTooltip("Make a copy of this profile that you can change");
        ImGui::SameLine();
        ImGui::BeginDisabled(builtIn);
        if (ImGui::Button("Delete")) {
            commands.removeProfile = profile.id;
        }
        ImGui::EndDisabled();
    }
    if (builtIn) {
        textDim("Built in: Duplicate it to make one you can change.");
    } else {
        // The profile's name, except while it's being typed.
        if (profileNameOf_ != profile.id || !profileNameActive_) {
            const std::size_t length = std::min(profile.name.size(), profileName_.size() - 1);
            std::copy_n(profile.name.data(), length, profileName_.data());
            profileName_[length] = '\0';
            profileNameOf_ = profile.id;
        }
        // Per profile, as the Advanced table: a rename being typed when the panel follows
        // another profile is dropped.
        ImGui::PushID(profile.id.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##name", "Name", profileName_.data(), profileName_.size());
        profileNameActive_ = ImGui::IsItemActive();
        const bool renamed = ImGui::IsItemDeactivatedAfterEdit();
        ImGui::PopID();
        if (renamed && profileName_[0] != '\0') {
            profile.name = profileName_.data();
            changed = true;
        }
    }
    ImGui::Spacing();

    ImGui::BeginDisabled(builtIn);
    {
        ScopedFont heading(fonts().semiBold, headingFontSize);
        static constexpr const char* engines[] = {"reSIDfp", "reSID", "Lankila"};
        static_assert(std::size(engines) == allEngines.size());
        static constexpr const char* tooltips[] = {
            "libsidplayfp's reSIDfp: today's model, fitted to sampled chips",
            "Classic reSID 1.0, as in VICE",
            ("Antti Lankila's original resid-fp, sidplay2-fp's engine (from libsidplayfp "
             "0.1.1), with its community filter presets: Grue's, Trurl's and others'")};
        int engine = static_cast<int>(std::ranges::find(allEngines, profile.engine.engine) -
                                      allEngines.begin());
        if (widgets::segmented("engine", engine, engines, std::round(ImGui::GetFrameHeight() * 2.0f),
                               tooltips)) {
            profile.engine.engine = allEngines[static_cast<std::size_t>(engine)];
            changed = true;
        }
    }
    ImGui::EndDisabled();
    if (player.switchingEngine) {
        textDim("Switching\xE2\x80\xA6 the new engine is catching up with the tune.");
    } else if (view.playing.abEngine) {
        const Engine comparing = *view.playing.abEngine;
        const Engine base = view.playing.engine.value_or(profile.engine.engine);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram), "Comparing: playing with %s.",
                           engineName(comparing).data());
        ImGui::SameLine();
        if (ImGui::SmallButton("Back")) {
            commands.endCompare = true;
        }
        ImGui::SetItemTooltip("Play with the profile's engine again");
        // The third engine, so all three can be heard without going back first.
        for (const Engine other : compareEngines(base)) {
            if (other == comparing) {
                continue;
            }
            ImGui::SameLine();
            ImGui::PushID(static_cast<int>(other));
            if (ImGui::SmallButton(engineName(other).data())) {
                commands.compareEngine = other;
            }
            ImGui::SetItemTooltip("Compare with %s instead", engineName(other).data());
            ImGui::PopID();
        }
    } else if (player.tune && view.playing.engine) {
        // A comparison, not an edit: the profile keeps its engine (DESIGN §4.2). It's of
        // what plays, which may not be the profile shown.
        ImGui::AlignTextToFramePadding();
        if (profile.id == view.playing.id) {
            textDim("Compare with");
        } else {
            textDim("Compare \"" + std::string(view.playing.name) + "\" with");
        }
        for (const Engine other : compareEngines(*view.playing.engine)) {
            ImGui::SameLine();
            ImGui::PushID(static_cast<int>(other));
            if (ImGui::SmallButton(engineName(other).data())) {
                commands.compareEngine = other;
            }
            ImGui::SetItemTooltip("Plays the tune with %s for a moment, without changing the "
                                  "profile",
                                  engineName(other).data());
            ImGui::PopID();
        }
    }
    ImGui::Spacing();

    // The profile decides the chip, so only its model's settings are shown.
    const ChipModel model = profile.model;
    const bool is6581 = model == ChipModel::Mos6581;
    const std::array<ChipModel, 1> chip{model};
    const EngineControls controls = engineControls(profile.engine, chip);
    // Lankila's long labels widen the column only when its rows are shown; both tables
    // take the same list, so their columns line up.
    const auto baseLabels = {"Sampling", "Filter", "Chip",      "Preset", "Clock",
                             "Digis",    "Curve",  "Waveforms", "Bias"};
    const auto lankilaLabels = {"Sampling", "Filter", "Chip",      "Preset", "Clock",
                                "Digis",    "Curve",  "Waveforms", "Bias",   "Voice nonlinearity",
                                "Distortion point", "Base resistance", "Minimum FET", "Cutoff"};
    const std::initializer_list<const char*> labels =
        controls.lankilaFilter ? lankilaLabels : baseLabels;

    ImGui::BeginDisabled(builtIn);
    if (beginDetailsTable("engine", labels)) {
        rowLabel("Sampling", true);
        static constexpr const char* samplings[] = {"Interpolate", "Resample"};
        int sampling = profile.engine.sampling == Sampling::Interpolate ? 0 : 1;
        if (widgets::segmented("sampling", sampling, samplings)) {
            profile.engine.sampling = sampling == 0 ? Sampling::Interpolate : Sampling::Resample;
            changed = true;
        }
        if (controls.fastSampling) {
            changed |= ImGui::Checkbox("Fast sampling", &profile.engine.fastSampling);
            ImGui::SetItemTooltip("Interpolate: no per-cycle clocking, audible aliasing but "
                                  "about 3x faster.\nResample: a big lookup table (6 MB per chip).");
        }
        if (controls.dither) {
            if (controls.fastSampling) {
                ImGui::SameLine();
            }
            changed |= ImGui::Checkbox("Dither", &profile.engine.dither);
            ImGui::SetItemTooltip("Triangular dither of \xC2\xB1" "1 LSB where the output is "
                                  "rounded to 16 bits");
        }

        rowLabel("Filter", true);
        changed |= ImGui::Checkbox("Emulate the filter", &profile.engine.filter);

        rowLabel("Chip", true);
        static constexpr const char* chips[] = {"6581", "8580"};
        int chipIndex = is6581 ? 0 : 1;
        if (widgets::segmented("chip", chipIndex, chips)) {
            profile.model = chipIndex == 0 ? ChipModel::Mos6581 : ChipModel::Mos8580;
            changed = true;
        }
        ImGui::SetItemTooltip("Every tune plays on this chip with this profile. The tune's "
                              "header picks the profile (Defaults below).");

        // Every SOASC preset has values for reSIDfp and reSID, so both offer all of them;
        // Lankila has its own.
        rowLabel("Preset", true);
        if (controls.lankilaFilter) {
            changed |= lankilaPresetCombo(is6581 ? "##lankila6581" : "##lankila8580",
                                          profile.engine, model);
        } else if (is6581) {
            changed |= presetCombo("##preset6581", profile.engine, profile.engine.preset6581,
                                   presets6581, true);
        } else {
            changed |= presetCombo("##preset8580", profile.engine, profile.engine.preset8580,
                                   presets8580, true);
        }

        rowLabel("Clock", true);
        static constexpr const char* clocks[] = {"Auto", "PAL", "NTSC"};
        int clock = static_cast<int>(profile.engine.clock);
        if (widgets::segmented("clock", clock, clocks)) {
            profile.engine.clock = static_cast<ClockMode>(clock);
            changed = true;
        }
        ImGui::SetItemTooltip("Auto follows the tune's header, and the clock under Defaults "
                              "when it doesn't say");

        if (!is6581) {
            rowLabel("Digis", true);
            changed |= ImGui::Checkbox("8580 digi boost", &profile.engine.digiBoost);
            ImGui::SetItemTooltip("Makes volume-register samples audible on an 8580, like the "
                                  "common hardware mod");
        }
        ImGui::EndTable();
    }

    // What the presets are made of. Changing one makes the preset Custom.
    ImGui::Spacing();
    // A Lankila value applies in the frame its field is left or the next; a click on the
    // header's arrow collapses it on that same mouse-down, so the table stays for those
    // frames (a flash) rather than dropping the typed number.
    const bool advancedOpen = ImGui::CollapsingHeader("Advanced");
    const bool committing = ImGui::GetFrameCount() - lankilaEditingFrame_ <= 2;
    if ((advancedOpen || committing) && beginDetailsTable("advanced", labels)) {
        // Per profile: a field being typed in when the panel follows another profile is
        // dropped, not applied to that one.
        ImGui::PushID(profile.id.c_str());
        const auto chipSlider = [&](const char* label, const char* id, double ChipValues::*field,
                                    float min, float max, const char* format) {
            rowLabel(label, true);
            float value = static_cast<float>(chipValues(profile.engine, model).*field);
            released |= releasedSlider(id, value, min, max, format, dragging);
            applySliderValue(profile.engine, model, field, value);
        };
        if (controls.filterCurves) {
            ImGui::BeginDisabled(!controls.filterTuning);
            chipSlider("Curve", "##curve", &ChipValues::filterCurve, 0.0f, 1.0f, "%.2f");
            ImGui::SetItemTooltip("%s\n%s+click to type a value.",
                                  is6581 ? "Filter centre frequency: 0 dark, 1 bright"
                                         : "Filter centre frequency: 0 bright, 1 dark "
                                           "(the other way round from the 6581)",
                                  widgets::commandKeyName());
            ImGui::EndDisabled();
        }
        if (controls.combinedWaveforms) {
            rowLabel("Waveforms", true);
            changed |= waveformsCombo("##waveforms", profile.engine, model, true);
        }
        if (controls.filterBias) {
            ImGui::BeginDisabled(!controls.filterTuning);
            const float range = static_cast<float>(is6581 ? maxResidBias6581 : maxResidBias8580);
            chipSlider("Bias", "##bias", &ChipValues::residBias, -range, range, "%.0f mV");
            if (is6581) {
                ImGui::SetItemTooltip("Filter DAC bias: positive raises the cutoff. VICE's "
                                      "SidResidFilterBias, default 500 there.\n"
                                      "%s+click to type a value.", widgets::commandKeyName());
            } else {
                ImGui::SetItemTooltip("Filter gate voltage bias: positive raises the cutoff. "
                                      "VICE's SidResid8580FilterBias, default 0 there.\n"
                                      "%s+click to type a value.", widgets::commandKeyName());
            }
            ImGui::EndDisabled();
        }
        if (controls.lankilaFilter) {
            // Typed, not dragged: the values span decades, and the ini's users know them as
            // numbers. Each applies when its field is left (Enter, Tab or a click
            // elsewhere), so a half-typed number never restarts the engine.
            if (is6581) {
                for (const LankilaField<Lankila6581>& field : lankilaFields6581()) {
                    changed |= lankilaValueRow(field, profile.engine, profile.engine.lankila6581,
                                               controls.filterTuning, lankilaEditingFrame_);
                }
            } else {
                for (const LankilaField<Lankila8580>& field : lankilaFields8580()) {
                    changed |= lankilaValueRow(field, profile.engine, profile.engine.lankila8580,
                                               controls.filterTuning, lankilaEditingFrame_);
                }
            }
            rowLabel("Cutoff");
            const std::string cutoffs = lankilaCutoffsText(profile.engine, model);
            ImGui::BeginDisabled(!controls.filterTuning);
            textDim(cutoffs);
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Where the filter cuts off at FC 0, 1024 and 2047, from these "
                                  "values%s",
                                  is6581 ? ", for quiet signals: louder ones through the filter "
                                           "raise it, as on the real 6581"
                                         : "");
        }
        ImGui::PopID();
        ImGui::EndTable();
    }

    ImGui::Spacing();
    Profile defaults = builtInProfile(model);
    defaults.id = profile.id;
    defaults.name = profile.name;
    defaults.extra = profile.extra;
    normalize(profile);
    ImGui::BeginDisabled(profile == defaults);
    if (ImGui::Button("Reset to defaults")) {
        profile = defaults;
        changed = true;
    }
    ImGui::SetItemTooltip("This chip's default settings, every engine's values included; "
                          "the name stays");
    ImGui::EndDisabled();
    ImGui::EndDisabled(); // builtIn

    drawProfileDefaults(set, commands);

    if ((changed || released) && !builtIn) {
        normalize(profile);
        commands.profile = profile;
        profileDraft_.reset();
    } else if (dragging) {
        profileDraft_ = profile;
    } else {
        profileDraft_.reset();
    }
    ImGui::End();
}

void MainWindow::drawProfileDefaults(const ProfileSet& set, Commands& commands)
{
    ImGui::Spacing();
    if (!ImGui::CollapsingHeader("Defaults")) {
        return;
    }
    const auto labels = {"6581 tunes", "8580 tunes", "Unknown chip", "Unknown clock"};
    if (!beginDetailsTable("defaults", labels)) {
        return;
    }
    // A tune's header picks the profile: its chip's default, or for a header that says
    // neither (or either), the default of the chip picked under "Unknown chip".
    for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        const bool is6581 = model == ChipModel::Mos6581;
        rowLabel(is6581 ? "6581 tunes" : "8580 tunes", true);
        const Profile& current = set.defaultFor(model);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo(is6581 ? "##default6581" : "##default8580", current.name.c_str())) {
            const auto item = [&](const Profile& p) {
                ImGui::PushID(p.id.c_str());
                if (ImGui::Selectable(p.name.c_str(), p.id == current.id) && p.id != current.id) {
                    commands.defaultProfile = DefaultProfile{model, p.id};
                }
                ImGui::PopID();
            };
            for (const Profile& p : set.builtIns()) {
                item(p);
            }
            for (const Profile& p : set.userProfiles()) {
                item(p);
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("The profile for tunes whose header says %s",
                              is6581 ? "6581" : "8580");
    }

    rowLabel("Unknown chip", true);
    static constexpr const char* chips[] = {"6581", "8580"};
    int chip = set.defaults().unknown == ChipModel::Mos8580 ? 1 : 0;
    if (widgets::segmented("unknownChip", chip, chips)) {
        commands.unknownChipDefault = chip == 0 ? ChipModel::Mos6581 : ChipModel::Mos8580;
    }
    ImGui::SetItemTooltip("Tunes whose header says neither chip, or either, get that chip's "
                          "default profile");

    rowLabel("Unknown clock", true);
    static constexpr const char* clocks[] = {"PAL", "NTSC"};
    int clock = set.defaults().clock == ClockMode::Ntsc ? 1 : 0;
    if (widgets::segmented("unknownClock", clock, clocks)) {
        commands.preferredClock = clock == 0 ? ClockMode::Pal : ClockMode::Ntsc;
    }
    ImGui::SetItemTooltip("For tunes whose header says neither PAL nor NTSC, or both, "
                          "unless the profile picks one");
    ImGui::EndTable();
}

void MainWindow::drawOutput(const PlayerSnapshot& player, const OutputView& output,
                            Commands& commands)
{
    if (!ImGui::Begin(outputPanelName, &showOutput_)) {
        deviceListOpen_ = false;
        ImGui::End();
        return;
    }

    if (beginDetailsTable("output")) {
        rowLabel("Device", true);
        std::string current = "System default";
        if (output.selectedDevice.empty()) {
            if (output.open && !output.deviceName.empty()) {
                current += " (" + std::string(output.deviceName) + ")";
            }
        } else {
            current = output.deviceName.empty() ? std::string("Unavailable device")
                                                : std::string(output.deviceName);
            for (const AudioDeviceInfo& device : output.devices) {
                if (device.id == output.selectedDevice) {
                    current = device.name;
                }
            }
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##device", current.c_str())) {
            if (!deviceListOpen_) {
                // The list is fresh from the next frame on.
                commands.listDevices = true;
                deviceListOpen_ = true;
            }
            if (ImGui::Selectable("System default", output.selectedDevice.empty()) &&
                !output.selectedDevice.empty()) {
                commands.device = std::string();
            }
            ImGui::SetItemTooltip("Follows the system's choice, also when it changes");
            ImGui::Separator();
            for (std::size_t i = 0; i < output.devices.size(); ++i) {
                const AudioDeviceInfo& device = output.devices[i];
                ImGui::PushID(static_cast<int>(i));
                const bool selected = device.id == output.selectedDevice;
                if (ImGui::Selectable(device.name.c_str(), selected) && !selected) {
                    commands.device = device.id;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        } else {
            deviceListOpen_ = false;
        }

        rowLabel("Volume", true);
        float db = dbFromGain(player.volume);
        const float muteWidth = ImGui::CalcTextSize("Unmute").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 4.0f,
                                         ImGui::GetContentRegionAvail().x - muteWidth -
                                             ImGui::GetStyle().ItemSpacing.x));
        // Volume is cheap to change, so it applies while dragging.
        if (ImGui::SliderFloat("##volume", &db, minVolumeDb, maxVolumeDb, "%.1f dB",
                               ImGuiSliderFlags_AlwaysClamp)) {
            commands.volume = gainFromDb(db);
        }
        ImGui::SetItemTooltip("%s+click to type a value", widgets::commandKeyName());
        ImGui::SameLine();
        if (player.muted) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
        }
        if (ImGui::Button(player.muted ? "Unmute" : "Mute", ImVec2(muteWidth, 0.0f))) {
            commands.muted = !player.muted;
        }
        if (player.muted) {
            ImGui::PopStyleColor();
        }
        ImGui::EndTable();
    }

    ImGui::Spacing();
    if (output.open) {
        char line[160];
        std::snprintf(line, sizeof(line), "%.*s, %u Hz, %u channel%s",
                      static_cast<int>(output.backend.size()), output.backend.data(),
                      output.sampleRate, output.channels, output.channels == 1 ? "" : "s");
        textDim(line);
        if (output.deviceSampleRate != 0 && output.deviceSampleRate != output.sampleRate) {
            std::snprintf(line, sizeof(line), "The device runs at %u Hz; miniaudio converts%s",
                          output.deviceSampleRate,
                          output.rateChangePending
                              ? " until the next tune, subtune, stop or seek."
                              : ".");
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            textWrapped(line);
            ImGui::PopStyleColor();
        }
        std::snprintf(line, sizeof(line), "Buffer %u ms, device latency about %u ms",
                      output.bufferMs, output.latencyMs);
        textDim(line);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, widgets::errorColor());
        textWrapped(output.error.empty() ? std::string_view("No audio output is open.")
                                         : output.error);
        ImGui::PopStyleColor();
        if (ImGui::Button("Try again")) {
            commands.reopenOutput = true;
        }
    }
    ImGui::End();
}

} // namespace flipsid::ui
