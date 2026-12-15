// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The player's panels: Engine and Output, and Tune Info's rows for what plays
// (main_window.h). The transport is the top bar's (top_bar.cpp).

#include "widgets.h"

#include <flipsid/engines/chip_presets.h>
#include <flipsid/mixer/protocol.h>
#include <flipsid/engines/grue_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/profiles/profile_store.h>
#include <flipsid/ui/device_list.h>
#include <flipsid/ui/engine_controls.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/theme.h>

#include <imgui.h>
#include <imgui_internal.h> // ImGuiComboFlags_CustomPreview, BeginComboPreview()

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace flipsid::ui {
namespace {

using widgets::itemTooltip;
using widgets::rowLabel;
using widgets::textDim;

void textWrapped(std::string_view text)
{
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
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

// A tooltip in widgets::tooltipText()'s two parts: what it does, then the technical names.
struct TooltipText {
    std::string text;
    std::string technical;
};

// A full-width combo that shows `preview`. items() draws the list and returns whether the
// user picked something else; tooltip() the combo's own tooltip, only made when it shows.
bool previewCombo(const char* id, std::string_view preview, const std::function<bool()>& items,
                  const std::function<TooltipText()>& tooltip,
                  ImGuiComboFlags flags = ImGuiComboFlags_None)
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool picked = false;
    if (ImGui::BeginCombo(id, std::string(preview).c_str(), flags)) {
        picked = items();
        ImGui::EndCombo();
    }
    if (widgets::beginItemTooltip()) {
        const TooltipText t = tooltip();
        widgets::tooltipText(t.text, t.technical);
        widgets::endTooltip();
    }
    return picked;
}

// "Cmd+click to type a value.", the sliders' last tooltip line.
std::string typeHint()
{
    return std::string(widgets::commandKeyName()) + "+click to type a value.";
}

constexpr ChipModel modelOf(Preset6581)
{
    return ChipModel::Mos6581;
}

constexpr ChipModel modelOf(Preset8580)
{
    return ChipModel::Mos8580;
}

// What the engine (reSIDfp or reSID) takes from a SOASC preset, for tooltips.
std::string valuesLine(const ReSidFpSettings&, const SoascValues& values)
{
    return "reSIDfp: " + chipValuesText(values.residFp);
}

std::string valuesLine(const ReSidSettings&, const SoascValues& values)
{
    return "reSID: " + chipValuesText(values.resid);
}

// The setters a SOASC preset goes through, for the preset combo's technical line.
std::string presetSetters(const ReSidFpSettings&)
{
    return "Sets libsidplayfp's ReSIDfpBuilder::filter6581Curve() or filter8580Curve() and "
           "combinedWaveformsStrength().";
}

std::string presetSetters(const ReSidSettings&)
{
    return "Sets reSID's filter bias, VICE's SidResidFilterBias or SidResid8580FilterBias.";
}

std::string currentValuesLine(const ReSidFpSettings& settings, ChipModel model)
{
    return "reSIDfp: " + chipValuesText(chipValues(settings, model));
}

std::string currentValuesLine(const ReSidSettings& settings, ChipModel model)
{
    return "reSID: " + chipValuesText(chipValues(settings, model));
}

// A chip model's SOASC preset for reSIDfp or reSID: picking one sets its values. Custom
// can't be picked; it's what a hand edit under "Advanced" makes.
template <typename Settings, typename Preset, std::size_t N>
bool presetCombo(const char* id, Settings& settings, Preset current,
                 const std::array<Preset, N>& presets)
{
    constexpr ChipModel model = modelOf(Preset{});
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
            itemTooltip(p.about, valuesLine(settings, p.values));
        }
        ImGui::Selectable("Custom", current == Preset::Custom, ImGuiSelectableFlags_Disabled);
        itemTooltip("Made by changing this chip's values under Advanced.");
        return picked;
    };
    const auto tooltip = [&] {
        const ChipPreset* p = chipPreset(current);
        const std::string about = p != nullptr ? std::string(p->about)
                                               : std::string("Changed by hand under Advanced");
        return TooltipText{
            about + "\n" + currentValuesLine(settings, model) +
                "\n\nEach preset sets this chip's values to match one of the real chips SOASC "
                "recorded HVSC with (one per revision), fitted to those recordings; Default is "
                "the engine's own. Changing a value under Advanced makes it Custom.",
            presetSetters(settings)};
    };
    return previewCombo(id, presetName(current), items, tooltip);
}

// reSIDfp-grue's chip profiles for a model. In VICE's order;
// Custom can't be picked, as with the other engines' presets.
bool gruePresetCombo(const char* id, GrueSettings& settings, ChipModel model)
{
    const bool is6581 = model == ChipModel::Mos6581;
    const GruePreset current = is6581 ? settings.preset6581 : settings.preset8580;
    const std::size_t count = is6581 ? gruePresets6581().size() : gruePresets8580().size();
    const auto items = [&] {
        bool picked = false;
        for (std::size_t i = 0; i < count; ++i) {
            const auto preset = static_cast<GruePreset>(i);
            const GruePresetInfo* p = gruePreset(model, preset);
            ImGui::PushID(static_cast<int>(i));
            // The names are literals, so data() is null-terminated.
            if (ImGui::Selectable(p->name.data(), preset == current) && preset != current) {
                applyGruePreset(settings, model, preset);
                picked = true;
            }
            if (preset == current) {
                ImGui::SetItemDefaultFocus();
            }
            if (widgets::beginItemTooltip()) {
                widgets::tooltipText(std::string(p->about),
                                     "VICE fork (vice-gsync) chip profile: \"" +
                                         std::string(p->viceName) + "\"");
                widgets::endTooltip();
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        ImGui::Selectable("Custom", current == GruePreset::Custom, ImGuiSelectableFlags_Disabled);
        itemTooltip("A profile file whose values aren't one chip profile's any more.");
        return picked;
    };
    const auto tooltip = [&] {
        const GruePresetInfo* p = gruePreset(model, current);
        const std::string about =
            p != nullptr ? std::string(p->about) : std::string("Values from a profile file");
        return TooltipText{
            about + (is6581 ? "\n\nThe VICE fork's chip profiles: real 6581s (Grue's, Trurl's "
                              "and Rixa's), each fitted to its own recording of a frame-exact "
                              "SID test program. Default is the library's own 6581. Each is a "
                              "ready-made profile too."
                            : "\n\nThe VICE fork's 8580 chip profiles: five recorded 8580R5s "
                              "(Grue's, Rixa's and Trurl's) and their average. Default is the "
                              "library's own 8580. The resonance is shared by every 8580 that "
                              "plays at once (dual SID's two 8580s get the last one's). Each is "
                              "a ready-made profile too."),
            is6581 ? "VICE: SidResid6581... resources (Settings > Audio > SID > chip profile)."
                   : "VICE: SidResid8580... resources (Settings > Audio > SID > chip profile)."};
    };
    return previewCombo(id, gruePresetName(model, current), items, tooltip,
                        ImGuiComboFlags_HeightLargest);
}

// Lankila's presets for a model: each sets the model's values. In the ini's order, which
// keeps each contributor's together; Custom can't be picked, like the SOASC presets'
// (presetCombo()).
bool lankilaPresetCombo(const char* id, LankilaSettings& settings, ChipModel model)
{
    const bool is6581 = model == ChipModel::Mos6581;
    const LankilaPreset current = is6581 ? settings.preset6581 : settings.preset8580;
    const std::size_t count = is6581 ? lankilaPresets6581().size() : lankilaPresets8580().size();
    const auto info = [&](std::size_t i) -> const LankilaPresetInfo& {
        return is6581 ? lankilaPresets6581()[i].info : lankilaPresets8580()[i].info;
    };
    // A preset's values and where they put the cutoff, for its tooltip.
    const auto valuesText = [&](const LankilaSettings& values) {
        return (is6581 ? lankilaValuesText(values.mos6581) : lankilaValuesText(values.mos8580)) +
               "\nCutoff at FC 0, 1024, 2047: " + lankilaCutoffsText(values, model);
    };
    const auto items = [&] {
        bool picked = false;
        for (std::size_t i = 0; i < count; ++i) {
            const LankilaPresetInfo& p = info(i);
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
            if (widgets::beginItemTooltip()) {
                LankilaSettings values = settings;
                applyLankilaPreset(values, model, preset);
                widgets::tooltipText(std::string(p.about) + "\n" + valuesText(values),
                                     p.section.empty()
                                         ? std::string("The builder's own values.")
                                         : "sidplay2.ini: [" + std::string(p.section) + "]");
                widgets::endTooltip();
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        ImGui::Selectable("Custom", current == LankilaPreset::Custom, ImGuiSelectableFlags_Disabled);
        itemTooltip("Made by changing this chip's values under Advanced.");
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
        const std::string technical =
            p != nullptr && !p->section.empty()
                ? "sidplay2.ini: [" + std::string(p->section) + "]"
                : std::string("The values are sidplay2.ini's [Filter...] keys (Advanced).");
        return TooltipText{
            about + "\n" + valuesText(settings) +
                "\n\nsidplay2-fp's community presets, each made for one real chip, most fitted "
                "to its measured cutoff curve; Default is the engine's own values. Each is a "
                "ready-made profile too. Changing a value under Advanced makes it Custom.",
            technical};
    };
    // 23 presets: room for all of them without scrolling where the window allows.
    return previewCombo(id, lankilaPresetName(model, current), items, tooltip,
                        ImGuiComboFlags_HeightLargest);
}

// One of Lankila's values, typed: applies when the field is left, clamped to its range.
// The model's preset becomes Custom when the value changed. editingFrame: set to the frame
// count while the field is active.
template <typename Values>
bool lankilaValueRow(const LankilaField<Values>& field, LankilaSettings& settings,
                     const Values& values, bool filter, int& editingFrame)
{
    rowLabel(std::string(field.label).c_str(), true);
    // Without the filter the voice nonlinearity (the DACs) and the distortion point (the
    // waveshaper on the whole output, FilterFP::clock()) still do something.
    bool filterOnly = true;
    if constexpr (std::is_same_v<Values, Lankila6581>) {
        filterOnly = field.value != &Lankila6581::voiceNonlinearity &&
                     field.value != &Lankila6581::distortionNonlinearity;
    }
    ImGui::BeginDisabled(filterOnly && !filter);
    // Room for the widest unit on every row, so the fields line up and none is cut off.
    const float unitWidth = std::max(ImGui::CalcTextSize("ohm").x, ImGui::CalcTextSize("Hz").x) +
                            ImGui::GetStyle().ItemInnerSpacing.x;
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
    if (widgets::beginItemTooltip()) {
        const std::string unit = field.unit.empty() ? "" : " " + std::string(field.unit);
        const std::string text =
            std::string(field.help) + "\n" + compactNumber(field.range.min) + " to " +
            compactNumber(field.range.max) + unit + ", default " +
            compactNumber(Values{}.*field.value) + unit + "." +
            (filterOnly ? " Only with the filter on." : "") +
            "\nType a value (3.3e6 works too); Enter or leaving the field applies it.";
        widgets::tooltipText(text, "sidplay2.ini: " + std::string(field.iniName));
        widgets::endTooltip();
    }
    if (!field.unit.empty()) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        textDim(field.unit);
    }
    ImGui::EndDisabled();
    return typed && commitLankilaValue(settings, field, value);
}

// reSIDfp's combined waveforms strength for a model.
bool waveformsCombo(const char* id, ReSidFpSettings& settings, ChipModel model)
{
    ReSidFpChip values = chipValues(settings, model);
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
                editChip(settings, model, values);
                picked = true;
            }
        }
        return picked;
    };
    const auto tooltip = [] {
        return TooltipText{
            "How a voice sounds when a tune plays two waveforms on it at once (saw and "
            "triangle, pulse and saw...): real chips differ a lot there. Weak, Average "
            "(default) or Strong, each fitted to one sampled chip; the 6581R4 preset uses Strong. "
            "Only tunes that combine waveforms change.",
            "libsidplayfp: ReSIDfpBuilder::combinedWaveformsStrength() (AVERAGE, WEAK, "
            "STRONG)."};
    };
    return previewCombo(id, preview, items, tooltip);
}

// A slider over one of the Experimental values: shows the dragged value while held and
// applies when released, as Advanced's do (releasedSlider()).
void valueSlider(const char* label, const char* id, double& value, const ValueRange& range,
                 const char* format, bool& released, bool& dragging)
{
    rowLabel(label, true);
    float moved = static_cast<float>(value);
    released |= releasedSlider(id, moved, static_cast<float>(range.min),
                               static_cast<float>(range.max), format, dragging);
    applySliderValue(value, moved);
}

// reSIDfp's Experimental rows (ReSidFpExperimental), libresidfp's own 0..1 each.
void drawReSidFpExperimental(ReSidFpExperimental& x, bool is6581, bool& released, bool& dragging)
{
    valueSlider("DAC leakage", "##dacLeakage", x.dacLeakage, residFpExperimentalRange, "%.2f",
                released, dragging);
    itemTooltip("How much a switched-off bit of the waveform and envelope DACs still lets "
                "through, so a voice whose envelope has closed still leaks a trace of its wave. "
                "1 (default) is the measured leakage, 0.75 % of a bit's weight on the 6581 and "
                "0.35 % on the 8580; 0 is an ideal DAC. A small change: under 1 % on a test "
                "tone.\n" +
                    typeHint(),
                "libsidplayfp: ReSIDfpBuilder::dacLeakage(), 0 to 1 (libresidfp's "
                "SID::setDacLeakage()).");
    if (is6581) {
        // The DAC code it puts the zero at, beside the value.
        char format[48];
        std::snprintf(format, sizeof(format), "%%.2f (DAC 0x%03X)",
                      0x380u + static_cast<unsigned>((1.0 - x.offset6581) * 0x200));
        valueSlider("6581 offset", "##offset6581", x.offset6581, residFpExperimentalRange, format,
                    released, dragging);
        itemTooltip("Where the 6581's waveform output has its zero, which sets the DC step each "
                    "voice makes as its envelope rises and falls: the thump at a note's start "
                    "and end, and how loud volume-register digis come out. 1 (default, DAC "
                    "code 0x380) gives loud digis, 0 (0x580) average ones, as libsidplayfp "
                    "puts it; on a saw test tone the step was a third smaller at 0. 6581 "
                    "only.\n" +
                        typeHint(),
                    "libsidplayfp: ReSIDfpBuilder::offset6581(), 0 to 1 (libresidfp's "
                    "SID::setOffset6581(): 0x380 + (1 - x) \xC3\x97 0x200). Upstream calls a "
                    "reasonable range undetermined.");
    }
    {
        const double ohms = 1e3 + (1.0 - x.dcbRes) * 9e3;
        const double hz = 1.0 / (2.0 * 3.14159265358979 * ohms * 10e-6);
        char format[48];
        std::snprintf(format, sizeof(format), "%%.2f (%.1f kohm, %.1f Hz)", ohms / 1e3, hz);
        valueSlider("DC blocker", "##dcbRes", x.dcbRes, residFpExperimentalRange, format,
                    released, dragging);
    }
    itemTooltip("How fast the DC after the chip dies away. The C64's 10 uF output capacitor and "
                "the input of whatever it's plugged into make a high-pass; this is that "
                "input's resistance: 10 kohm at 0 (default, 1.6 Hz) to 1 kohm at 1 (16 Hz, what "
                "classic reSID assumes). Higher values make thumps and DC steps fade about ten "
                "times faster, and take a little off the deepest bass.\n" +
                    typeHint(),
                "libsidplayfp: ReSIDfpBuilder::dcbRes(), 0 to 1 (libresidfp's "
                "SID::setDCBRes()).");
}

// reSID's Experimental rows: the resampler's passband and gain (greyed out unless the sound
// resamples) and the external filter. Returns whether the switch changed; the sliders
// report through released and dragging.
bool drawReSidExperimental(ReSidSettings& resid, const EngineControls& controls, bool is6581,
                           bool& released, bool& dragging)
{
    // [PROPOSED] Hz rather than VICE's percent of half the sample rate, so reSID's own default
    // (20 kHz) is one value at every output rate.
    ImGui::BeginDisabled(!controls.resampleTuning);
    valueSlider("Passband", "##passband", resid.passband, residPassbandRange, "%.0f Hz", released,
                dragging);
    itemTooltip("Where the resampler starts rolling off the treble. Lower values roll it off "
                "from lower down and let more aliasing through: the filter only shuts at the "
                "sample rate minus this. 0 to 20000 Hz, default 20000, and at most 90 % of half "
                "the sample rate (19845 Hz at 44.1 kHz). Only with Resample.\n" +
                    typeHint(),
                std::string("reSID: set_sampling_parameters()' pass_freq. VICE: ") +
                    (is6581 ? "SidResidPassband" : "SidResid8580Passband") +
                    ", the same in percent of half the sample rate (default 90).");
    valueSlider("Gain", "##resamplerGain", resid.resamplerGain, residGainRange, "%.0f %%",
                released, dragging);
    itemTooltip("The resampler's output level: 97 % (default) leaves a little headroom against "
                "clipping; 100 % is 0.26 dB louder, 90 % 0.65 dB quieter. 90 to 100 %. Only "
                "with Resample.\n" +
                    typeHint(),
                std::string("reSID: set_sampling_parameters()' filter_scale (0.97). VICE: ") +
                    (is6581 ? "SidResidGain." : "SidResid8580Gain."));
    ImGui::EndDisabled();

    rowLabel("External filter", true);
    const bool changed = ImGui::Checkbox("The C64's output stage", &resid.externalFilter);
    itemTooltip("On (default): reSID's model of the C64's output stage after the chip, a "
                "~16 kHz low-pass and a ~16 Hz high-pass: how a C64 sounds.\nOff: the chip's raw "
                "output, its DC offset too, so starting, stopping and seeking can click, loud "
                "tunes clip sooner (the 8580's DC alone is about a quarter of full scale), and "
                "volume-register steps (digis) sound harsher; no treble roll-off either, so a "
                "little brighter. With every sampling method.",
                "reSID: SID::enable_external_filter() (extfilt.h).");
    return changed;
}

int pickerHistory(ImGuiInputTextCallbackData* data)
{
    if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        *static_cast<int*>(data->UserData) += data->EventKey == ImGuiKey_UpArrow ? -1 : 1;
    }
    return 0;
}

std::string groupName(const PickerRow& row)
{
    return std::string(modelKey(row.model));
}

constexpr const char* playingMark = "  \xE2\x96\xB6"; // ▶

// The tunes whose default a profile is: "6581 tunes", "6581 and 8580 tunes"; empty for none.
std::string defaultFor(const ProfileSet& set, std::string_view id)
{
    const bool for6581 = set.defaults().for6581 == id;
    const bool for8580 = set.defaults().for8580 == id;
    if (for6581 && for8580) {
        return "6581 and 8580 tunes";
    }
    return for6581 ? "6581 tunes" : for8580 ? "8580 tunes" : "";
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

std::optional<std::string> MainWindow::profilePicker(const char* id, const ProfileSet& set,
                                                     std::string_view currentId,
                                                     std::string_view playingId,
                                                     std::string_view preview)
{
    PickerState& state = pickers_[id];
    std::optional<std::string> picked;
    const Profile* current = set.playable(currentId);
    if (openPicker_ && std::string_view(id) == "##profile") {
        // As a click on it would: BeginCombo()'s own popup id.
        ImGui::OpenPopupEx(ImHashStr("##ComboPopup", 0, ImGui::GetID(id)), ImGuiPopupFlags_None);
        openPicker_ = false;
    }
    const bool open =
        ImGui::BeginCombo(id, nullptr,
                          static_cast<ImGuiComboFlags>(ImGuiComboFlags_CustomPreview) |
                              ImGuiComboFlags_HeightLargest);
    // The preview's text items below would become the last item, so a tooltip after the
    // picker would show only over the name, not over the whole combo.
    const ImGuiLastItemData combo = ImGui::GetCurrentContext()->LastItemData;
    if (open) {
        const bool appearing = ImGui::IsWindowAppearing();
        if (appearing) {
            state.filter[0] = '\0';
            // Opens on the engine of what's chosen here (else of what plays): only that
            // engine's profiles, with the others a click away (the user, 2026-12-15).
            const Profile* shown = current != nullptr ? current : set.playable(playingId);
            state.engine = -1;
            if (shown != nullptr) {
                const auto at = std::ranges::find(allEngines, shown->sound.engine());
                state.engine = static_cast<int>(at - allEngines.begin());
            }
        }
        static constexpr const char* engineLabels[] = {"reSIDfp", "reSID", "Lankila", "grue",
                                                       "All"};
        static constexpr const char* engineTips[] = {
            "reSIDfp's profiles", "reSID's profiles", "Lankila's resid-fp profiles",
            "reSIDfp-grue's profiles: the VICE fork's measured chips", "Every engine's profiles"};
        int engineTab = state.engine < 0 ? static_cast<int>(allEngines.size()) : state.engine;
        bool engineChanged = false;
        if (widgets::segmented("##engines", engineTab, engineLabels, 0.0f, engineTips)) {
            state.engine = engineTab == static_cast<int>(allEngines.size()) ? -1 : engineTab;
            engineChanged = true;
        }
        if (appearing || engineChanged) {
            ImGui::SetKeyboardFocusHere();
        }
        // Typing filters by name; the list keys work while typing (memory rule: lists get
        // the arrows, PageUp/PageDown and Home/End; Shift and Alt pick ranges and move
        // rows, which a single choice hasn't got).
        int move = 0;
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool entered = ImGui::InputTextWithHint(
            "##filter", "Filter", state.filter.data(), state.filter.size(),
            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory,
            pickerHistory, &move);
        const bool typing = ImGui::IsItemActive();
        const bool edited = ImGui::IsItemEdited();
        const std::optional<Engine> engine =
            state.engine < 0 ? std::nullopt
                             : std::optional(allEngines[static_cast<std::size_t>(state.engine)]);
        const std::vector<PickerRow> rows =
            profilePickerRows(set, playingId, state.filter.data(), engine);
        if (appearing || engineChanged) {
            state.cursor = pickerRowOf(rows, currentId);
            state.scrollToCursor = true;
        } else if (edited) {
            state.cursor = movePickerCursor(rows, rows.size(), 1);
            state.scrollToCursor = true;
        }
        if (typing) {
            const int page = std::max(4, static_cast<int>(ImGui::GetContentRegionAvail().y /
                                                          ImGui::GetFrameHeightWithSpacing()) -
                                             1);
            const int size = static_cast<int>(rows.size());
            const std::pair<ImGuiKey, int> keys[] = {
                {ImGuiKey_PageUp, -page}, {ImGuiKey_PageDown, page},
                {ImGuiKey_Home, -size},   {ImGuiKey_End, size},
            };
            for (const auto& [key, delta] : keys) {
                if (ImGui::IsKeyPressed(key)) {
                    move += delta;
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                ImGui::CloseCurrentPopup();
            }
        }
        if (move != 0) {
            state.cursor = movePickerCursor(rows, state.cursor, move);
            state.scrollToCursor = true;
        }
        if (entered && state.cursor < rows.size() && rows[state.cursor].profile != nullptr) {
            picked = rows[state.cursor].profile->id;
            ImGui::CloseCurrentPopup();
        }
        if (rows.empty()) {
            textDim(engine ? "No profile of this engine has that in its name: try All."
                           : "No profile has that in its name.");
        }
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const PickerRow& row = rows[i];
            if (row.profile == nullptr) {
                ImGui::SeparatorText(groupName(row).c_str());
                continue;
            }
            const Profile& p = *row.profile;
            ImGui::PushID(p.id.c_str());
            const std::string label = p.name + (row.playing ? playingMark : "");
            const float left = ImGui::GetCursorPosX();
            // Only the cursor is lit, so Enter's row is plain; the current one says so.
            if (ImGui::Selectable(label.c_str(), i == state.cursor)) {
                picked = p.id;
            }
            const bool isCurrent = p.id == currentId;
            if (row.modified || isCurrent) {
                ImGui::SameLine(left + ImGui::CalcTextSize(label.c_str()).x +
                                ImGui::GetStyle().ItemSpacing.x);
                textDim(row.modified && isCurrent ? "(modified, current)"
                        : row.modified            ? "(modified)"
                                                  : "(current)");
            }
            if (i == state.cursor && state.scrollToCursor) {
                ImGui::SetScrollHereY();
            }
            widgets::setItemTooltip("%s %s profile%s%s", engineName(row.engine).data(),
                                  modelKey(row.model).data(),
                                  row.modified ? ", changed and not saved" : "",
                                  row.playing ? ", playing" : "");
            ImGui::PopID();
        }
        state.scrollToCursor = false;
        ImGui::EndCombo();
    }
    // Drawn into the closed combo afterwards: the name, dim "(modified)" and the mark.
    if (ImGui::BeginComboPreview()) {
        if (!preview.empty()) {
            ImGui::TextUnformatted(preview.data(), preview.data() + preview.size());
        } else if (current != nullptr) {
            ImGui::TextUnformatted(current->name.c_str());
            if (set.modified(current->id)) {
                ImGui::SameLine();
                textDim("(modified)");
            }
            if (current->id == playingId) {
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::TextUnformatted(playingMark);
            }
        }
        ImGui::EndComboPreview();
    }
    ImGui::GetCurrentContext()->LastItemData = combo;
    return picked;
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

    // First, open: which profile a tune gets is the first choice to make, before what a
    // profile is made of (the user, 2026-10-07).
    drawProfileDefaults(set, view, commands);

    // The panel follows what plays: a new tune (or a changed default) shows its profile,
    // until another is picked here. While comparing it stays on the profile compared
    // from, so Back returns to the same place [PROPOSED].
    if (view.playing.id != followedProfile_) {
        followedProfile_ = view.playing.id;
        if (!followedProfile_.empty()) {
            editedProfile_ = followedProfile_;
            dragged_.reset();
        }
    }
    const Profile* shown = set.playable(editedProfile_);
    if (shown == nullptr) {
        // Deleted, or replaced by Restore default profiles.
        shown = &set.defaultFor(ChipModel::Auto);
        editedProfile_ = shown->id;
        dragged_.reset();
    }
    if (dragged_ && dragged_->id != shown->id) {
        dragged_.reset();
    }
    // What's shown is what plays: the draft while there is one. Every change makes a new
    // draft (Commands::profileDraft); nothing reaches the profile itself until Save.
    Profile profile = dragged_.value_or(*shown);
    const bool modified = set.modified(profile.id);
    const Profile* saved = set.find(profile.id);
    bool changed = false;
    bool released = false;
    bool dragging = false;

    // The profile editor, which Defaults above picks from: collapsible as a whole, with
    // Advanced inside it (the user, 2026-10-07). A Lankila value being typed still
    // applies when either is collapsed on the same click (committing).
    const bool committing = ImGui::GetFrameCount() - lankilaEditingFrame_ <= 2;
    if (openAdvanced_) {
        ImGui::SetNextItemOpen(true);
    }
    // Closed at first (the user, 2026-10-07): Defaults is what most people change.
    const bool profilesOpen = ImGui::CollapsingHeader("Profiles");
    itemTooltip("Shows and edits one profile: its engine, chip, preset and values. A change "
                "is a draft, marked Modified, until you Save or Revert it; tunes that use the "
                "profile play the draft meanwhile.");
    if (profilesOpen || committing) {
        // Which profile, and Delete.
        {
            const float deleteWidth =
                ImGui::CalcTextSize("Delete").x + ImGui::GetStyle().FramePadding.x * 2.0f;
            ImGui::SetNextItemWidth(std::max(
                ImGui::GetContentRegionAvail().x - deleteWidth - ImGui::GetStyle().ItemSpacing.x,
                80.0f));
            if (const auto picked =
                    profilePicker("##profile", set, profile.id, view.playing.id)) {
                if (*picked != profile.id) {
                    editedProfile_ = *picked;
                    dragged_.reset();
                }
            }
            itemTooltip("The profile to show and edit here: the playing one (\xE2\x96\xB6) until "
                        "you pick another, and again whenever a tune starts with another "
                        "profile. Type in the list to filter it by name.");
            ImGui::SameLine();
            const bool last = set.lastOfModel(profile.id);
            ImGui::BeginDisabled(last);
            if (ImGui::Button("Delete")) {
                askDelete_ = true;
            }
            ImGui::EndDisabled();
            if (last) {
                widgets::setItemTooltip("The last %s profile: tunes need one. Make another first "
                                      "(Save as new\xE2\x80\xA6).",
                                      modelKey(saved != nullptr ? saved->model : profile.model).data());
            } else {
                itemTooltip("Deletes this profile, after asking. Tunes it was the default for get "
                            "another profile of the same chip.");
            }
        }

        // The profile's name, except while it's being typed. Per profile, as the Advanced
        // table: a rename being typed when the panel follows another profile is dropped.
        if (profileNameOf_ != profile.id || !profileNameActive_) {
            const std::size_t length = std::min(profile.name.size(), profileName_.size() - 1);
            std::copy_n(profile.name.data(), length, profileName_.data());
            profileName_[length] = '\0';
            profileNameOf_ = profile.id;
        }
        ImGui::PushID(profile.id.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##name", "Name", profileName_.data(), profileName_.size());
        itemTooltip("The profile's name. Enter or leaving the field renames it, as a change to "
                    "Save or Revert.");
        profileNameActive_ = ImGui::IsItemActive();
        const bool renamed = ImGui::IsItemDeactivatedAfterEdit();
        ImGui::PopID();
        if (renamed && profileName_[0] != '\0' && profile.name != profileName_.data()) {
            profile.name = profileName_.data();
            changed = true;
        }

        // Save, Save as new and Revert: what to do with the changes.
        if (modified) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(themeColor(Color::Warning), "Modified");
            ImGui::SameLine();
            // A model change mustn't leave its old model without a profile.
            const bool keepsModel = saved == nullptr || saved->model == profile.model ||
                                    !set.lastOfModel(profile.id);
            ImGui::BeginDisabled(!keepsModel);
            if (ImGui::Button("Save")) {
                commands.saveProfile = profile.id;
            }
            ImGui::EndDisabled();
            if (keepsModel) {
                itemTooltip("Keeps the changes in this profile: they're what it plays from now "
                            "on, and they're saved with your profiles.");
            } else {
                const std::string_view key = modelKey(saved->model);
                itemTooltip("This draft changes the chip, but it's the last " + std::string(key) +
                            " profile and tunes need one. Save as new\xE2\x80\xA6 instead, or "
                            "make another " + std::string(key) + " profile first.");
            }
            ImGui::SameLine();
        }
        if (ImGui::Button("Save as new\xE2\x80\xA6")) {
            askSaveAs_ = true;
        }
        itemTooltip(modified ? "Saves the changes as a new profile (it asks for a name); this one "
                               "goes back to how it was saved."
                             : "Makes a copy of this profile under a new name, to change without "
                               "touching this one.");
        if (modified) {
            ImGui::SameLine();
            if (ImGui::Button("Revert")) {
                commands.revertProfile = profile.id;
            }
            itemTooltip("Drops the changes: the profile goes back to how it was saved.");
        }
        ImGui::Spacing();

        {
            ScopedFont heading(fonts().heading, fonts().headingSize);
            static constexpr const char* engines[] = {"reSIDfp", "reSID", "Lankila", "reSIDfp-grue"};
            static_assert(std::size(engines) == allEngines.size());
            static constexpr const char* tooltips[] = {
                "The default: libsidplayfp's own engine, Leandro Nini's reSIDfp (grown from "
                "Antti Lankila's resid-fp), with both chips' filters modelled down to the "
                "transistors and fitted to sampled chips.",
                "Dag Lem's classic reSID 1.0 with VICE's current filter code: the sound of "
                "VICE's reSID. It has its own filter bias and fast sampling, and flipSID adds "
                "dither for it.",
                "Antti Lankila's original resid-fp (2007-2011), sidplay2-fp's engine, with its "
                "24 community filter presets (Grue's, Trurl's and others'), each made for one "
                "real chip.",
                "reSIDfp with Grue's work from the VICE fork: its 6581 filter, DACs and mixer "
                "fitted to recordings of real chips, with 18 chip profiles of real 6581s "
                "(Grue's, Trurl's and Rixa's), and the 8580's cutoff DAC and resonance "
                "measured on real chips."};
            static constexpr const char* technical[] = {
                "libresidfp through libsidplayfp 3.x's ReSIDfpBuilder.",
                "VICE's reSID (filter8580new.cc) through flipSID's own builder, ported from "
                "libsidplayfp 2.16.",
                "resid-fp (SIDFP) from libsidplayfp 0.1.1, through flipSID's own builder; the "
                "presets are sidplay2.ini's [Filter...] sections.",
                "libresidfp 1.3.0a from the VICE fork (vice-gsync), through flipSID's own "
                "builder; the presets are the fork's chip profiles, number for number."};
            int engine = static_cast<int>(std::ranges::find(allEngines, profile.sound.engine()) -
                                          allEngines.begin());
            if (widgets::segmented("engine", engine, engines, std::round(ImGui::GetFrameHeight() * 2.0f),
                                   tooltips, technical)) {
                // An edit of this profile: a SOASC preset carries over between reSIDfp and
                // reSID, anything else starts from the engine's Default (switchEngine()).
                switchEngine(profile.sound, allEngines[static_cast<std::size_t>(engine)]);
                if (const Profile* original = set.find(profile.id)) {
                    restoreSavedValues(profile, *original);
                }
                changed = true;
            }
        }
        if (player.switchingEngine) {
            textDim("Switching\xE2\x80\xA6 the new engine is catching up with the tune.");
        } else if (!view.playing.comparingId.empty()) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(themeColor(Color::Warning),
                               "Comparing: playing \"%.*s\".",
                               static_cast<int>(view.playing.comparingName.size()),
                               view.playing.comparingName.data());
            ImGui::SameLine();
            if (ImGui::SmallButton("Back")) {
                commands.endCompare = true;
            }
            itemTooltip("Ends the comparison: the tune's own profile plays again.");
            ImGui::SameLine();
            if (ImGui::SmallButton("Edit")) {
                editProfile(std::string(view.playing.comparingId));
            }
            itemTooltip("Shows the compared profile here, to edit it.");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (const auto other = profilePicker("##compareOther", set, view.playing.comparingId,
                                                 view.playing.id, "Other\xE2\x80\xA6")) {
                commands.compareProfile = *other;
            }
            itemTooltip("Compares with another profile instead.");
        } else if (player.tune && !view.playing.id.empty()) {
            // A comparison, not an edit: nothing changes (DESIGN §4.2). Of what plays, which may
            // not be the profile shown.
            ImGui::AlignTextToFramePadding();
            textDim("Compare with");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (const auto other = profilePicker("##compare", set, {}, view.playing.id,
                                                 "another profile\xE2\x80\xA6")) {
                if (*other != view.playing.id) {
                    commands.compareProfile = *other;
                }
            }
            itemTooltip("Plays the tune with another profile, to hear the difference: nothing "
                        "changes, and Back returns to the tune's own profile.");
        }
        ImGui::Spacing();

        // The profile decides the chip, so only its model's settings are shown, and only its
        // engine's.
        const ChipModel model = profile.model;
        const bool is6581 = model == ChipModel::Mos6581;
        const EngineControls controls = engineControls(profile.sound);
        // Lankila's long labels widen the column only when its rows are shown; both tables
        // take the same list, so their columns line up.
        const auto baseLabels = {"Sampling", "Filter", "Chip", "Preset", "Digis", "Curve",
                                 "Waveforms", "Bias", "Passband", "Gain", "External filter",
                                 "DAC leakage", "6581 offset", "DC blocker"};
        const auto lankilaLabels = {"Sampling", "Filter", "Chip", "Preset", "Digis",
                                    "Voice nonlinearity", "Distortion point", "Base resistance",
                                    "Minimum FET", "Cutoff"};
        const std::initializer_list<const char*> labels =
            controls.lankilaFilter ? lankilaLabels : baseLabels;
        auto* residFp = std::get_if<ReSidFpSettings>(&profile.sound.values);
        auto* resid = std::get_if<ReSidSettings>(&profile.sound.values);
        auto* lankila = std::get_if<LankilaSettings>(&profile.sound.values);

        if (beginDetailsTable("engine", labels)) {
            rowLabel("Sampling", true);
            static constexpr const char* samplings[] = {"Interpolate", "Resample"};
            // How the chip's ~1 MHz output becomes the output's rate (DESIGN §2.4).
            static constexpr const char* samplingTips[] = {
                "Takes the chip's output once per sample, interpolated between the two nearest "
                "cycles, with no anti-alias filter: a little faster, but high notes and noise "
                "can alias (fold back as faint tones that don't belong). DeepSID's JSIDPlay2 "
                "player uses it.",
                "Filters the chip's output (about 1 million values a second) down to the sample "
                "rate with a steep low-pass first, so nothing audible aliases (only above about "
                "20 kHz). The default."};
            // reSID's Fast sampling turns Interpolate into plain point sampling.
            static constexpr const char* fastInterpolateTip =
                "With Fast sampling on: takes the chip's output once per sample, as it is after "
                "the sample's cycles, with no interpolation and no anti-alias filter: the "
                "fastest, but high notes and noise alias more.";
            static constexpr const char* lankilaResampleTip =
                "Filters the chip's output (about 1 million values a second) down to the sample "
                "rate with a steep low-pass first, so nothing audible aliases (only above about "
                "20 kHz). The default. Below an output rate of about 15 kHz Lankila "
                "interpolates instead.";
            static constexpr const char* samplingNames[] = {
                "libsidplayfp: SidConfig::INTERPOLATE. VICE: SidResidSampling 1 (interpolating).",
                "libsidplayfp: SidConfig::RESAMPLE_INTERPOLATE, a windowed-sinc FIR. VICE: "
                "SidResidSampling 2 (resampling)."};
            static constexpr const char* fastSamplingNames[] = {
                "reSID: SAMPLE_FAST. VICE: SidResidSampling 0 (fast).",
                "reSID: SAMPLE_RESAMPLE_FASTMEM. VICE: SidResidSampling 3 (fast resampling)."};
            const bool fast = resid != nullptr && resid->fastSampling;
            const char* const tips[] = {fast ? fastInterpolateTip : samplingTips[0],
                                        lankila != nullptr ? lankilaResampleTip : samplingTips[1]};
            const char* const names[] = {fast ? fastSamplingNames[0] : samplingNames[0],
                                         fast ? fastSamplingNames[1] : samplingNames[1]};
            int sampling = profile.sound.sampling == Sampling::Interpolate ? 0 : 1;
            if (widgets::segmented("sampling", sampling, samplings, 0.0f, tips, names)) {
                profile.sound.sampling = sampling == 0 ? Sampling::Interpolate : Sampling::Resample;
                changed = true;
            }
            if (resid != nullptr) {
                changed |= ImGui::Checkbox("Fast sampling", &resid->fastSampling);
                itemTooltip("With Interpolate it trades accuracy for speed: the chip is clocked "
                            "in jumps of a sample instead of cycle by cycle, about 2.4x faster, "
                            "with more aliasing. With Resample it uses a much finer precomputed "
                            "filter table instead of blending two coarse ones: the same quality, "
                            "but several MB per chip (6.4 MB at 48 kHz) built at every load, and "
                            "it measured no faster here. Default off.",
                            "reSID: SAMPLE_FAST and SAMPLE_RESAMPLE_FASTMEM. VICE: "
                            "SidResidSampling 0 (fast) and 3 (fast resampling).");
                ImGui::SameLine();
                changed |= ImGui::Checkbox("Dither", &resid->dither);
                itemTooltip("Adds a faint hiss of \xC2\xB1" "1 step where the output is rounded "
                            "to 16 bits, so quiet tails and fade-outs fade smoothly instead of "
                            "turning grainy. Not audible at normal levels; renders still "
                            "repeat exactly. Default off.",
                            "flipSID's own output stage: high-pass triangular (TPDF) dither, "
                            "\xC2\xB1" "1 LSB.");
            }

            rowLabel("Filter", true);
            changed |= ImGui::Checkbox("Emulate the filter", &profile.sound.filter);
            itemTooltip("The SID's filter, which tunes use for sweeps, basses and resonant "
                        "sounds. Off, the voices routed to it mostly play unfiltered instead: "
                        "thinner, and the sweeps are gone (a voice 3 the tune has muted with "
                        "3OFF goes silent). The filter's values under Advanced then do nothing; "
                        "the combined waveforms, Lankila's voice nonlinearity and distortion "
                        "point, and the experimental values still apply. Default on.",
                        "libsidplayfp: sidplayfp::filter(), which keeps voices out of the filter "
                        "(the routing bits of $D417). VICE: SidFilters.");

            rowLabel("Chip", true);
            static constexpr const char* chips[] = {"6581", "8580"};
            int chipIndex = is6581 ? 0 : 1;
            if (widgets::segmented("chip", chipIndex, chips)) {
                // [PROPOSED] the engine stays, and the new model's values start from its Default.
                changeModel(profile, chipIndex == 0 ? ChipModel::Mos6581 : ChipModel::Mos8580);
                if (const Profile* original = set.find(profile.id)) {
                    restoreSavedValues(profile, *original);
                }
                changed = true;
            }
            itemTooltip("The SID this profile plays every tune on, whatever the tune was written "
                        "for. 6581: the original C64's; its filter differs a lot from chip to "
                        "chip and distorts when driven hard. 8580: the C64C's, with a cleaner "
                        "filter; volume-register digis are much quieter without digi boost. "
                        "Defaults above picks which tunes get this profile.",
                        "libsidplayfp: SidConfig::defaultSidModel with forceSidModel. VICE: "
                        "SidModel.");

            rowLabel("Preset", true);
            if (lankila != nullptr) {
                changed |= lankilaPresetCombo(is6581 ? "##lankila6581" : "##lankila8580", *lankila,
                                              model);
            } else if (auto* grue = std::get_if<GrueSettings>(&profile.sound.values)) {
                changed |= gruePresetCombo(is6581 ? "##grue6581" : "##grue8580", *grue, model);
            } else if (residFp != nullptr) {
                changed |= is6581 ? presetCombo("##preset6581", *residFp, residFp->preset6581, presets6581)
                                  : presetCombo("##preset8580", *residFp, residFp->preset8580, presets8580);
            } else if (resid != nullptr) {
                changed |= is6581 ? presetCombo("##preset6581", *resid, resid->preset6581, presets6581)
                                  : presetCombo("##preset8580", *resid, resid->preset8580, presets8580);
            }

            if (!is6581) {
                rowLabel("Digis", true);
                changed |= ImGui::Checkbox("8580 digi boost", &profile.sound.digiBoost);
                itemTooltip("Makes samples played through the volume register (drums, speech and "
                            "sampled sounds in many tunes) much louder on the 8580, as the common "
                            "hardware mod does: a DC level on its EXT IN pin. Without it reSIDfp "
                            "and reSID play them at about a sixth of a 6581's level. Default "
                            "off.",
                            "libsidplayfp: SidConfig::digiBoost.");
            }
            ImGui::EndTable();
        }

        // What the presets are made of. Changing one makes the preset Custom.
        ImGui::Spacing();
        // A Lankila value applies in the frame its field is left or the next; a click on the
        // header's arrow collapses it on that same mouse-down, so the table stays for those
        // frames (a flash) rather than dropping the typed number.
        const bool openSections = openAdvanced_;
        if (openAdvanced_) {
            ImGui::SetNextItemOpen(true);
            openAdvanced_ = false;
        }
        // Indented, so it reads as part of Profiles.
        const float indent = ImGui::GetStyle().IndentSpacing * 0.5f;
        ImGui::Indent(indent);
        // reSIDfp-grue's chip profiles have no editor yet (DESIGN §2.4, "The reSIDfp-grue
        // engine"): no section rather than an empty one.
        const bool hasAdvanced = !std::holds_alternative<GrueSettings>(profile.sound.values);
        bool advancedOpen = false;
        if (hasAdvanced) {
            advancedOpen = ImGui::CollapsingHeader("Advanced");
            itemTooltip("What the chip preset is made of. Changing a value here makes the preset "
                        "Custom.");
        }
        if (advancedOpen) {
            // Said plainly (user decision 2026-10-25): what these do isn't settled yet.
            ImGui::PushStyleColor(ImGuiCol_Text, themeColor(Color::Warning));
            ImGui::TextWrapped("Experimental: these values reach into the engines' models. They "
                               "may not work as expected or as described here, and the curves and "
                               "numbers shown for them may be off.");
            ImGui::PopStyleColor();
        }
        if (hasAdvanced && (advancedOpen || committing) && beginDetailsTable("advanced", labels)) {
            // Per profile: a field being typed in when the panel follows another profile is
            // dropped, not applied to that one.
            ImGui::PushID(profile.id.c_str());
            const auto slider = [&](const char* label, const char* id, float current, float min,
                                    float max, const char* format) {
                rowLabel(label, true);
                float value = current;
                released |= releasedSlider(id, value, min, max, format, dragging);
                return value;
            };
            if (residFp != nullptr) {
                ImGui::BeginDisabled(!controls.filterTuning);
                const float curve = slider("Curve", "##curve",
                                           static_cast<float>(chipValues(*residFp, model).filterCurve),
                                           0.0f, 1.0f, "%.2f");
                applySliderValue(*residFp, model, &ReSidFpChip::filterCurve, curve);
                if (is6581) {
                    itemTooltip("Where the 6581's filter cuts off for a given FC value: 0 dark "
                                "(a low cutoff), 1 bright. 0 to 1, default 0.5; SOASC's chips "
                                "fit at 0.06 (R4), 0.37 (R2) and 0.60 (R3). Only with the filter "
                                "on.\n" + typeHint(),
                                "libsidplayfp: ReSIDfpBuilder::filter6581Curve().");
                } else {
                    itemTooltip("Where the 8580's filter cuts off for a given FC value. Here 0 is "
                                "bright and 1 dark, the other way round from the 6581: at FC "
                                "1024, 13.9 kHz at 0, 7.2 kHz at 0.5, 0.64 kHz at 1. 0 to 1, "
                                "default 0.5; SOASC's 8580R5 fits at 0.55. Only with the filter "
                                "on.\n" + typeHint(),
                                "libsidplayfp: ReSIDfpBuilder::filter8580Curve() (its header "
                                "has the direction the other way round).");
                }
                ImGui::EndDisabled();
                rowLabel("Waveforms", true);
                changed |= waveformsCombo("##waveforms", *residFp, model);
            }
            if (resid != nullptr) {
                ImGui::BeginDisabled(!controls.filterTuning);
                const float range = static_cast<float>(is6581 ? maxResidBias6581 : maxResidBias8580);
                const float bias = slider("Bias", "##bias",
                                          static_cast<float>(chipValues(*resid, model).bias), -range,
                                          range, "%.0f mV");
                applySliderValue(*resid, model, &ReSidChip::bias, bias);
                if (is6581) {
                    itemTooltip("Moves the 6581's filter: positive raises the cutoff (brighter), "
                                "negative lowers it; below about -2000 mV it's closed at every "
                                "FC. -2500 to +2500 mV, default 0 (VICE's is "
                                "+500); SOASC's chips fit at -375 (R4), +250 (R2) and +700 (R3). "
                                "Only with the filter on.\n" + typeHint(),
                                "VICE: SidResidFilterBias, in mV. reSID: "
                                "SID::adjust_filter_bias(), in volts.");
                } else {
                    itemTooltip("Moves the 8580's filter: positive raises the cutoff (brighter). "
                                "At FC 1024 it runs from 2.9 kHz (-5000) through 10 kHz (0) to "
                                "15.4 kHz (+5000). -5000 to +5000 mV, default 0 (VICE's too); "
                                "SOASC's 8580R5 fits at -2200. Only with the filter on.\n" +
                                    typeHint(),
                                "VICE: SidResid8580FilterBias, in mV. reSID: "
                                "SID::adjust_filter_bias(), in volts.");
                }
                ImGui::EndDisabled();
            }
            if (lankila != nullptr) {
                // Typed, not dragged: the values span decades, and the ini's users know them as
                // numbers. Each applies when its field is left (Enter, Tab or a click
                // elsewhere), so a half-typed number never restarts the engine.
                if (is6581) {
                    for (const LankilaField<Lankila6581>& field : lankilaFields6581()) {
                        changed |= lankilaValueRow(field, *lankila, lankila->mos6581,
                                                   controls.filterTuning, lankilaEditingFrame_);
                    }
                } else {
                    for (const LankilaField<Lankila8580>& field : lankilaFields8580()) {
                        changed |= lankilaValueRow(field, *lankila, lankila->mos8580,
                                                   controls.filterTuning, lankilaEditingFrame_);
                    }
                }
                rowLabel("Cutoff");
                const std::string cutoffs = lankilaCutoffsText(*lankila, model);
                ImGui::BeginDisabled(!controls.filterTuning);
                textDim(cutoffs);
                ImGui::EndDisabled();
                if (is6581) {
                    itemTooltip("Where the filter cuts off at FC 0, 1024 and 2047 with these "
                                "values, for quiet signals: louder ones through the filter raise "
                                "it, as on a real 6581. At resonance 0 and attenuation 0.5 it's "
                                "the low-pass's -3 dB point, as measured on renders.\n"
                                "The community presets come out about 0.7 times the cutoff of "
                                "the chip they were fitted to at quiet levels (they were fitted "
                                "without the attenuation); loud voices bring the middle FC "
                                "values close to the chip's.",
                                "The loop's natural frequency: sqrt(attenuation) / (2 pi x 470 pF "
                                "x (base || (minimum FET + offset / steepness^FC))), FC through "
                                "the voice nonlinearity's DAC.");
                } else {
                    itemTooltip("Where the filter cuts off at FC 0, 1024 and 2047 with these "
                                "values.",
                                "The loop's natural frequency, k x FC + b Hz.");
                }
            }
            ImGui::PopID();
            ImGui::EndTable();
        }
        if (advancedOpen) {
            // The cutoff against FC as these values make it, next to the chip a preset was
            // fitted to (#248). Lankila's only: it has a closed formula.
            if (lankila != nullptr) {
                ImGui::BeginDisabled(!controls.filterTuning);
                drawLankilaCutoffGraph(profile, ImGui::GetFontSize() * 11.0f);
                ImGui::EndDisabled();
                itemTooltip("The filter's cutoff at every FC with these values: what the engine "
                            "plays for quiet signals, the curve the presets were fitted with "
                            "(6581), and the real chip the preset was fitted to when it was "
                            "measured. Hover for the values at an FC, or a legend entry for "
                            "what the curve is; the ? explains why they differ.");
            }
            if (ImGui::Button("Filter curves\xE2\x80\xA6")) {
                showFilterCurves_ = true;
                ImGui::SetWindowFocus(filterCurvesPanelName);
            }
            itemTooltip("Opens the Filter curves panel: this profile's cutoff next to every "
                        "measured real chip, and its filter's frequency response.");
            if (lankila != nullptr) {
                ImGui::SameLine();
                drawFilterCurvesHelp();
            }
        }

        // Each engine's values for experimenting, which no preset sets (DESIGN §2.4, §5), in
        // one section after Advanced so that most people never meet them (the user,
        // 2026-10-07). reSIDfp's: fitting SOASC's chips found them making no difference
        // worth a preset. [PROPOSED]
        if (controls.experimental && (residFp != nullptr || resid != nullptr)) {
            if (openSections) {
                ImGui::SetNextItemOpen(true);
            }
            const bool experimentalOpen = ImGui::CollapsingHeader("Experimental");
            itemTooltip("Values for experimenting, which no preset sets. Most people won't need "
                        "them.");
            if (experimentalOpen) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                textWrapped("For experimenting: most people won't need these.");
                if (residFp != nullptr) {
                    textWrapped("When the presets were fitted to SOASC's real chips, DAC leakage "
                                "moved the fit by 0.06 dB at most and the 6581 offset by "
                                "0.02-0.09 dB, the same on every chip. The DC blocker wasn't "
                                "tried.");
                }
                ImGui::PopStyleColor();
                if (beginDetailsTable("experimental", labels)) {
                    ImGui::PushID(profile.id.c_str());
                    if (residFp != nullptr) {
                        drawReSidFpExperimental(residFp->experimental, is6581, released, dragging);
                    }
                    if (resid != nullptr) {
                        changed |= drawReSidExperimental(*resid, controls, is6581, released, dragging);
                    }
                    ImGui::PopID();
                    ImGui::EndTable();
                }
            }
        }
        ImGui::Unindent(indent);
    }

    drawProfilePopups(set, profile, commands);

    if (changed || released) {
        normalize(profile);
        commands.profileDraft = profile;
        dragged_.reset();
    } else if (dragging) {
        dragged_ = profile;
    } else {
        dragged_.reset();
    }
    ImGui::End();
}

void MainWindow::dualSidRows(const char* id, const ProfileSet& set, std::string_view chosen,
                             std::string_view leftId, std::string_view leftName,
                             std::string_view autoName, Commands& commands)
{
    // Which side is which, since the two chips often sound alike (the user, 2026-12-15).
    rowLabel("Left chip", true);
    if (leftName.empty()) {
        textDim("The tune's profile");
    } else {
        ImGui::TextUnformatted(leftName.data(), leftName.data() + leftName.size());
    }
    itemTooltip("Plays on the left: the profile the tune gets (Defaults' 6581 tunes or 8580 "
                "tunes, or the tune's own), or while comparing, the profile compared with. The "
                "tune reads the SID's registers from this chip.");

    rowLabel("Right chip", true);
    const float autoWidth =
        ImGui::CalcTextSize("Automatic").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    const bool automatic = chosen.empty() || set.playable(chosen) == nullptr;
    ImGui::SetNextItemWidth(std::max(
        ImGui::GetContentRegionAvail().x -
            (automatic ? 0.0f : autoWidth + ImGui::GetStyle().ItemSpacing.x),
        80.0f));
    const std::string preview = automatic ? "Automatic: " + std::string(autoName) : std::string();
    if (const auto picked = profilePicker(id, set, automatic ? std::string_view() : chosen,
                                          leftId, preview)) {
        commands.dualSidProfile = *picked;
    }
    itemTooltip("Plays on the right: any profile, of either model or engine. Automatic: the "
                "default profile of the other model than the left chip's. Dual SID is switched "
                "on and off in the Output panel.");
    if (!automatic) {
        ImGui::SameLine();
        if (ImGui::Button("Automatic")) {
            commands.dualSidProfile = std::string();
        }
        itemTooltip("Back to the other model's default profile.");
    }
}

void MainWindow::drawProfileDefaults(const ProfileSet& set, const ProfilesView& view,
                                     Commands& commands)
{
    const bool open = ImGui::CollapsingHeader("Defaults", ImGuiTreeNodeFlags_DefaultOpen);
    itemTooltip("Which profile each tune plays with, picked by what its header says, and the "
                "clock.");
    if (!open) {
        ImGui::Spacing();
        return;
    }
    const auto labels = {"6581 tunes", "8580 tunes", "Left chip",    "Right chip",
                         "Unknown chip", "Clock",    "Unknown clock"};
    if (beginDetailsTable("defaults", labels)) {
        // A tune's header picks the profile: its chip's default, or for a header that says
        // neither (or either), the default of the chip picked under "Unknown chip". The
        // row's model is listed first; the other's profiles may be picked too.
        for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            const bool is6581 = model == ChipModel::Mos6581;
            rowLabel(is6581 ? "6581 tunes" : "8580 tunes", true);
            const Profile& current = set.defaultFor(model);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (const auto picked = profilePicker(is6581 ? "##default6581" : "##default8580",
                                                  set, current.id, view.playing.id)) {
                if (*picked != current.id) {
                    commands.defaultProfile = DefaultProfile{model, *picked};
                }
            }
            itemTooltip(is6581 ? "The profile for every tune whose header says it was written for "
                                 "the 6581, the original C64's SID. Any profile will do, an "
                                 "8580 one too: the profile decides the chip that plays."
                               : "The profile for every tune whose header says it was written for "
                                 "the 8580, the C64C's SID. Any profile will do, a 6581 one "
                                 "too: the profile decides the chip that plays.",
                        "The PSID/RSID header's model flags for SID 1.");
        }
        // Only while the Output panel's Dual SID is on, next to the profiles a tune gets
        // (the user, 2026-12-15): which profile plays on each side.
        if (view.dualSid) {
            const bool comparing = !view.playing.comparingId.empty();
            dualSidRows("##engineDualSidProfile", set, view.dualSidProfile,
                        comparing ? view.playing.comparingId : view.playing.id,
                        comparing ? view.playing.comparingName : view.playing.name,
                        view.dualSidAutoName, commands);
        }

        rowLabel("Unknown chip", true);
        static constexpr const char* chips[] = {"6581", "8580"};
        int chip = set.defaults().unknown == ChipModel::Mos8580 ? 1 : 0;
        if (widgets::segmented("unknownChip", chip, chips)) {
            commands.unknownChipDefault = chip == 0 ? ChipModel::Mos6581 : ChipModel::Mos8580;
        }
        itemTooltip("For tunes whose header doesn't say which chip, or says either will do: "
                    "they get the 6581 tunes' or the 8580 tunes' profile, as picked here. "
                    "Default 6581.",
                    "The PSID/RSID header's model for SID 1: unknown, or 6581 and 8580.");

        // [PROPOSED placement] The clock is the tune's (a profile's before #241); a forced
        // one applies to every tune until per-tune choices come (#158).
        rowLabel("Clock", true);
        static constexpr const char* clocks[] = {"Auto", "PAL", "NTSC"};
        int forced = static_cast<int>(view.forcedClock);
        if (widgets::segmented("clock", forced, clocks)) {
            commands.forcedClock = static_cast<ClockMode>(forced);
        }
        itemTooltip("The C64's speed: PAL machines (Europe) and NTSC ones (America) run at "
                    "clocks about 4 % apart, so on the wrong one a tune plays off pitch and "
                    "often too fast or slow. Auto (default) follows each tune's header; PAL or "
                    "NTSC is forced on every tune. Per-tune choices come later.",
                    "libsidplayfp: SidConfig::forceC64Model with defaultC64Model.");

        rowLabel("Unknown clock", true);
        ImGui::BeginDisabled(view.forcedClock != ClockMode::Auto);
        static constexpr const char* unknownClocks[] = {"PAL", "NTSC"};
        int clock = set.defaults().clock == ClockMode::Ntsc ? 1 : 0;
        if (widgets::segmented("unknownClock", clock, unknownClocks)) {
            commands.preferredClock = clock == 0 ? ClockMode::Pal : ClockMode::Ntsc;
        }
        ImGui::EndDisabled();
        itemTooltip("The clock for tunes whose header doesn't say PAL or NTSC, or says "
                    "either, while Clock is Auto. Default PAL.",
                    "flipSID's own: libsidplayfp plays an unknown clock as PAL by itself, so "
                    "NTSC is forced (SidConfig::forceC64Model).");

        ImGui::EndTable();
    }

    // [PROPOSED] Brings back the ready-made profiles that were deleted; a name clash asks.
    const RestorePlan plan = planRestore(set);
    ImGui::BeginDisabled(plan.empty());
    if (ImGui::Button("Restore default profiles")) {
        if (plan.clashes.empty()) {
            commands.restoreProfiles = false;
        } else {
            askRestore_ = true;
        }
    }
    ImGui::EndDisabled();
    if (plan.empty()) {
        itemTooltip("Every ready-made profile is there: the engines' Defaults, the SOASC chips "
                    "and the Lankila presets.");
    } else {
        char text[300];
        std::snprintf(text, sizeof(text),
                      "Brings back the %zu ready-made profile%s that %s missing (the engines' "
                      "Defaults, the SOASC chips and the Lankila presets). Your own profiles "
                      "stay, unless one has a ready-made profile's name: then it asks whether "
                      "to replace yours or keep them.",
                      plan.missing.size(), plan.missing.size() == 1 ? "" : "s",
                      plan.missing.size() == 1 ? "is" : "are");
        itemTooltip(text);
    }
    ImGui::Spacing();
}

void MainWindow::drawProfilePopups(const ProfileSet& set, const Profile& profile,
                                   Commands& commands)
{
    // The popups stay open across frames, while the panel may move to another profile
    // (a playlist's next tune): they act on the profile they were opened for.
    if (askSaveAs_) {
        saveAsSourceId_ = profile.id;
        std::snprintf(saveAsName_.data(), saveAsName_.size(), "%s copy", profile.name.c_str());
        saveAsTakeDefaults_ = !defaultFor(set, profile.id).empty();
        ImGui::OpenPopup("##saveProfileAs");
        askSaveAs_ = false;
    }
    if (ImGui::BeginPopup("##saveProfileAs")) {
        if (const Profile* source = set.playable(saveAsSourceId_)) {
            const std::string defaults = defaultFor(set, source->id);
            textDim("A new profile from \"" + source->name + "\"" +
                    (set.modified(source->id) ? " with its changes" : ""));
            if (ImGui::IsWindowAppearing()) {
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
            const bool entered =
                ImGui::InputText("##name", saveAsName_.data(), saveAsName_.size(),
                                 ImGuiInputTextFlags_EnterReturnsTrue |
                                     ImGuiInputTextFlags_AutoSelectAll);
            itemTooltip("The new profile's name. Enter saves it.");
            ImGui::SameLine();
            const bool save = ImGui::Button("Save");
            itemTooltip("Saves the new profile and shows it here. The one it was made from "
                        "stays as it was saved.");
            if (!defaults.empty()) {
                // Saving what plays mustn't change what's heard: the new one takes its
                // place [PROPOSED].
                ImGui::Checkbox(("Use it for " + defaults).c_str(), &saveAsTakeDefaults_);
                widgets::setItemTooltip("\"%s\" is the default for %s. Without this it plays as "
                                      "it was saved again.",
                                      source->name.c_str(), defaults.c_str());
            }
            if ((save || entered) && saveAsName_[0] != '\0') {
                commands.saveProfileAs =
                    Commands::SaveAs{source->id, saveAsName_.data(), saveAsTakeDefaults_};
                ImGui::CloseCurrentPopup();
            }
        } else {
            ImGui::CloseCurrentPopup(); // deleted meanwhile
        }
        ImGui::EndPopup();
    }

    if (askDelete_) {
        deleteProfileId_ = profile.id;
        ImGui::OpenPopup("##deleteProfile");
        askDelete_ = false;
    }
    if (ImGui::BeginPopup("##deleteProfile")) {
        if (const Profile* target = set.playable(deleteProfileId_)) {
            const std::string defaults = defaultFor(set, target->id);
            ImGui::Text("Delete \"%s\"%s?", target->name.c_str(),
                        set.modified(target->id) ? " and its unsaved changes" : "");
            if (!defaults.empty()) {
                const Profile* saved = set.find(target->id);
                const ChipModel model = saved != nullptr ? saved->model : target->model;
                const auto next = std::ranges::find_if(set.profiles(), [&](const Profile& p) {
                    return p.model == model && p.id != target->id;
                });
                if (next != set.profiles().end()) {
                    textDim("It's the default for " + defaults + "; they'll get \"" +
                            next->name + "\".");
                }
            }
            const bool last = set.lastOfModel(target->id);
            ImGui::BeginDisabled(last);
            if (ImGui::Button("Delete")) {
                commands.removeProfile = target->id;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            itemTooltip(last ? "The last profile of its chip can't go: tunes need one."
                             : "Deletes the profile for good.");
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                ImGui::CloseCurrentPopup();
            }
            itemTooltip("Keeps the profile (Escape too).");
        } else {
            ImGui::CloseCurrentPopup(); // deleted meanwhile
        }
        ImGui::EndPopup();
    }

    if (askRestore_) {
        ImGui::OpenPopup("##restoreProfiles");
        askRestore_ = false;
    }
    if (ImGui::BeginPopup("##restoreProfiles")) {
        // Planned again every frame: the set may change while it's open.
        const RestorePlan plan = planRestore(set);
        if (plan.empty()) {
            textDim("Every ready-made profile is there.");
        } else {
            ImGui::Text("%zu ready-made profile%s to add.", plan.missing.size(),
                        plan.missing.size() == 1 ? "" : "s");
        }
        if (!plan.clashes.empty()) {
            ImGui::TextUnformatted("These have the names of profiles you have:");
            for (const RestorePlan::Clash& clash : plan.clashes) {
                if (const Profile* existing = set.find(clash.existingId)) {
                    ImGui::BulletText("%s", existing->name.c_str());
                }
            }
        }
        ImGui::BeginDisabled(plan.empty());
        if (!plan.clashes.empty()) {
            if (ImGui::Button("Replace")) {
                commands.restoreProfiles = true;
                ImGui::CloseCurrentPopup();
            }
            itemTooltip("Your profiles with those names go; the defaults that named them name "
                        "the ready-made ones.");
            ImGui::SameLine();
            if (ImGui::Button("Keep mine")) {
                commands.restoreProfiles = false;
                ImGui::CloseCurrentPopup();
            }
            itemTooltip("Adds only the ready-made profiles whose names are free.");
        } else {
            if (ImGui::Button("Add")) {
                commands.restoreProfiles = false;
                ImGui::CloseCurrentPopup();
            }
            itemTooltip("Adds the missing ready-made profiles. Nothing else changes.");
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        itemTooltip("Adds nothing (Escape too).");
        ImGui::EndPopup();
    }
}

void MainWindow::drawOutput(const PlayerSnapshot& player, const OutputView& output,
                            Commands& commands)
{
    if (focusOutput_) {
        ImGui::SetNextWindowFocus();
        focusOutput_ = false;
    }
    if (!ImGui::Begin(outputPanelName, &showOutput_)) {
        deviceListOpen_ = false;
        ImGui::End();
        return;
    }

    if (beginDetailsTable("output")) {
        rowLabel("Device", true);
        std::string current = "System default";
        if (output.selectedDevice.empty()) {
            if (output.silentByChoice) {
                current += " (not used)";
            } else if (output.silent) {
                current += " (not available)";
            } else if (output.open && !output.deviceName.empty()) {
                current += " (" + std::string(output.deviceName) + ")";
            }
        } else {
            current = output.deviceName.empty() || output.silent
                          ? std::string("Unavailable device")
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
            widgets::setItemTooltip("Follows the system's choice, also when it changes");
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
        itemTooltip("The audio device flipSID plays through.");

        rowLabel("Volume", true);
        const float muteWidth = ImGui::CalcTextSize("Unmute").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        const float barWidth = std::max(ImGui::GetFontSize() * 4.0f,
                                        ImGui::GetContentRegionAvail().x - muteWidth -
                                            ImGui::GetStyle().ItemSpacing.x);
        // The same bar as the top bar's; setting it while muted unmutes (#452).
        if (const auto percent = widgets::volumeBar("##volume", percentFromGain(player.volume),
                                                    player.muted, barWidth)) {
            commands.volume = gainFromPercent(*percent);
            if (player.muted) {
                commands.muted = false;
            }
        }
        ImGui::SameLine();
        {
            const widgets::ScopedButtonColors muteColors(Color::MuteBg, Color::MuteBgHovered,
                                                         Color::MuteBgActive, Color::MuteFg);
            if (player.muted) {
                ImGui::PushStyleColor(ImGuiCol_Button, themeColor(Color::MuteBgActive));
            }
            if (ImGui::Button(player.muted ? "Unmute" : "Mute", ImVec2(muteWidth, 0.0f))) {
                commands.muted = !player.muted;
            }
            if (player.muted) {
                ImGui::PopStyleColor();
            }
        }
        itemTooltip(player.muted ? "Sound on again, at the volume it had."
                                 : "Silence flipSID's audio; the tune plays on.");

        rowLabel("Stereo", true);
        bool stereo = output.stereo;
        if (ImGui::Checkbox("Mix multi-SID tunes in stereo", &stereo)) {
            commands.stereo = stereo;
        }
        itemTooltip("Plays tunes with two or three SIDs in stereo: SID 1 leans left and the last "
                    "SID right (each at half level on the other side); with three, SID 2 plays "
                    "in the middle. Off, every chip plays in the middle. One-SID tunes and mono outputs "
                    "stay mono. Default on.",
                    "libsidplayfp's stereo mixing matrix (SimpleMixer), mixed by flipSID in "
                    "float.");

        rowLabel("Dual SID", true);
        bool dualSid = output.dualSid;
        if (ImGui::Checkbox("A second chip at $D400", &dualSid)) {
            commands.dualSid = dualSid;
        }
        itemTooltip("Plays one-SID tunes on two chips at the same time, both at $D400 with the "
                    "same writes, like a SIDFX in its mirrored mode: the playing profile's chip "
                    "on the left, the second chip's profile on the right. Any profile will do, "
                    "of either model or engine: two 6581s side by side, or a 6581 and an 8580. "
                    "The tune reads from the left chip. Tunes with two or three SIDs play as "
                    "they would without it. Twice the emulation work. Default off.",
                    "A mirror chip around two engine builders (mirror_chip.h), mixed by "
                    "flipSID in float.");
        if (output.dualSid && output.profiles != nullptr) {
            dualSidRows("##dualSidProfile", *output.profiles, output.dualSidProfile,
                        output.playingProfileId, output.playingProfileName,
                        output.dualSidAutoName, commands);
        }
        if (output.dualSid) {
            rowLabel("Separation", true);
            float percent = output.dualSidSeparation * 100.0f;
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
            if (ImGui::SliderFloat("##dualSidSeparation", &percent, 0.0f, 100.0f, "%.0f%%",
                                   ImGuiSliderFlags_AlwaysClamp)) {
                commands.dualSidSeparation = percent / 100.0f;
            }
            itemTooltip("How far apart the two chips are: 100% puts the left chip hard left and "
                        "the right chip hard right, 0% plays both in the middle. Heard at once. "
                        "Default 100%.");
        }

        rowLabel("Fade out", true);
        bool fadeOut = output.fadeOut;
        if (ImGui::Checkbox("At the end and on a change", &fadeOut)) {
            commands.fadeOut = fadeOut;
        }
        {
            char tip[512];
            std::snprintf(tip, sizeof(tip),
                          "Fades flipSID's own audio out over a tune's last %.1f s (at most a quarter "
                          "of it), and over %.1f s before another tune, subtune or Stop you ask for "
                          "while one plays; the change comes after. Before the volume, which stays "
                          "as it is. The mixers in Output devices fade along, unless under manual "
                          "control. The times are in Settings > Playback. Default on.",
                          output.fadeOutMs / 1000.0, output.changeFadeMs / 1000.0);
            itemTooltip(tip);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Times...")) {
            commands.openFadeSettings = true;
        }
        itemTooltip("How long the fades are: Settings > Playback.");
        if (output.fadeOut && !output.fadeHeard) {
            // SID hardware can't fade, so the player doesn't wait for one (#482).
            textDim("Nothing to fade with: turn on local output or a mixer.");
        }

        rowLabel("Local output", true);
        bool local = output.localOutput;
        if (ImGui::Checkbox("Play through this computer", &local)) {
            commands.localOutput = local;
        }
        itemTooltip("Off, flipSID's own audio is silent while the emulation keeps running for "
                    "the time, the song ends and the visuals: for listening to an Ultimate "
                    "device or a HardSID only. Mute and the volume stay as they are, and "
                    "neither reaches those devices. With a HardSID ticked, no sound card is used "
                    "at all then, so one that drops out can't slow the HardSID down.");
        ImGui::EndTable();
    }

    ImGui::Spacing();
    // A sound card that a HardSID on its USB controller took the bandwidth of (Windows
    // refuses its open then): named after the open's error, with the way out.
    const auto bandwidthRival = [&] {
        if (output.bandwidthRival.empty()) {
            return;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, themeColor(Color::Warning));
        textWrapped(std::string("The HardSID on the same USB controller as ") + std::string(output.bandwidthRival)
                    + " has the bandwidth it needs. Switching the HardSID off frees it.");
        ImGui::PopStyleColor();
        if (ImGui::SmallButton("Fix\xE2\x80\xA6###bandwidthHelp")) {
            commands.openHardsidHelp = HardSidHelpTopic::Dropouts;
        }
        itemTooltip("Click for how the HardSID and another USB device can both get the USB "
                    "bandwidth they need.");
    };
    if (output.silentByChoice) {
        // On purpose (#421): nothing to mend.
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        textWrapped("Local output is off, so no sound card is used while the SID hardware plays.");
        ImGui::PopStyleColor();
    } else if (output.silent) {
        // Not an error: the tune plays, on the hardware. But the user should know why the
        // computer says nothing, and how to get its sound back.
        ImGui::PushStyleColor(ImGuiCol_Text, themeColor(Color::Warning));
        textWrapped("No audio device: this computer is silent, and the tune plays on the SID "
                    "hardware only.");
        ImGui::PopStyleColor();
        if (!output.error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            textWrapped(output.error);
            ImGui::PopStyleColor();
        }
        bandwidthRival();
        if (ImGui::Button("Try again")) {
            commands.reopenOutput = true;
        }
        itemTooltip("Opens the audio device again. flipSID does that by itself when the "
                    "system's list of audio devices changes.");
    } else if (output.open) {
        char line[160];
        std::snprintf(line, sizeof(line), "%.*s, %u Hz, %u channel%s",
                      static_cast<int>(output.backend.size()), output.backend.data(),
                      output.sampleRate, output.channels, output.channels == 1 ? "" : "s");
        textDim(line);
        if (output.deviceChannels > output.channels) {
            itemTooltip("The device has " + std::to_string(output.deviceChannels) +
                        " outputs: flipSID plays on the first " + std::to_string(output.channels) +
                        ", and the rest are silent.");
        }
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
        bandwidthRival();
        if (ImGui::Button("Try again")) {
            commands.reopenOutput = true;
        }
    }
    drawOutputDevices(output, commands);
    ImGui::End();
}

namespace {

std::vector<UltimateDeviceSettings> devicesOf(const OutputView& output)
{
    std::vector<UltimateDeviceSettings> devices;
    devices.reserve(output.ultimateDevices.size());
    for (const OutputView::UltimateDevice& device : output.ultimateDevices) {
        devices.push_back(*device.settings);
    }
    return devices;
}

std::vector<UsbSidDeviceSettings> usbSidDevicesOf(const OutputView& output)
{
    std::vector<UsbSidDeviceSettings> devices;
    devices.reserve(output.usbSidDevices.size());
    for (const OutputView::UsbSidDevice& device : output.usbSidDevices) {
        devices.push_back(*device.settings);
    }
    return devices;
}

const char* nameOf(const UltimateDeviceSettings& device)
{
    return device.name.empty() ? device.host.c_str() : device.name.c_str();
}

const char* nameOf(const UsbSidDeviceSettings& device)
{
    return device.name.empty() ? usbSidKindLabel(device.kind).data() : device.name.c_str();
}

std::vector<MixerSettings> mixersOf(const OutputView& output)
{
    return {output.mixers.begin(), output.mixers.end()};
}

// The mixers flipSID speaks to (#432), as settings name them: label, default port.
struct MixerKindInfo {
    const char* name;
    const char* label;
    std::uint16_t port;
};
constexpr std::array<MixerKindInfo, 1> mixerKinds{{
    {"xair", "Behringer X Air (OSC)", 10024},
}};

const MixerKindInfo& mixerKindOf(std::string_view name)
{
    for (const MixerKindInfo& kind : mixerKinds) {
        if (name == kind.name) {
            return kind;
        }
    }
    return mixerKinds[0];
}

const char* nameOf(const MixerSettings& mixer)
{
    return mixer.name.empty() ? mixerKindOf(mixer.kind).label : mixer.name.c_str();
}

// dB marks under a mixer row's fader (user request 2026-10-30), at the X Air's law: where
// the levels are without dragging it. 0 dB is marked stronger and the part above it is
// tinted, since few setups want a channel there.
// Where ImGui's slider puts the grab's centre for a dB value (SliderBehaviorT's bounds).
float faderX(ImVec2 min, ImVec2 max, float db)
{
    const float padding = 2.0f;
    const float grab = std::min(ImGui::GetStyle().GrabMinSize, max.x - min.x - padding * 2.0f);
    const float left = min.x + padding + grab * 0.5f;
    const float usable = max.x - min.x - padding * 2.0f - grab;
    return std::round(left + usable * mixer::xairDbToFader(db));
}

void drawFaderScale(ImVec2 min, ImVec2 max)
{
    const auto xOf = [&](float db) { return faderX(min, max, db); };

    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImVec4 hot = widgets::errorColor();
    const ImU32 strong = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 warn = ImGui::GetColorU32(hot);
    hot.w *= 0.22f;
    draw->AddRectFilled({xOf(0.0f), min.y + 1.0f}, {max.x - 1.0f, max.y - 1.0f}, ImGui::GetColorU32(hot));

    struct Mark {
        float db;
        const char* label;
    };
    constexpr std::array<Mark, 8> marks{{{mixer::minusInfinityDb, "-inf"},
                                         {-30.0f, "-30"},
                                         {-20.0f, "-20"},
                                         {-10.0f, "-10"},
                                         {-5.0f, "-5"},
                                         {0.0f, "0"},
                                         {5.0f, "+5"},
                                         {10.0f, "+10"}}};
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize() * 0.75f;
    const float tick = (max.y - min.y) * 0.25f;
    for (const Mark& mark : marks) {
        const float x = xOf(mark.db);
        const ImU32 color = mark.db > 0.0f ? warn : mark.db == 0.0f ? strong : dim;
        if (mark.db == 0.0f) {
            draw->AddLine({x, min.y}, {x, max.y}, color, 1.5f);
        } else {
            draw->AddLine({x, max.y - tick}, {x, max.y}, color);
        }
        const ImVec2 text = font->CalcTextSizeA(size, FLT_MAX, 0.0f, mark.label);
        const float textX = std::clamp(x - text.x * 0.5f, min.x, max.x - text.x);
        draw->AddText(font, size, {textX, max.y + 1.0f}, color, mark.label);
    }
}

// The channel's meters (#443) along the top of the fader, on the same scale, so the marks
// read as dBFS for them: the input dimmed, after the fader full. Green, then the warning
// colour from -6 dBFS, the error colour from -1 (the mixer's clip is 0).
void drawFaderMeter(ImVec2 min, ImVec2 max, std::optional<float> inDb, std::optional<float> outDb)
{
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float top = min.y + 1.0f;
    const float bottom = top + std::max(3.0f, std::round((max.y - min.y) * 0.2f));
    const float start = min.x + 2.0f;
    const auto bar = [&](float db, float alpha) {
        if (std::isinf(db)) {
            return;
        }
        const float end = faderX(min, max, db);
        const std::array<std::pair<float, Color>, 3> zones{
            {{-6.0f, Color::MarkerGreen}, {-1.0f, Color::Warning}, {mixer::xairFaderToDb(1.0f), Color::Error}}};
        float from = start;
        for (const auto& [upTo, color] : zones) {
            const float to = std::min(end, faderX(min, max, upTo));
            if (to > from) {
                ImVec4 c = themeColor(color);
                c.w *= alpha;
                draw->AddRectFilled({from, top}, {to, bottom}, ImGui::GetColorU32(c));
            }
            from = std::max(from, to);
        }
    };
    if (inDb) {
        bar(*inDb, 0.35f);
    }
    if (outDb) {
        bar(*outDb, 1.0f);
    }
}

// The height drawFaderScale()'s labels take under the fader.
float faderScaleHeight()
{
    return ImGui::GetFontSize() * 0.75f + 1.0f;
}

// The device list's rows in order: the Ultimates, the USB SID devices, then the mixers.
const std::string& deviceIdAt(const OutputView& output, std::size_t row)
{
    const std::size_t ultimates = output.ultimateDevices.size();
    const std::size_t usbSids = output.usbSidDevices.size();
    if (row < ultimates) {
        return output.ultimateDevices[row].settings->id;
    }
    if (row < ultimates + usbSids) {
        return output.usbSidDevices[row - ultimates].settings->id;
    }
    return output.mixers[row - ultimates - usbSids].id;
}

void textIn(const ImVec4& color, std::string_view text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    textWrapped(text);
    ImGui::PopStyleColor();
}

void stateLabel(std::string_view state, bool problem)
{
    if (state.empty()) {
        return;
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, problem ? widgets::errorColor()
                                                 : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(state.data(), state.data() + state.size());
    ImGui::PopStyleColor();
}

template <std::size_t N>
void copyText(std::array<char, N>& buffer, std::string_view text)
{
    const std::size_t size = std::min(text.size(), N - 1);
    std::copy_n(text.data(), size, buffer.data());
    buffer[size] = '\0';
}

std::string trimmed(const char* text)
{
    std::string_view view(text);
    while (!view.empty() && (view.front() == ' ' || view.front() == '\t')) {
        view.remove_prefix(1);
    }
    while (!view.empty() && (view.back() == ' ' || view.back() == '\t')) {
        view.remove_suffix(1);
    }
    return std::string(view);
}

} // namespace

void MainWindow::addUsbSidDevice(UsbSidKind kind, std::string port)
{
    usbSidEdit_ = UsbSidDeviceSettings{};
    usbSidEdit_->kind = kind;
    usbSidEdit_->port = std::move(port);
    usbSidEditIsNew_ = true;
    usbSidEditOpen_ = true;
}

void MainWindow::editUsbSidDevice(const UsbSidDeviceSettings& device)
{
    usbSidEdit_ = device;
    usbSidEditIsNew_ = false;
    usbSidEditOpen_ = true;
}

void MainWindow::drawOutputDevices(const OutputView& output, Commands& commands)
{
    ImGui::Spacing();
    ImGui::SeparatorText("Output devices");
    const std::size_t ultimates = output.ultimateDevices.size();
    const std::size_t usbSids = output.usbSidDevices.size();
    const std::size_t mixers = output.mixers.size();
    const std::size_t count = ultimates + usbSids + mixers;
    if (count == 0) {
        textWrapped("Plays the tunes on real hardware as well as here: on a C64 with a 1541 "
                    "Ultimate-II+ or on an Ultimate 64 over the network, or on the SID chips "
                    "of a HardSID 4U, UPlay or Uno over USB. A mixer's channel can fade "
                    "with the tunes too.");
    }

    // A row just added is the selected one, as soon as the list has it.
    if (deviceAdded_) {
        const std::size_t now = deviceAdded_->mixer ? mixers : deviceAdded_->usbSid ? usbSids : ultimates;
        if (now > deviceAdded_->count) {
            deviceSelected_ = deviceIdAt(output, deviceAdded_->mixer    ? count - 1
                                                 : deviceAdded_->usbSid ? ultimates + usbSids - 1
                                                                        : ultimates - 1);
            deviceScroll_ = true;
            deviceAdded_.reset();
        } else if (now < deviceAdded_->count) {
            deviceAdded_.reset();
        }
    }
    std::optional<std::size_t> selected;
    for (std::size_t row = 0; row < count; ++row) {
        if (!deviceSelected_.empty() && deviceIdAt(output, row) == deviceSelected_) {
            selected = row;
        }
    }
    if (!selected) {
        deviceSelected_.clear(); // its row is gone
    }

    // A child, so that the list has a keyboard focus of its own: its keys are the list's
    // while a click or Tab has put the focus in it, and the panel's other controls keep
    // theirs. Flattened: Tab walks through it like the rest of the panel.
    if (count != 0) {
        if (ImGui::BeginChild("##outputDevices", ImVec2(0.0f, 0.0f),
                              ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened)) {
            // The list's keys (memory rule: arrows, Page Up and Down, Home and End). One row
            // is selected, so Shift has no range to extend; the rows stay in the order
            // they were added, so Alt has nothing to move.
            // Flattened, the child shares the panel's focus scope, so the focus is asked
            // for as well: a click on a row or Tab onto one of its controls gives it.
            const bool focused = ImGui::IsWindowFocused();
            constexpr ImGuiInputFlags repeat = ImGuiInputFlags_Repeat;
            const std::pair<ImGuiKey, ListMove> keys[] = {
                {ImGuiKey_UpArrow, ListMove::Up},       {ImGuiKey_DownArrow, ListMove::Down},
                {ImGuiKey_PageUp, ListMove::PageUp},    {ImGuiKey_PageDown, ListMove::PageDown},
                {ImGuiKey_Home, ListMove::Home},        {ImGuiKey_End, ListMove::End},
            };
            for (const auto& [key, move] : keys) {
                if (focused && ImGui::Shortcut(key, repeat)) {
                    selected = moveListSelection(count, selected, move, devicePageRows_);
                    deviceSelected_ = deviceIdAt(output, *selected);
                    deviceScroll_ = true;
                }
            }
            // Enter edits and Delete removes (after asking) the selected row, unless Tab
            // has put the keyboard on one of the buttons: then the key is that button's.
            if (focused && selected && !ImGui::GetCurrentContext()->NavCursorVisible) {
                if (ImGui::Shortcut(ImGuiKey_Enter) || ImGui::Shortcut(ImGuiKey_KeypadEnter)) {
                    deviceEditAsked_ = true;
                }
                if (ImGui::Shortcut(ImGuiKey_Delete) || ImGui::Shortcut(ImGuiKey_Backspace)) {
                    deviceRemoveAsked_ = true;
                }
            }
            // A HardSID row's "Play on" (#334): 0 for Auto, 1 to 4 for that socket. The
            // player's own keys (Space, the arrows) leave ImGui's navigation no way onto
            // the row's buttons, so the list has keys for them, as for Edit and Remove.
            if (focused && selected) {
                constexpr std::pair<ImGuiKey, ImGuiKey> digits[] = {
                    {ImGuiKey_0, ImGuiKey_Keypad0}, {ImGuiKey_1, ImGuiKey_Keypad1},
                    {ImGuiKey_2, ImGuiKey_Keypad2}, {ImGuiKey_3, ImGuiKey_Keypad3},
                    {ImGuiKey_4, ImGuiKey_Keypad4},
                };
                for (std::uint8_t playOn = 0; playOn < std::size(digits); ++playOn) {
                    if (ImGui::Shortcut(digits[playOn].first) || ImGui::Shortcut(digits[playOn].second)) {
                        devicePlayOnAsked_ = playOn;
                    }
                }
            }

            const ImGuiWindow* list = ImGui::GetCurrentWindow();
            const ImGuiStyle& style = ImGui::GetStyle();
            float rowHeight = 0.0f;
            for (std::size_t row = 0; row < count; ++row) {
                const std::string& id = deviceIdAt(output, row);
                const bool isSelected = selected && *selected == row;
                // The row's own widgets are drawn first; its highlight goes behind them.
                ImDrawList* draw = ImGui::GetWindowDrawList();
                draw->ChannelsSplit(2);
                draw->ChannelsSetCurrent(1);
                ImGui::PushID(id.c_str());
                ImGui::BeginGroup();
                if (row < ultimates) {
                    drawUltimateRow(output, row, commands);
                } else if (row < ultimates + usbSids) {
                    drawUsbSidRow(output, row - ultimates, commands);
                } else {
                    drawMixerRow(output, row - ultimates - usbSids, commands);
                }
                ImGui::EndGroup();
                ImGui::PopID();
                const ImVec2 min = ImGui::GetItemRectMin();
                const ImVec2 max = ImGui::GetItemRectMax();
                const float pad = std::floor(style.ItemSpacing.y * 0.5f);
                const ImVec2 rowMin(list->WorkRect.Min.x, min.y - pad);
                const ImVec2 rowMax(list->WorkRect.Max.x, max.y + pad);
                rowHeight = std::max(rowHeight, rowMax.y - rowMin.y);
                // A click anywhere on the row, its buttons included, selects it. (A button
                // that takes the click is the active item by now, which a plain hover
                // test gives way to.)
                if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                    ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                    ImGui::IsMouseHoveringRect(rowMin, rowMax)) {
                    deviceSelected_ = id;
                }
                if (isSelected) {
                    draw->ChannelsSetCurrent(0);
                    draw->AddRectFilled(rowMin, rowMax,
                                        ImGui::GetColorU32(ImGuiCol_Header, focused ? 1.0f : 0.5f),
                                        style.FrameRounding);
                    if (deviceScroll_) {
                        ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
                        deviceScroll_ = false;
                    }
                }
                draw->ChannelsMerge();
            }
            // A page is what the panel shows, less one row so that a row stays in sight.
            if (rowHeight > 0.0f && list->ParentWindow != nullptr) {
                const float shown = list->ParentWindow->InnerRect.GetHeight();
                devicePageRows_ = static_cast<std::size_t>(
                    std::max(1.0f, std::floor(shown / rowHeight) - 1.0f));
            }
        }
        ImGui::EndChild();
    }
    deviceEditAsked_ = false;
    deviceRemoveAsked_ = false;
    devicePlayOnAsked_.reset();
    deviceScroll_ = false;

    if (ImGui::Button("Add device...")) {
        ImGui::OpenPopup("##addDevice");
        commands.listUsbSidUnits = true;
    }
    itemTooltip("Add an output device: a 1541 Ultimate-II(+/+L) or an Ultimate 64 by its "
                "network address, a HardSID 4U, UPlay or Uno on USB, or a mixer whose channel "
                "fades with the tunes.");
    if (ImGui::BeginPopup("##addDevice")) {
        if (ImGui::MenuItem("Ultimate (network)...")) {
            ultimateEdit_ = UltimateDeviceSettings{};
            ultimateEditIsNew_ = true;
            ultimateEditOpen_ = true;
        }
        itemTooltip("A 1541 Ultimate-II(+/+L) or an Ultimate 64: it plays the tune itself, on "
                    "the C64.");
        // The units plugged in that have no entry yet (#315, part 2): one entry per unit.
        if (!output.pluggedUnits.empty() || output.listingUnits) {
            ImGui::Separator();
            ImGui::TextDisabled("Plugged in");
            if (output.listingUnits && output.pluggedUnits.empty()) {
                ImGui::TextDisabled("Looking...");
            }
            for (const OutputView::PluggedUnit& unit : output.pluggedUnits) {
                const std::string label = unit.description + "...";
                if (ImGui::MenuItem(label.c_str())) {
                    addUsbSidDevice(unit.kind, unit.location);
                }
                itemTooltip("This unit, at this USB port. A unit moved to another port is "
                            "found there again while no other entry has it.");
            }
            ImGui::Separator();
            ImGui::TextDisabled("By model");
        }
        if (ImGui::MenuItem("HardSID 4U (USB)...")) {
            addUsbSidDevice(UsbSidKind::HardSid4U);
        }
        itemTooltip("A HardSID 4U: four SIDs. flipSID sends it the tune's SID register writes.");
        if (ImGui::MenuItem("HardSID UPlay (USB)...")) {
            addUsbSidDevice(UsbSidKind::HardSidUPlay);
        }
        itemTooltip("A HardSID UPlay: two SIDs, one sounding at a time. Untested: nobody with "
                    "flipSID has one yet, so please report how it goes.");
        if (ImGui::MenuItem("HardSID Uno (USB)...")) {
            addUsbSidDevice(UsbSidKind::HardSidUno);
        }
        itemTooltip("A HardSID Uno: one SID. Untested: nobody with flipSID has one yet, so "
                    "please report how it goes.");
        ImGui::Separator();
        if (ImGui::MenuItem("Mixer (network)...")) {
            mixerEdit_ = MixerSettings{};
            mixerEditIsNew_ = true;
            mixerEditOpen_ = true;
        }
        itemTooltip("A digital mixer whose input channel fades with flipSID's fade-outs, so a "
                    "HardSID's or an Ultimate's real SIDs fade too: a Behringer X Air (XR12, XR16, "
                    "XR18, MR18) over OSC.");
        ImGui::EndPopup();
    }
    if (!output.usbSidDevices.empty() || !output.usbSidSpares.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("SID Chips...")) {
            showSidChips_ = true;
            ImGui::SetWindowFocus(sidChipsWindowName);
        }
        itemTooltip("Every named SID: where it is fitted, its notes, and the songs set to play on it.");
    }
    drawUltimateEditor(output, commands);
    drawUsbSidEditor(output, commands);
    drawMixerEditor(output, commands);
}

// "Remove <name>?" in the row's popup; true when the user said yes.
bool MainWindow::drawRemovePopup(const char* name)
{
    bool remove = false;
    if (ImGui::BeginPopup("##removeDevice")) {
        ImGui::Text("Remove %s?", name);
        if (ImGui::Button("Remove")) {
            remove = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    return remove;
}

void MainWindow::drawUltimateRow(const OutputView& output, std::size_t index, Commands& commands)
{
    const OutputView::UltimateDevice& device = output.ultimateDevices[index];
    const UltimateDeviceSettings& settings = *device.settings;
    const bool isSelected = settings.id == deviceSelected_;
    bool active = settings.active;
    if (ImGui::Checkbox("##active", &active)) {
        std::vector<UltimateDeviceSettings> devices = devicesOf(output);
        devices[index].active = active;
        commands.ultimateDevices = std::move(devices);
    }
    itemTooltip(active ? "Tunes play on this device. Click to stop sending them."
                       : "Click to play the tunes on this device too.");
    ImGui::SameLine();
    ImGui::TextUnformatted(nameOf(settings));
    stateLabel(device.state, device.problem);
    ImGui::Indent();
    std::string facts = settings.host;
    if (!settings.product.empty()) {
        facts += ", " + settings.product;
    }
    if (!settings.firmware.empty()) {
        facts += ", firmware " + settings.firmware;
    }
    textDim(facts);
    if (!device.message.empty()) {
        textIn(widgets::errorColor(), device.message);
    }
    for (const std::string& warning : device.warnings) {
        textIn(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), warning);
    }
    if (ImGui::SmallButton("Edit") || (isSelected && deviceEditAsked_)) {
        ultimateEdit_ = settings;
        ultimateEditIsNew_ = false;
        ultimateEditOpen_ = true;
    }
    itemTooltip("Change the device's name, address, password and options.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Test")) {
        commands.checkUltimate = settings.id;
    }
    itemTooltip("Asks the device what it is (firmware, product). Doesn't touch "
                          "what it plays.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Remove") || (isSelected && deviceRemoveAsked_)) {
        ImGui::OpenPopup("##removeDevice");
    }
    itemTooltip("Remove the device from flipSID (after asking).");
    if (drawRemovePopup(nameOf(settings))) {
        const std::size_t count = output.ultimateDevices.size() + output.usbSidDevices.size() + output.mixers.size();
        const auto next = rowAfterRemove(count, index);
        deviceSelected_ = next ? deviceIdAt(output, *next) : std::string();
        std::vector<UltimateDeviceSettings> devices = devicesOf(output);
        devices.erase(devices.begin() + static_cast<std::ptrdiff_t>(index));
        commands.ultimateDevices = std::move(devices);
    }
    ImGui::Unindent();
}

void MainWindow::drawUsbSidRow(const OutputView& output, std::size_t index, Commands& commands)
{
    const OutputView::UsbSidDevice& device = output.usbSidDevices[index];
    const UsbSidDeviceSettings& settings = *device.settings;
    const bool isSelected = settings.id == deviceSelected_;
    const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    bool active = settings.active;
    if (ImGui::Checkbox("##active", &active)) {
        std::vector<UsbSidDeviceSettings> devices = usbSidDevicesOf(output);
        devices[index].active = active;
        commands.usbSidDevices = std::move(devices);
    }
    itemTooltip(active ? "Tunes play on this device's SID chips. Click to let go of the unit, "
                         "so that another program can use it."
                       : "Click to play the tunes on this device's SID chips too. flipSID "
                         "takes the unit for itself while this is ticked.",
                "One unit plays at a time: of several ticked entries the first has it.");
    ImGui::SameLine();
    ImGui::TextUnformatted(nameOf(settings));
    stateLabel(device.state, device.problem || device.setupHelp);
    if (device.setupHelp) {
        // The system refused to open the unit (#419): the way to mend it right after the
        // state, where the eye goes first (user requests, 2026-10-26). A plain button, as
        // the row's others: the state says what's wrong.
        ImGui::SameLine();
        if (ImGui::SmallButton("Fix\xE2\x80\xA6###setupHelp")) {
            commands.openHardsidHelp = device.bandwidthHelp ? HardSidHelpTopic::Dropouts : HardSidHelpTopic::Access;
        }
        itemTooltip(device.bandwidthHelp
                        ? "Click for how the HardSID and another USB device can both get the USB "
                          "bandwidth they need."
                        : "Click for what the system needs before flipSID may open it: on Linux a "
                          "udev rule, on Windows the WinUSB driver.");
        // The reason right after the button (user requests, 2026-10-27: the tooltip alone
        // hid it). A failed test's note says it already.
        if (!device.message.empty() && !(device.testFailed && !device.testNote.empty())) {
            ImGui::SameLine();
            textIn(widgets::errorColor(), device.message);
        }
    }
    // A test's result follows the state for a while (user request, 2026-10-12): "Ready ·
    // Test: the unit answers". Where the panel is too narrow for it, it is the next line.
    const ImVec4& noteColor = device.testFailed ? widgets::errorColor() : dim;
    bool noteBelow = false;
    if (!device.testNote.empty()) {
        const std::string_view separator = device.state.empty() ? "" : "\xC2\xB7 "; // middle dot
        const float width =
            ImGui::CalcTextSize(separator.data(), separator.data() + separator.size()).x
            + ImGui::CalcTextSize(device.testNote.data(),
                                  device.testNote.data() + device.testNote.size()).x;
        ImGui::SameLine();
        noteBelow = ImGui::GetCursorScreenPos().x + width > ImGui::GetCurrentWindow()->WorkRect.Max.x;
        if (noteBelow) {
            ImGui::NewLine();
        } else {
            if (!separator.empty()) {
                ImGui::TextDisabled("%s", "\xC2\xB7");
                ImGui::SameLine();
            }
            ImGui::PushStyleColor(ImGuiCol_Text, noteColor);
            ImGui::TextUnformatted(device.testNote.data(),
                                   device.testNote.data() + device.testNote.size());
            ImGui::PopStyleColor();
        }
    }
    ImGui::Indent();
    if (noteBelow) {
        textIn(noteColor, device.testNote);
    }
    textDim(device.facts);
    if (ImGui::SmallButton("Edit") || (isSelected && deviceEditAsked_)) {
        editUsbSidDevice(settings);
    }
    itemTooltip("Change the device's name, the chip in each socket and each SID's name, the "
                "SIDs that 6581, 8580, 2SID and 3SID tunes play on by default, the pitch "
                "correction and the clock offset, and test the sockets.");
    ImGui::SameLine();
    ImGui::BeginDisabled(device.testRunning);
    if (ImGui::SmallButton("Test")) {
        commands.checkUsbSid = settings.id;
    }
    ImGui::EndDisabled();
    itemTooltip("Opens the unit and reads its status. Makes no sound and doesn't touch what "
                "it plays.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Debug")) {
        openUsbSidDebug(settings.id);
    }
    itemTooltip("Opens a window with everything the unit's driver reports, one value a line: "
                "the clock, the queue, the drift and every counter. It can be docked.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Remove") || (isSelected && deviceRemoveAsked_)) {
        ImGui::OpenPopup("##removeDevice");
    }
    itemTooltip("Remove the device from flipSID (after asking).");
    if (drawRemovePopup(nameOf(settings))) {
        const std::size_t ultimates = output.ultimateDevices.size();
        const auto next =
            rowAfterRemove(ultimates + output.usbSidDevices.size() + output.mixers.size(), ultimates + index);
        deviceSelected_ = next ? deviceIdAt(output, *next) : std::string();
        std::vector<UsbSidDeviceSettings> devices = usbSidDevicesOf(output);
        devices.erase(devices.begin() + static_cast<std::ptrdiff_t>(index));
        commands.usbSidDevices = std::move(devices);
    }
    // A refused open's reason is after its Fix button (setupHelp above).
    if (!device.message.empty() && !device.setupHelp) {
        textIn(widgets::errorColor(), device.message);
    }
    if (!device.plan.empty()) {
        textIn(dim, device.plan);
    }
    for (const std::string& warning : device.warnings) {
        textIn(dim, warning);
    }
    // A clock measurement is long and ends in an offer: it keeps a line of its own.
    if (!device.calibration.empty()) {
        textIn(device.calibrationFailed ? widgets::errorColor() : dim, device.calibration);
    }
    // "Play on" (#334): a setting, so its buttons work whether or not the entry is ticked
    // or plays. With no socket fitted there is nothing to choose. Last in the row, under
    // Edit, Test and Remove (user decision, 2026-10-11).
    if (device.playOnChoices.size() > 1) {
        ImGui::TextDisabled("Play on");
        const ImGuiStyle& style = ImGui::GetStyle();
        const float right = ImGui::GetCurrentWindow()->WorkRect.Max.x;
        float firstX = 0.0f;
        for (const OutputView::UsbSidDevice::PlayOnChoice& choice : device.playOnChoices) {
            const std::string label = std::string(choice.button) + "##playOn";
            // In a narrow panel the buttons go on under the first one.
            const float width = ImGui::CalcTextSize(label.c_str(), nullptr, true).x
                                + style.FramePadding.x * 2.0f;
            ImGui::SameLine();
            if (firstX == 0.0f) {
                firstX = ImGui::GetCursorPosX();
            } else if (ImGui::GetCursorScreenPos().x + width > right) {
                ImGui::NewLine();
                ImGui::SetCursorPosX(firstX);
            }
            ImGui::PushID(static_cast<int>(choice.playOn));
            // The current choice looks held down, like the top bar's shuffle and repeat.
            if (choice.current) {
                ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_ButtonActive]);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, style.Colors[ImGuiCol_ButtonActive]);
            }
            const bool pressed = ImGui::SmallButton(label.c_str());
            if (choice.current) {
                ImGui::PopStyleColor(2);
            }
            const bool keyed = isSelected && devicePlayOnAsked_ == choice.playOn;
            if ((pressed || keyed) && !choice.current) {
                commands.usbSidPlayOn = Commands::UsbSidPlayOn{settings.id, choice.playOn};
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                const std::string key = std::string("Applies at once: a playing tune moves "
                                                    "after a short silence. Key ")
                                        + std::to_string(choice.playOn)
                                        + " while this row is selected. The device in the "
                                          "status bar has the same choices.";
                itemTooltip(choice.tooltip, key);
            }
            ImGui::PopID();
        }
    }
    ImGui::Unindent();
}

void MainWindow::openUsbSidDebug(std::string id)
{
    usbSidDebug_ = std::move(id);
    usbSidDebugFocus_ = true;
    usbSidDebugHidden_.clear();
}

// A HardSID entry's Debug window (#342): what the SID-out service says of its unit, one
// value a line. A tab after Output at first, and dockable like the Filter curves panel.
void MainWindow::drawUsbSidDebug(const OutputView& output)
{
    if (usbSidDebug_.empty()) {
        return;
    }
    const auto device = std::ranges::find_if(
        output.usbSidDevices,
        [&](const OutputView::UsbSidDevice& item) { return item.settings->id == usbSidDebug_; });
    if (device == output.usbSidDevices.end()) {
        // The entry was removed: its window goes with it.
        usbSidDebug_.clear();
        return;
    }
    // One id for every entry, so the window stays where it was put, and a renamed entry
    // only changes the title.
    const std::string title = std::string(nameOf(*device->settings)) + " (debug)"
                              + usbSidDebugWindowId;
    const float font = ImGui::GetFontSize();
    // Its size while it floats: with no shown, docked Output panel, or once dragged out.
    ImGui::SetNextWindowSize(ImVec2(font * 24.0f, font * 46.0f), ImGuiCond_FirstUseEver);
    // The first time ever (no place in the ini file yet), a tab of the node that has the
    // Output panel: appearing last, it comes after Output. Later the saved place decides.
    // Not one of the layout's panels, or every saved layout would be rebuilt once for it.
    // With Output closed it floats: a tab there would bring a hidden column back.
    if (const ImGuiID node = showOutput_ ? widgets::dockNodeOf(outputPanelName) : 0) {
        ImGui::SetNextWindowDockID(node, ImGuiCond_FirstUseEver);
    }
    if (usbSidDebugFocus_) {
        // Only on the click: in front when it floats, the selected tab when it is docked.
        ImGui::SetNextWindowFocus();
        usbSidDebugFocus_ = false;
    }
    bool open = true;
    if (ImGui::Begin(title.c_str(), &open)) {
        if (ImGui::BeginTable("values", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg
                                               | ImGuiTableFlags_ScrollY)) {
            ImGui::TableSetupColumn("name");
            ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
            for (const OutputView::UsbSidDevice::DebugValue& value : device->debug) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                widgets::textDim(value.name);
                ImGui::TableNextColumn();
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(value.value.data(), value.value.data() + value.value.size());
                ImGui::PopTextWrapPos();
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
    if (!open) {
        usbSidDebug_.clear();
    }
}

// The defaults per kind of tune (#334), for the whole collection since #315: which named
// SIDs a 6581 or 8580 tune of one, two or three SIDs plays on while nothing is chosen for
// it. A tune's further SIDs are picked on the first one's unit.
void MainWindow::drawSidChipDefaults(const OutputView& output, Commands& commands)
{
    if (output.usbSidDefaults == nullptr) {
        return;
    }
    const std::array<UsbSidDefault, usbSidDefaultCases>& defaults = *output.usbSidDefaults;
    std::size_t set = 0;
    for (const UsbSidDefault& chosen : defaults) {
        set += std::ranges::any_of(chosen, [](const std::string& id) { return !id.empty(); }) ? 1 : 0;
    }
    char header[48] = "Defaults###sidChipDefaults";
    if (set != 0) {
        std::snprintf(header, sizeof(header), "Defaults (%zu set)###sidChipDefaults", set);
    }
    sidChipDefaultsOpen_ =
        ImGui::TreeNodeEx(header, ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_DefaultOpen);
    itemTooltip("The SIDs a tune plays on while nothing is chosen for it, by the tune's chip "
                "and its number of SIDs. Automatic: each SID of the tune takes the lowest "
                "free socket of its own chip model.",
                "With Play on switched, the other SIDs of a 2SID or 3SID tune still take their "
                "default's.");
    if (!sidChipDefaultsOpen_) {
        return;
    }
    // The fitted SIDs, with their unit: a default can only play on a fitted one.
    struct Fitted {
        const UsbSidInstalled* sid;
        UsbSidChip chip;
        const UsbSidDeviceSettings* device;
        std::size_t socket;
    };
    std::vector<Fitted> fitted;
    for (const OutputView::UsbSidDevice& device : output.usbSidDevices) {
        const UsbSidDeviceSettings& d = *device.settings;
        for (std::size_t socket = 0; socket < usbSidSocketCount(d.kind); ++socket) {
            if (d.sockets[socket] != UsbSidChip::None && !d.sids[socket].id.empty()) {
                fitted.push_back({&d.sids[socket], d.sockets[socket], &d, socket});
            }
        }
    }
    const char* chipNames[] = {"Not used", "6581", "8580"};
    const auto labelOf = [&](const Fitted& f) {
        const std::string place = std::string(nameOf(*f.device)) + " socket " + std::to_string(f.socket + 1);
        return (f.sid->name.empty() ? std::string(chipNames[static_cast<int>(f.chip)]) : f.sid->name) + " ("
               + (f.sid->name.empty() ? place : std::string(chipNames[static_cast<int>(f.chip)]) + ", " + place) + ")";
    };
    const auto find = [&](const std::string& id) {
        return std::ranges::find_if(fitted, [&](const Fitted& f) { return f.sid->id == id; });
    };
    const float font = ImGui::GetFontSize();
    const float combo = font * 12.0f;
    std::vector<std::string> notes;
    if (ImGui::BeginTable("sidChipDefaults", 4, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableNextRow();
        for (int column = 1; column < 4; ++column) {
            ImGui::TableSetColumnIndex(column);
            ImGui::TextDisabled("SID %d", column);
        }
        for (std::size_t which = 0; which < usbSidDefaultCases; ++which) {
            const auto kind = static_cast<UsbSidDefaultCase>(which);
            const std::string label(usbSidDefaultLabel(kind));
            const UsbSidDefault& chosen = defaults[which];
            ImGui::PushID(static_cast<int>(which));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", label.c_str());
            const auto first = find(chosen[0]);
            const UsbSidDeviceSettings* unit = first != fitted.end() ? first->device : nullptr;
            for (std::size_t sid = 0; sid < usbSidDefaultCount(kind); ++sid) {
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(sid));
                const auto now = find(chosen[sid]);
                // A spare chosen: the automatic choice plays, so it says so (#420); the
                // choice is kept for when the chip is fitted again.
                const bool spareChosen = !chosen[sid].empty() && now == fitted.end();
                const std::string preview = now != fitted.end() ? labelOf(*now) : std::string("Auto");
                ImGui::SetNextItemWidth(combo);
                const bool comboOpen = ImGui::BeginCombo("##sid", preview.c_str(), ImGuiComboFlags_HeightLarge);
                if (spareChosen && !comboOpen) {
                    const auto spare = std::ranges::find_if(
                        output.usbSidSpares, [&](const UsbSidSpare& s) { return s.sid.id == chosen[sid]; });
                    const std::string chosenName =
                        spare == output.usbSidSpares.end() ? std::string("The chosen SID")
                        : spare->sid.name.empty()         ? std::string("The chosen ") + chipNames[static_cast<int>(spare->chip)]
                                                          : spare->sid.name;
                    widgets::setItemTooltip("%s isn't fitted, so the automatic choice plays. It plays here again "
                                          "once it's fitted.",
                                          chosenName.c_str());
                }
                if (comboOpen) {
                    std::optional<std::string> picked;
                    if (ImGui::Selectable("Automatic", chosen[sid].empty())) {
                        picked = std::string();
                    }
                    for (const Fitted& f : fitted) {
                        // SID 2 and 3 on SID 1's unit, and each SID once.
                        if ((sid != 0 && f.device != unit)
                            || std::ranges::any_of(chosen, [&](const std::string& id) {
                                   return id == f.sid->id && id != chosen[sid];
                               })) {
                            continue;
                        }
                        ImGui::PushID(f.sid->id.c_str());
                        if (ImGui::Selectable(labelOf(f).c_str(), f.sid->id == chosen[sid])) {
                            picked = f.sid->id;
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                    if (picked && *picked != chosen[sid]) {
                        std::array<UsbSidDefault, usbSidDefaultCases> next = defaults;
                        next[which][sid] = *picked;
                        if (sid == 0) {
                            // The others are on another clock with another unit.
                            const auto to = find(*picked);
                            for (std::size_t other = 1; other < usbSidDefaultSids; ++other) {
                                const auto o = find(next[which][other]);
                                if (o != fitted.end() && (to == fitted.end() || o->device != to->device)) {
                                    next[which][other].clear();
                                }
                            }
                        }
                        commands.usbSidDefaults = next;
                    }
                }
                ImGui::PopID();
            }
            // What is wrong with it, as the unit of its first SID sees it.
            if (unit != nullptr) {
                UsbSidDeviceSettings seen = *unit;
                seen.defaults = defaults;
                const UsbSidDefaultCheck check = checkUsbSidDefault(seen, kind);
                // Not fitted: the combo says "Auto", its tooltip why (#420).
                if (!check.note.empty() && !check.notFitted) {
                    notes.push_back(check.note);
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, themeColor(Color::Warning));
    for (const std::string& note : notes) {
        textWrapped(note);
    }
    ImGui::PopStyleColor();
}

// The SID chips window (#315, DESIGN §7.3 "Named SIDs, per-tune choices and several
// units"): every named SID, fitted or not, with where it is and the songs set to it.
// Fitting is the unit's editor's; here a SID is named, noted, given its model, added
// while not fitted, or removed.
void MainWindow::drawSidChips(const OutputView& output, Commands& commands)
{
    if (!showSidChips_) {
        return;
    }
    const float font = ImGui::GetFontSize();
    // Room for a unit's four SIDs, a few spares and the Defaults table under them.
    ImGui::SetNextWindowSize(ImVec2(font * 52.0f, font * 38.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(sidChipsWindowName, &showSidChips_)) {
        ImGui::End();
        return;
    }
    struct Row {
        const UsbSidInstalled* sid;
        UsbSidChip chip;
        std::string place;
        const UsbSidDeviceSettings* device; // null: a spare
        std::size_t socket;
    };
    std::vector<Row> rows;
    for (const OutputView::UsbSidDevice& device : output.usbSidDevices) {
        const UsbSidDeviceSettings& d = *device.settings;
        for (std::size_t socket = 0; socket < usbSidSocketCount(d.kind); ++socket) {
            if (d.sockets[socket] != UsbSidChip::None && !d.sids[socket].id.empty()) {
                rows.push_back({&d.sids[socket], d.sockets[socket],
                                std::string(nameOf(d)) + ", socket " + std::to_string(socket + 1), &d, socket});
            }
        }
    }
    for (const UsbSidSpare& spare : output.usbSidSpares) {
        rows.push_back({&spare.sid, spare.chip, "Not fitted", nullptr, 0});
    }
    const char* chipNames[] = {"Not used", "6581", "8580"};
    const auto label = [&](const Row& row) {
        return row.sid->name.empty() ? std::string(chipNames[static_cast<int>(row.chip)]) + " (" + row.place + ")"
                                     : row.sid->name;
    };

    // Names tell SIDs apart in the songs' menus: said while two of a model have none.
    for (const UsbSidChip chip : {UsbSidChip::Mos6581, UsbSidChip::Mos8580}) {
        const auto unnamed = std::ranges::count_if(rows, [&](const Row& row) { return row.chip == chip && row.sid->name.empty(); });
        if (unnamed >= 2) {
            ImGui::PushStyleColor(ImGuiCol_Text, themeColor(Color::Warning));
            textWrapped(std::to_string(unnamed) + " of your " + chipNames[static_cast<int>(chip)]
                        + "s have no name: name them so the songs' SID menus can tell them apart, e.g. "
                          "by the markings on the chip (\"R4AR 3789\").");
            ImGui::PopStyleColor();
        }
    }
    if (rows.empty()) {
        textWrapped("No named SIDs yet. Fit a SID in a socket of a HardSID device (Output tab, the "
                    "device's Edit), or add one here that isn't fitted.");
    }

    // A change: the entries and the spares as they are, edited.
    const auto collection = [&] {
        Commands::UsbSidCollection c;
        c.devices = usbSidDevicesOf(output);
        c.spares.assign(output.usbSidSpares.begin(), output.usbSidSpares.end());
        return c;
    };
    const auto openEdit = [&](const Row* row) {
        sidChipEdit_ = SidChipEdit{};
        sidChipEdit_.open = true;
        if (row != nullptr) {
            sidChipEdit_.id = row->sid->id;
            copyText(sidChipEdit_.name, row->sid->name);
            copyText(sidChipEdit_.notes, row->sid->notes);
            sidChipEdit_.chip = static_cast<int>(row->chip);
        }
    };

    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                  ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    const float footer = ImGui::GetFrameHeightWithSpacing() * 1.5f + (sidChipDefaultsOpen_ ? font * 12.0f : font * 1.6f);
    if (!rows.empty() && ImGui::BeginTable("sidChips", 6, flags, ImVec2(0.0f, -footer))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Model", ImGuiTableColumnFlags_WidthFixed, font * 3.5f);
        ImGui::TableSetupColumn("Fitted in", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Notes", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Songs", ImGuiTableColumnFlags_WidthFixed, font * 3.5f);
        ImGui::TableSetupColumn("##actions", ImGuiTableColumnFlags_WidthFixed, font * 8.5f);
        ImGui::TableHeadersRow();
        for (const Row& row : rows) {
            ImGui::PushID(row.sid->id.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (row.sid->name.empty()) {
                ImGui::TextDisabled("Unnamed");
            } else {
                ImGui::TextUnformatted(row.sid->name.c_str());
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(chipNames[static_cast<int>(row.chip)]);
            ImGui::TableNextColumn();
            if (row.device == nullptr) {
                ImGui::TextDisabled("Not fitted");
            } else {
                ImGui::TextUnformatted(row.place.c_str());
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.sid->notes.c_str());
            ImGui::TableNextColumn();
            // How many songs and playlist entries are set to it; a click lists them.
            const std::vector<OutputView::SidUse>* uses = nullptr;
            if (output.sidUses != nullptr) {
                if (const auto found = output.sidUses->find(row.sid->id); found != output.sidUses->end()) {
                    uses = &found->second;
                }
            }
            const std::string count = std::to_string(uses != nullptr ? uses->size() : 0);
            if (uses == nullptr) {
                ImGui::TextDisabled("%s", count.c_str());
            } else if (ImGui::SmallButton(count.c_str())) {
                ImGui::OpenPopup("##uses");
            }
            if (uses != nullptr) {
                widgets::setItemTooltip("The songs and playlist entries set to play on it: click for the list");
            }
            if (uses != nullptr && ImGui::BeginPopup("##uses")) {
                ImGui::TextDisabled("Set to play on %s", label(row).c_str());
                ImGui::Separator();
                for (std::size_t i = 0; i < uses->size(); ++i) {
                    const OutputView::SidUse& use = (*uses)[i];
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(use.label.c_str())) {
                        if (use.tune) {
                            commands.show.inBrowser = *use.tune;
                        } else if (!use.playlist.empty()) {
                            commands.showEntry = Commands::EntryRef{use.playlist, use.row};
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("Edit")) {
                openEdit(&row);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) {
                sidChipRemove_ = row.sid->id;
                ImGui::OpenPopup("##remove");
            }
            if (ImGui::BeginPopup("##remove")) {
                const std::size_t used = uses != nullptr ? uses->size() : 0;
                ImGui::TextUnformatted(("Remove " + label(row) + " from your SIDs?").c_str());
                if (row.device != nullptr) {
                    ImGui::TextDisabled("Its socket is left empty.");
                }
                if (used != 0) {
                    ImGui::TextDisabled("%zu song%s set to it play by the defaults then.", used, used == 1 ? " is" : "s are");
                }
                if (ImGui::Button("Remove")) {
                    Commands::UsbSidCollection c = collection();
                    for (UsbSidDeviceSettings& device : c.devices) {
                        for (std::size_t socket = 0; socket < usbSidSockets; ++socket) {
                            if (device.sids[socket].id == sidChipRemove_) {
                                device.sockets[socket] = UsbSidChip::None;
                                device.sids[socket] = {};
                            }
                        }
                    }
                    std::erase_if(c.spares, [&](const UsbSidSpare& spare) { return spare.sid.id == sidChipRemove_; });
                    c.removed.push_back(sidChipRemove_);
                    commands.usbSidCollection = std::move(c);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel")) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ImGui::Button("New SID...")) {
        openEdit(nullptr);
    }
    itemTooltip("A SID that isn't fitted in a unit yet. Fit it in a socket with the unit's Edit.");
    drawSidChipDefaults(output, commands);

    // The editor: name, model and notes of one SID.
    if (sidChipEdit_.open) {
        ImGui::OpenPopup("SID chip");
        sidChipEdit_.open = false;
    }
    if (ImGui::BeginPopupModal("SID chip", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (beginDetailsTable("sidChipEdit")) {
            rowLabel("Name", true);
            if (ImGui::IsWindowAppearing()) {
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(font * 16.0f);
            ImGui::InputTextWithHint("##name", "e.g. R4AR 3789", sidChipEdit_.name.data(), sidChipEdit_.name.size());
            itemTooltip("What the songs' SID menus call it. The markings on the chip tell SIDs apart well.");
            rowLabel("Model", true);
            ImGui::SetNextItemWidth(font * 8.0f);
            const char* models[] = {"6581", "8580"};
            int model = sidChipEdit_.chip == 2 ? 1 : 0;
            if (ImGui::Combo("##model", &model, models, 2)) {
                sidChipEdit_.chip = model + 1;
            }
            rowLabel("Notes", true);
            ImGui::SetNextItemWidth(font * 16.0f);
            ImGui::InputTextWithHint("##notes", "e.g. warm filter", sidChipEdit_.notes.data(), sidChipEdit_.notes.size());
            itemTooltip("Shown with its name in the songs' SID menus.");
            ImGui::EndTable();
        }
        if (ImGui::Button(sidChipEdit_.id.empty() ? "Add" : "Save")) {
            Commands::UsbSidCollection c = collection();
            const UsbSidInstalled edited{sidChipEdit_.id, trimmed(sidChipEdit_.name.data()),
                                         trimmed(sidChipEdit_.notes.data())};
            const auto chip = static_cast<UsbSidChip>(sidChipEdit_.chip);
            bool found = false;
            for (UsbSidDeviceSettings& device : c.devices) {
                for (std::size_t socket = 0; socket < usbSidSockets; ++socket) {
                    if (!edited.id.empty() && device.sids[socket].id == edited.id) {
                        device.sids[socket] = edited;
                        device.sockets[socket] = chip;
                        found = true;
                    }
                }
            }
            for (UsbSidSpare& spare : c.spares) {
                if (!edited.id.empty() && spare.sid.id == edited.id) {
                    spare = UsbSidSpare{edited, chip};
                    found = true;
                }
            }
            if (!found) {
                c.spares.push_back(UsbSidSpare{edited, chip}); // the app gives it an id
            }
            commands.usbSidCollection = std::move(c);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::End();
}

void MainWindow::drawUsbSidEditor(const OutputView& output, Commands& commands)
{
    constexpr const char* popup = "HardSID device";
    if (usbSidEditOpen_ && usbSidEdit_) {
        copyText(usbSidName_, usbSidEdit_->name);
        for (std::size_t socket = 0; socket < usbSidSockets; ++socket) {
            copyText(usbSidSocketNames_[socket], usbSidEdit_->sids[socket].name);
        }
        ImGui::OpenPopup(popup);
        usbSidEditOpen_ = false;
    }
    if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    if (!usbSidEdit_) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    UsbSidDeviceSettings& edit = *usbSidEdit_;
    // The saved entry's row, for what the service says of it.
    const OutputView::UsbSidDevice* saved = nullptr;
    for (const OutputView::UsbSidDevice& device : output.usbSidDevices) {
        if (!usbSidEditIsNew_ && device.settings->id == edit.id) {
            saved = &device;
        }
    }
    // One unit at a time, so any entry's tune keeps the sockets busy.
    const bool playing = std::ranges::any_of(
        output.usbSidDevices, [](const OutputView::UsbSidDevice& device) { return device.playing; });
    const bool testing = std::ranges::any_of(
        output.usbSidDevices, [](const OutputView::UsbSidDevice& device) { return device.testRunning; });
    const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    const float field = ImGui::GetFontSize() * 18.0f;
    if (beginDetailsTable("usbSidEdit")) {
        rowLabel("Name", true);
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(field);
        const char* nameHint = edit.kind == UsbSidKind::HardSidUPlay ? "e.g. UPlay"
                               : edit.kind == UsbSidKind::HardSidUno  ? "e.g. Uno 8580"
                                                                      : "e.g. 4U 6581";
        ImGui::InputTextWithHint("##name", nameHint, usbSidName_.data(), usbSidName_.size());
        itemTooltip("What the device list calls it. Its SIDs have names of their own: songs are "
                    "set to play on a SID, which can move between sockets and units.");
        // Which unit it is (#315, part 2): by its USB port, the one it was found at.
        rowLabel("Port", true);
        if (edit.port.empty()) {
            ImGui::TextDisabled("Any: the first %s found", usbSidKindLabel(edit.kind).data());
        } else {
            ImGui::Text("USB %s", edit.port.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("Any")) {
                edit.port.clear();
            }
            itemTooltip("Lets go of this port: the entry takes the first unit of its model that no "
                        "other entry has, and keeps the port it is found at.");
        }
        // In UsbSidChip's order.
        const char* chipNames[] = {"Not used", "6581", "8580"};
        for (std::size_t socket = 0; socket < usbSidSocketCount(edit.kind); ++socket) {
            ImGui::PushID(static_cast<int>(socket));
            char label[16];
            std::snprintf(label, sizeof(label), "Socket %zu", socket + 1);
            rowLabel(label, true);
            const int chip = static_cast<int>(edit.sockets[socket]);
            // Which SID sits here (#315): a new one, a spare, or one from another socket,
            // which moves here with its name and notes.
            const auto fit = [&](UsbSidChip model, const UsbSidInstalled& sid) {
                for (std::size_t other = 0; other < usbSidSockets; ++other) {
                    if (other != socket && !sid.id.empty() && edit.sids[other].id == sid.id) {
                        edit.sockets[other] = UsbSidChip::None;
                        edit.sids[other] = {};
                        usbSidSocketNames_[other].fill('\0');
                    }
                }
                edit.sockets[socket] = model;
                edit.sids[socket] = sid;
                copyText(usbSidSocketNames_[socket], sid.name);
            };
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
            if (ImGui::BeginCombo("##chip", chip == 0 ? "Empty" : chipNames[chip])) {
                if (ImGui::Selectable("Empty", chip == 0) && chip != 0) {
                    edit.sockets[socket] = UsbSidChip::None;
                }
                widgets::setItemTooltip("Empty, or its output isn't cabled: never written to. A SID "
                                      "taken out stays in SID Chips, not fitted.");
                for (const UsbSidChip model : {UsbSidChip::Mos6581, UsbSidChip::Mos8580}) {
                    const std::string item = std::string("New ") + chipNames[static_cast<int>(model)];
                    if (ImGui::Selectable(item.c_str())) {
                        fit(model, UsbSidInstalled{});
                    }
                }
                bool separated = false;
                const auto offer = [&](UsbSidChip model, const UsbSidInstalled& sid, const std::string& where) {
                    if (sid.id.empty() || sid.id == edit.sids[socket].id) {
                        return;
                    }
                    if (!separated) {
                        ImGui::Separator();
                        separated = true;
                    }
                    const std::string name = sid.name.empty() ? std::string("Unnamed") : sid.name;
                    const std::string item = name + " (" + chipNames[static_cast<int>(model)] + ", " + where + ")";
                    ImGui::PushID(sid.id.c_str());
                    if (ImGui::Selectable(item.c_str())) {
                        fit(model, sid);
                    }
                    ImGui::PopID();
                };
                for (const UsbSidSpare& spare : output.usbSidSpares) {
                    offer(spare.chip, spare.sid, "not fitted");
                }
                for (std::size_t other = 0; other < usbSidSocketCount(edit.kind); ++other) {
                    if (other != socket && edit.sockets[other] != UsbSidChip::None) {
                        offer(edit.sockets[other], edit.sids[other], "socket " + std::to_string(other + 1));
                    }
                }
                for (const OutputView::UsbSidDevice& device : output.usbSidDevices) {
                    const UsbSidDeviceSettings& d = *device.settings;
                    for (std::size_t other = 0; other < usbSidSocketCount(d.kind) && d.id != edit.id; ++other) {
                        if (d.sockets[other] != UsbSidChip::None) {
                            offer(d.sockets[other], d.sids[other],
                                  std::string(nameOf(d)) + " socket " + std::to_string(other + 1));
                        }
                    }
                }
                ImGui::EndCombo();
            }
            itemTooltip("The SID in this socket: nothing can detect it, so set it as the unit is "
                        "fitted. A SID from elsewhere moves here, with its name and notes; its "
                        "model and notes are in SID Chips.",
                        "A tune plays on a socket of its chip model when there is one.");
            ImGui::SameLine();
            // The SID's own name; without one it goes by its socket and chip.
            char hint[32];
            if (edit.sockets[socket] == UsbSidChip::None) {
                std::snprintf(hint, sizeof(hint), "Socket %zu", socket + 1);
            } else {
                std::snprintf(hint, sizeof(hint), "Socket %zu (%s)", socket + 1, chipNames[chip]);
            }
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
            ImGui::InputTextWithHint("##sidName", hint, usbSidSocketNames_[socket].data(),
                                     usbSidSocketNames_[socket].size());
            itemTooltip("A name for the SID in this socket, e.g. \"R4AR 3789\" or \"8580R5 "
                        "warm\". Names needn't differ: flipSID tells the SIDs apart itself.");
            ImGui::SameLine();
            // Why the test is off, for its tooltip: a button that is off shows none itself.
            const char* off = saved == nullptr ? "Off until the device is added: a test needs a "
                                                 "saved entry."
                              : playing        ? "Off while the unit plays a tune."
                              : testing        ? "A test is running."
                              : edit.sockets[socket] == UsbSidChip::None
                                  ? "Off while the socket is set to Not used."
                                  : nullptr;
            ImGui::BeginDisabled(off != nullptr);
            if (ImGui::Button("Test")) {
                commands.testUsbSidSocket =
                    Commands::SocketTest{edit.id, static_cast<std::uint8_t>(socket)};
            }
            ImGui::EndDisabled();
            if (off == nullptr) {
                itemTooltip("Plays a tone of about a second on this socket's chip, then "
                            "silence.");
            } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip |
                                            ImGuiHoveredFlags_AllowWhenDisabled) &&
                       widgets::beginTooltip()) {
                widgets::tooltipText(off);
                widgets::endTooltip();
            }
            ImGui::PopID();
        }
        rowLabel("Pitch", true);
        // In UsbSidPitch's order.
        const char* pitchNames[] = {"Corrected", "Raw registers"};
        int pitch = static_cast<int>(edit.pitch);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
        if (ImGui::Combo("##pitch", &pitch, pitchNames, static_cast<int>(std::size(pitchNames)))) {
            edit.pitch = static_cast<UsbSidPitch>(pitch);
        }
        itemTooltip("The unit's chips run at 1 MHz, a C64's a little slower (PAL) or faster "
                    "(NTSC), and a note's pitch follows the chip's clock.\n"
                    "Corrected: flipSID rescales the notes, so a tune sounds at the pitch it "
                    "has on a C64.\n"
                    "Raw registers: the tune's own values go to the chips untouched. A PAL "
                    "tune then sounds 1.5 % sharp (a quarter of a semitone), an NTSC tune "
                    "2.2 % flat.",
                    "The tempo is right either way. A change applies at once: a playing tune "
                    "restarts its notes after a short silence.");
        rowLabel("Clock offset", true);
        int ppm = edit.clockPpm;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        if (ImGui::InputInt("ppm##clockPpm", &ppm, 0, 0)) {
            edit.clockPpm = std::clamp(ppm, -maxUsbSidClockPpm, maxUsbSidClockPpm);
        }
        itemTooltip("How far this unit's clock is from 1 MHz, in parts per million (-2000 to "
                    "2000; negative is slow). Measure finds it.",
                    "0 is fine for most units: 100 ppm is far too little to hear, and while a "
                    "tune plays flipSID follows the unit's pace anyway. The right value only "
                    "keeps those corrections small.");
        ImGui::SameLine();
        const bool measuring = saved != nullptr && saved->calibrating;
        if (measuring) {
            if (ImGui::Button("Cancel##measure")) {
                commands.cancelUsbSidCalibration = true;
            }
            itemTooltip("Ends the measurement. Nothing is stored.");
        } else {
            const char* off = saved == nullptr ? "Off until the device is added: measuring "
                                                 "needs a saved entry."
                              : playing        ? "Off while the unit plays a tune."
                              : testing        ? "A test is running."
                                               : nullptr;
            ImGui::BeginDisabled(off != nullptr);
            if (ImGui::Button("Measure")) {
                commands.calibrateUsbSid = edit.id;
            }
            ImGui::EndDisabled();
            if (off == nullptr) {
                itemTooltip("Measures the unit's clock against this computer's. It takes 3 "
                            "minutes and can be cancelled. Silent: the unit only counts time, "
                            "and no SID chip is written to.",
                            "The unit plays no tune while this runs. The result shows below, "
                            "with how exact it is; nothing is stored until you take it and "
                            "press Save.");
            } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip |
                                            ImGuiHoveredFlags_AllowWhenDisabled) &&
                       widgets::beginTooltip()) {
                widgets::tooltipText(off);
                widgets::endTooltip();
            }
        }
        ImGui::EndTable();
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + field * 1.5f);
    // (Not textIn(): it wraps at the window's edge, which a window that sizes itself to
    // its content doesn't have on its first frame, and the dialog opened far too tall.)
    const auto note = [](const ImVec4& color, std::string_view text) {
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextUnformatted(text.data(), text.data() + text.size());
        ImGui::PopStyleColor();
    };
    if (saved != nullptr && !saved->calibration.empty()) {
        note(saved->calibrationFailed ? widgets::errorColor() : dim, saved->calibration);
        if (saved->calibrating) {
            ImGui::ProgressBar(saved->calibrationProgress, ImVec2(field * 1.5f, 0.0f), "");
        } else if (saved->calibrationOffer && *saved->calibrationOffer != edit.clockPpm) {
            char use[40];
            std::snprintf(use, sizeof(use), "Use %+d ppm", *saved->calibrationOffer);
            if (ImGui::Button(use)) {
                edit.clockPpm = *saved->calibrationOffer;
            }
            itemTooltip("Puts the measured value into Clock offset. Save keeps it.");
        }
    } else if (saved != nullptr && !saved->test.empty()) {
        note(saved->testFailed ? widgets::errorColor() : dim, saved->test);
    }
    if (std::ranges::all_of(edit.sockets, [](UsbSidChip chip) { return chip == UsbSidChip::None; })) {
        note(dim, "With no socket set the device can't play.");
    }
    // Names tell the SIDs apart in the songs' SID menus (#315).
    for (const UsbSidChip model : {UsbSidChip::Mos6581, UsbSidChip::Mos8580}) {
        std::size_t unnamed = 0;
        for (std::size_t socket = 0; socket < usbSidSocketCount(edit.kind); ++socket) {
            unnamed += edit.sockets[socket] == model && trimmed(usbSidSocketNames_[socket].data()).empty() ? 1 : 0;
        }
        if (unnamed >= 2) {
            note(themeColor(Color::Warning),
                 std::string("Name your ") + (model == UsbSidChip::Mos6581 ? "6581" : "8580")
                     + "s so the songs' SID menus can tell them apart, e.g. by the markings on the chip.");
        }
    }
    if (edit.kind == UsbSidKind::HardSidUPlay) {
        note(dim, "One SID sounds at a time: a relay connects it. Moving to the other socket "
                  "takes about a quarter of a second and resets that chip. 2SID and 3SID "
                  "tunes are skipped.");
    } else if (edit.kind == UsbSidKind::HardSidUno) {
        note(dim, "2SID and 3SID tunes are skipped.");
    }
    ImGui::PopTextWrapPos();
    // One entry per unit (#315, part 2).
    const auto sameUnit = std::ranges::find_if(output.usbSidDevices, [&](const OutputView::UsbSidDevice& other) {
        return !edit.port.empty() && other.settings->id != edit.id && other.settings->port == edit.port;
    });
    const bool taken = sameUnit != output.usbSidDevices.end();
    if (taken) {
        note(themeColor(Color::Warning), std::string(nameOf(*sameUnit->settings)) + " is the unit at USB "
                                             + edit.port + " already: one entry per unit.");
    }
    ImGui::BeginDisabled(taken);
    const bool save = ImGui::Button(usbSidEditIsNew_ ? "Add" : "Save");
    ImGui::EndDisabled();
    if (save) {
        edit.name = trimmed(usbSidName_.data());
        for (std::size_t socket = 0; socket < usbSidSockets; ++socket) {
            edit.sids[socket].name = trimmed(usbSidSocketNames_[socket].data());
        }
        std::vector<UsbSidDeviceSettings> devices = usbSidDevicesOf(output);
        if (usbSidEditIsNew_) {
            deviceAdded_ = DeviceAdded{.usbSid = true, .count = devices.size()};
            devices.push_back(edit); // the app gives it an id
        } else {
            for (UsbSidDeviceSettings& device : devices) {
                if (device.id == edit.id) {
                    device = edit;
                }
            }
        }
        commands.usbSidDevices = std::move(devices);
        // A measurement is this dialog's: it doesn't run on behind it.
        commands.cancelUsbSidCalibration = saved != nullptr && saved->calibrating;
        usbSidEdit_.reset();
        ImGui::CloseCurrentPopup();
    }
    itemTooltip(usbSidEditIsNew_ ? "Adds the device to the list, not ticked yet."
                                 : "Keeps the changes. Other sockets with a chip make flipSID "
                                   "open the unit again.");
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        commands.cancelUsbSidCalibration = saved != nullptr && saved->calibrating;
        usbSidEdit_.reset();
        ImGui::CloseCurrentPopup();
    }
    itemTooltip("Closes this without changing the device (Esc).");
    ImGui::EndPopup();
}

void MainWindow::drawMixerRow(const OutputView& output, std::size_t index, Commands& commands)
{
    const MixerSettings& settings = output.mixers[index];
    const bool isSelected = settings.id == deviceSelected_;
    bool active = settings.active;
    if (ImGui::Checkbox("##active", &active)) {
        std::vector<MixerSettings> mixers = mixersOf(output);
        mixers[index].active = active;
        commands.mixers = std::move(mixers);
    }
    itemTooltip(active ? "The channel fades with flipSID's fade-outs. Click to leave the mixer alone."
                       : "Click to fade this mixer's channel with flipSID's fade-outs.");
    ImGui::SameLine();
    ImGui::TextUnformatted(nameOf(settings));
    ImGui::Indent();
    const MixerKindInfo& kind = mixerKindOf(settings.kind);
    char facts[320];
    char level[48];
    if (settings.levelDb) {
        std::snprintf(level, sizeof(level), "back to %.1f dB", static_cast<double>(*settings.levelDb));
    } else {
        std::snprintf(level, sizeof(level), "back to its own level");
    }
    std::snprintf(facts, sizeof(facts), "%s, %s:%u, channel %u, %s", kind.label, settings.host.c_str(),
                  static_cast<unsigned>(settings.port != 0 ? settings.port : kind.port), settings.channel, level);
    textIn(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), facts);
    for (const OutputView::MixerTest& test : output.mixerTests) {
        if (test.id == settings.id) {
            textIn(test.ok ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled) : widgets::errorColor(), test.text);
        }
    }
    if (ImGui::SmallButton("Edit") || (isSelected && deviceEditAsked_)) {
        mixerEdit_ = settings;
        mixerEditIsNew_ = false;
        mixerEditOpen_ = true;
    }
    itemTooltip("Change the mixer's name, kind, address, channel and level.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Test")) {
        commands.testMixer = settings.id;
    }
    itemTooltip("Reads the channel's fader level from the mixer. Doesn't move the fader.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Remove") || (isSelected && deviceRemoveAsked_)) {
        ImGui::OpenPopup("##removeDevice");
    }
    itemTooltip("Remove the mixer from flipSID (after asking).");
    if (drawRemovePopup(nameOf(settings))) {
        const std::size_t before = output.ultimateDevices.size() + output.usbSidDevices.size();
        const auto next = rowAfterRemove(before + output.mixers.size(), before + index);
        deviceSelected_ = next ? deviceIdAt(output, *next) : std::string();
        std::vector<MixerSettings> mixers = mixersOf(output);
        mixers.erase(mixers.begin() + static_cast<std::ptrdiff_t>(index));
        commands.mixers = std::move(mixers);
    }
    // The entry's buttons above, the channel's controls below (user request 2026-10-30).
    ImGui::Separator();
    // The channel as the mixer has it (read every 0.5 s): its fader, which moves with a
    // fade, and its mute. Manual control gives the fader to the user; the mute is always
    // theirs (user design 2026-10-28).
    const OutputView::MixerState* state = nullptr;
    for (const OutputView::MixerState& s : output.mixerStates) {
        if (s.id == settings.id) {
            state = &s;
        }
    }
    const bool reachable = settings.active && state != nullptr && state->reachable;
    // The Output panel's "Fade out" here too, the same setting: the mixer's automatic fades
    // follow it, so it's where they're set up (user decision 2026-10-30).
    bool songFade = output.fadeOut;
    if (ImGui::Checkbox("Fade out songs##songFade", &songFade)) {
        commands.fadeOut = songFade;
    }
    itemTooltip("The same setting as the Output panel's Fade out: flipSID's own audio and the mixers "
                "in automatic control fade at a tune's end and before a change you ask for. The times "
                "are in Settings > Playback.");
    if (!output.fadeOut && !settings.manual) {
        const char* off = "Song fade-out disabled";
        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(off).x) {
            ImGui::NewLine();
        }
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, themeColor(Color::Warning));
        if (ImGui::Selectable(off, false, ImGuiSelectableFlags_None, ImGui::CalcTextSize(off))) {
            commands.fadeOut = true;
        }
        ImGui::PopStyleColor();
        itemTooltip("Songs end and change at full level: neither flipSID's audio nor this mixer's "
                    "channel fades. Click to turn Fade out on.");
    }
    bool manual = settings.manual;
    if (ImGui::Checkbox("Manual control", &manual)) {
        std::vector<MixerSettings> mixers = mixersOf(output);
        mixers[index].manual = manual;
        commands.mixers = std::move(mixers);
    }
    itemTooltip(manual ? "You set the fader, here or on the mixer, and the tunes' fade-outs don't move it "
                         "(Fade out still does). Click to let flipSID fade it with the tunes again."
                       : "flipSID fades the fader with the tunes and puts it back for the next song. Click "
                         "to set it yourself instead.");
    if (manual) {
        // So a song's end that doesn't fade the real chips isn't a surprise (user request
        // 2026-10-30).
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(themeColor(Color::Warning), "Automatic song fade-out disabled");
    }
    // Mute and Fade out / Fade in go after the fader, as tall as it and its scale, when the
    // panel has room for them and a fader whose marks still read; else after Manual control.
    // Fixed widths, so the fader doesn't shift as their labels change.
    const ImGuiStyle& style = ImGui::GetStyle();
    const auto widest = [&](const char* a, const char* b) {
        return std::max(ImGui::CalcTextSize(a).x, ImGui::CalcTextSize(b).x) + style.FramePadding.x * 2.0f;
    };
    const float muteWidth = widest("Muted", "Mute");
    const float fadeWidth = widest("Fade out", "Fade in");
    const float buttonsWidth = muteWidth + fadeWidth + style.ItemSpacing.x * 2.0f;
    const float faderMax = ImGui::GetFontSize() * 24.0f;
    const bool buttonsBeside = ImGui::GetContentRegionAvail().x - buttonsWidth >= ImGui::GetFontSize() * 10.0f;
    const bool muted = state != nullptr && state->muted && *state->muted;
    const bool fadedOut = state != nullptr && state->userFadedOut;
    const auto drawButtons = [&](float height) {
        ImGui::BeginDisabled(!reachable);
        if (muted) {
            ImGui::PushStyleColor(ImGuiCol_Text, widgets::errorColor());
        }
        if (ImGui::Button(muted ? "Muted###mute" : "Mute###mute", {muteWidth, height})) {
            commands.mixerMuted = Commands::MixerMuted{settings.id, !muted};
        }
        if (muted) {
            ImGui::PopStyleColor();
        }
        ImGui::EndDisabled();
        itemTooltip(muted ? "The channel is muted on the mixer. Click to unmute it."
                          : "Mute the channel on the mixer. flipSID never mutes or unmutes it by itself.");
        // The user's fade (user request 2026-10-30): it turns at once, so a click mid-fade
        // goes back from where the fader is, and Fade in stops at the level Fade out left.
        ImGui::SameLine();
        ImGui::BeginDisabled(!reachable);
        if (ImGui::Button(fadedOut ? "Fade in###userFade" : "Fade out###userFade", {fadeWidth, height})) {
            commands.mixerUserFade = Commands::MixerUserFade{settings.id, !fadedOut};
        }
        ImGui::EndDisabled();
        itemTooltip(fadedOut ? "Fade the channel back up to where it was before Fade out, over the fade-out "
                               "time. Click again while it fades to turn back."
                             : "Fade the channel down to nothing over the fade-out time; Fade in then brings it "
                               "back to this level. Until then the tunes' fades leave it alone.");
    };
    if (!buttonsBeside) {
        if (!manual) {
            ImGui::SameLine(); // with manual control, the note above takes the room
        }
        drawButtons(0.0f);
    }
    float fader = state != nullptr && state->faderDb ? mixer::xairDbToFader(*state->faderDb) : 0.0f;
    char faderText[48];
    if (state != nullptr && state->faderDb && std::isinf(*state->faderDb)) {
        std::snprintf(faderText, sizeof(faderText), "-inf dB%s", state->fading ? ", fading" : "");
    } else if (state != nullptr && state->faderDb) {
        std::snprintf(faderText, sizeof(faderText), "%.1f dB%s", static_cast<double>(*state->faderDb),
                      state->fading ? ", fading" : "");
    } else {
        std::snprintf(faderText, sizeof(faderText), "%s", settings.active ? "not answering" : "off");
    }
    ImGui::BeginDisabled(!(manual && reachable));
    // As wide as the panel lets it be: the scale's marks need room.
    ImGui::SetNextItemWidth(
        std::min(ImGui::GetContentRegionAvail().x - (buttonsBeside ? buttonsWidth : 0.0f), faderMax));
    const bool aboveZero = state != nullptr && state->faderDb && *state->faderDb > 0.05f;
    if (aboveZero) {
        ImGui::PushStyleColor(ImGuiCol_Text, widgets::errorColor());
    }
    bool moved = false;
    {
        const widgets::ScopedVolumeColors volumeColors; // the theme's, as the volume sliders
        moved = ImGui::SliderFloat("##fader", &fader, 0.0f, 1.0f, faderText, ImGuiSliderFlags_NoRoundToFormat);
    }
    if (moved) {
        commands.mixerFader = Commands::MixerFader{settings.id, mixer::xairFaderToDb(fader)};
    }
    if (aboveZero) {
        ImGui::PopStyleColor();
    }
    ImGui::EndDisabled();
    drawFaderScale(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (settings.active) {
        commands.mixerMetersShown = true;
        if (state != nullptr) {
            drawFaderMeter(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), state->inDb, state->outDb);
        }
    }
    std::string faderTip = !reachable ? "The mixer doesn't answer: is it on, at this address, on this network?"
                           : manual   ? "The channel's fader on the mixer. Ctrl+click (Cmd+click) to type a value."
                                      : "The channel's fader on the mixer, moving with flipSID's fades. Tick "
                                        "Manual control to set it here.";
    if (reachable && settings.active) {
        faderTip += "\n\nThe bar along its top is the channel's level on the same scale, in dBFS: dimmed "
                    "going in, bright after the fader and Mute.";
        if (state != nullptr && state->inDb && state->outDb) {
            const auto dbfs = [](float db) {
                char text[24];
                std::snprintf(text, sizeof(text), std::isinf(db) ? "nothing" : "%.1f dBFS", static_cast<double>(db));
                return std::string(text);
            };
            faderTip += " Now " + dbfs(*state->inDb) + " in, " + dbfs(*state->outDb) + " out.";
        }
    }
    itemTooltip(faderTip.c_str());
    // Disabled, the fader takes no clicks: one says why, and offers the way to move it
    // (user request 2026-10-30).
    if (reachable && !manual && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        ImGui::OpenPopup("##manualNeeded");
    }
    if (ImGui::BeginPopup("##manualNeeded")) {
        ImGui::TextUnformatted("flipSID moves this fader with the tunes' fades.\nTurn on Manual control to "
                               "move it yourself.");
        if (ImGui::Button("Turn on Manual control")) {
            std::vector<MixerSettings> mixers = mixersOf(output);
            mixers[index].manual = true;
            commands.mixers = std::move(mixers);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (buttonsBeside) {
        ImGui::SameLine();
        drawButtons(ImGui::GetFrameHeight() + faderScaleHeight());
    } else {
        ImGui::Dummy({0.0f, faderScaleHeight() - style.ItemSpacing.y});
    }
    ImGui::Unindent();
}

void MainWindow::drawMixerEditor(const OutputView& output, Commands& commands)
{
    constexpr const char* popup = "Mixer";
    if (mixerEditOpen_ && mixerEdit_) {
        copyText(mixerName_, mixerEdit_->name);
        copyText(mixerHost_, mixerEdit_->host);
        mixerLevelFixed_ = mixerEdit_->levelDb.has_value();
        ImGui::OpenPopup(popup);
        mixerEditOpen_ = false;
    }
    if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    if (!mixerEdit_) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    MixerSettings& edit = *mixerEdit_;
    const float field = ImGui::GetFontSize() * 18.0f;
    if (beginDetailsTable("mixerEdit")) {
        rowLabel("Name", true);
        ImGui::SetNextItemWidth(field);
        ImGui::InputTextWithHint("##name", "e.g. FOH", mixerName_.data(), mixerName_.size());
        rowLabel("Mixer", true);
        ImGui::SetNextItemWidth(field);
        const MixerKindInfo& current = mixerKindOf(edit.kind);
        if (ImGui::BeginCombo("##kind", current.label)) {
            for (const MixerKindInfo& kind : mixerKinds) {
                if (ImGui::Selectable(kind.label, &kind == &current)) {
                    edit.kind = kind.name;
                }
            }
            ImGui::EndCombo();
        }
        itemTooltip("Behringer X Air (XR12, XR16, XR18, MR18), over OSC.");
        rowLabel("Address", true);
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(field);
        ImGui::InputTextWithHint("##host", "IP address or name, e.g. 192.168.1.20", mixerHost_.data(),
                                 mixerHost_.size());
        itemTooltip("The mixer's address on the network.");
        rowLabel("Port", true);
        int port = edit.port;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        if (ImGui::InputInt("##port", &port, 0, 0)) {
            edit.port = static_cast<std::uint16_t>(std::clamp(port, 0, 65535));
        }
        ImGui::SameLine();
        textDim(edit.port == 0 ? "0: the mixer's own (" + std::to_string(mixerKindOf(edit.kind).port) + ")"
                               : std::string());
        itemTooltip("0 uses the X Air's own port, 10024.");
        rowLabel("Channel", true);
        int channel = static_cast<int>(edit.channel);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        if (ImGui::InputInt("##channel", &channel, 1, 4)) {
            edit.channel = static_cast<std::uint32_t>(std::clamp(channel, 1, 256));
        }
        itemTooltip("The input channel the SID's sound comes in on, numbered as on the mixer.");
        rowLabel("Back to", true);
        ImGui::Checkbox("A fixed level", &mixerLevelFixed_);
        itemTooltip("Off: before each fade flipSID reads the fader's level from the mixer and "
                    "puts it back there when the next song starts, so your own setting stays. "
                    "On: the fader goes back to this level.");
        if (mixerLevelFixed_) {
            ImGui::SameLine();
            float level = edit.levelDb.value_or(0.0f);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
            if (ImGui::InputFloat("dB##level", &level, 0.5f, 3.0f, "%.1f")) {
                edit.levelDb = std::clamp(level, -90.0f, 10.0f);
            }
        }
        ImGui::EndTable();
    }
    const std::string host = trimmed(mixerHost_.data());
    ImGui::BeginDisabled(host.empty());
    if (ImGui::Button(mixerEditIsNew_ ? "Add" : "Save")) {
        edit.name = trimmed(mixerName_.data());
        edit.host = host;
        if (!mixerLevelFixed_) {
            edit.levelDb.reset();
        } else if (!edit.levelDb) {
            edit.levelDb = 0.0f;
        }
        std::vector<MixerSettings> mixers = mixersOf(output);
        if (mixerEditIsNew_) {
            deviceAdded_ = DeviceAdded{.mixer = true, .count = mixers.size()};
            mixers.push_back(edit); // the app gives it an id
        } else {
            for (MixerSettings& mixer : mixers) {
                if (mixer.id == edit.id) {
                    mixer = edit;
                }
            }
        }
        commands.mixers = std::move(mixers);
        mixerEdit_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        mixerEdit_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void MainWindow::drawUltimateEditor(const OutputView& output, Commands& commands)
{
    constexpr const char* popup = "Ultimate device";
    if (ultimateEditOpen_ && ultimateEdit_) {
        copyText(ultimateName_, ultimateEdit_->name);
        copyText(ultimateHost_, ultimateEdit_->host);
        copyText(ultimatePassword_, ultimateEdit_->password);
        ImGui::OpenPopup(popup);
        ultimateEditOpen_ = false;
    }
    if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    if (!ultimateEdit_) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    UltimateDeviceSettings& edit = *ultimateEdit_;
    const float field = ImGui::GetFontSize() * 18.0f;
    if (beginDetailsTable("ultimateEdit")) {
        rowLabel("Name", true);
        ImGui::SetNextItemWidth(field);
        ImGui::InputTextWithHint("##name", "e.g. Party C64", ultimateName_.data(), ultimateName_.size());
        rowLabel("Address", true);
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(field);
        ImGui::InputTextWithHint("##host", "IP address or name, e.g. 192.168.1.64",
                                 ultimateHost_.data(), ultimateHost_.size());
        itemTooltip("The device's address on the network: an IP address or a name, optionally "
                    "with :port (80 by default).");
        rowLabel("Password", true);
        ImGui::SetNextItemWidth(field);
        ImGui::InputTextWithHint("##password", "none", ultimatePassword_.data(),
                                 ultimatePassword_.size(), ImGuiInputTextFlags_Password);
        itemTooltip("The network password set on the device (firmware 3.12 and later), if "
                    "any. Kept in flipSID's settings file, readable only by you.");
        rowLabel("Start delay", true);
        int delay = static_cast<int>(edit.startDelayMs);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        if (ImGui::InputInt("ms##delay", &delay, 10, 100)) {
            edit.startDelayMs = static_cast<std::uint32_t>(
                std::clamp(delay, 0, static_cast<int>(maxUltimateStartDelayMs)));
        }
        itemTooltip("How long flipSID waits after the device has taken the tune before it "
                    "starts its own playback, so both start together.");
        // In the combos' order.
        constexpr std::array<UltimateQuit, 3> choices{UltimateQuit::Ask, UltimateQuit::Reset,
                                                      UltimateQuit::KeepPlaying};
        const char* choiceNames[] = {"Ask", "Stop: reset the machine", "Keep playing"};
        const auto choiceCombo = [&](const char* id, UltimateQuit& value) {
            int at = static_cast<int>(std::find(choices.begin(), choices.end(), value) -
                                      choices.begin());
            ImGui::SetNextItemWidth(field);
            if (ImGui::Combo(id, &at, choiceNames, static_cast<int>(choices.size()))) {
                value = choices[static_cast<std::size_t>(at)];
            }
        };
        rowLabel("On quit", true);
        choiceCombo("##quit", edit.onQuit);
        itemTooltip("What happens to the tune playing on this device when flipSID quits. "
                    "Ask: flipSID asks when it quits.");
        rowLabel("On disconnect", true);
        choiceCombo("##disconnect", edit.onDisconnect);
        itemTooltip("What happens to the tune playing on this device when flipSID lets go "
                    "of it: it's turned off here, given another address or removed. Ask: "
                    "flipSID asks then.");
        ImGui::EndTable();
    }
    const std::string host = trimmed(ultimateHost_.data());
    ImGui::BeginDisabled(host.empty());
    if (ImGui::Button(ultimateEditIsNew_ ? "Add" : "Save")) {
        edit.name = trimmed(ultimateName_.data());
        edit.host = host;
        edit.password = ultimatePassword_.data();
        std::vector<UltimateDeviceSettings> devices = devicesOf(output);
        if (ultimateEditIsNew_) {
            deviceAdded_ = DeviceAdded{.count = devices.size()};
            devices.push_back(edit); // the app gives it an id
        } else {
            for (UltimateDeviceSettings& device : devices) {
                if (device.id == edit.id) {
                    device = edit;
                }
            }
        }
        commands.ultimateDevices = std::move(devices);
        ultimateEdit_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ultimateEdit_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void MainWindow::drawUltimateQuestion(const OutputView& output, Commands& commands)
{
    constexpr const char* popup = "Ultimate devices";
    const OutputView::UltimateQuestion* question = output.ultimateQuestion;
    // Not over another popup (the device editor, say): opening it at the root would close
    // that one. It waits until that one is closed.
    if (question != nullptr && !ImGui::IsPopupOpen(popup) &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        ImGui::OpenPopup(popup);
        ultimateRemember_ = false; // each question starts unticked
    }
    if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    if (question == nullptr) {
        ImGui::CloseCurrentPopup(); // answered, or nothing to ask any more
        ImGui::EndPopup();
        return;
    }
    const auto answer = [&](UltimateAnswer a) {
        commands.ultimateAnswer = a;
        commands.ultimateRemember = ultimateRemember_ && a != UltimateAnswer::Cancel;
        ImGui::CloseCurrentPopup();
    };
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
    ImGui::Text("%s may be playing a tune from flipSID.", question->names.c_str());
    ImGui::TextUnformatted(question->quit ? "What should happen to it when flipSID quits?"
                                          : "What should happen to it when flipSID lets go "
                                            "of the device?");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::Checkbox("Remember this choice", &ultimateRemember_);
    itemTooltip(question->quit ? "Saves it as the devices' On quit, so flipSID doesn't ask "
                                 "again. The device's Edit can change it back to Ask."
                               : "Saves it as the devices' On disconnect, so flipSID doesn't "
                                 "ask again. The device's Edit can change it back to Ask.");
    ImGui::Spacing();
    if (ImGui::Button("Stop it")) {
        answer(UltimateAnswer::Stop);
    }
    itemTooltip("Resets the machine, which stops the tune.");
    ImGui::SameLine();
    if (ImGui::Button("Keep playing")) {
        answer(UltimateAnswer::KeepPlaying);
    }
    itemTooltip("Leaves the tune playing on the machine.");
    ImGui::SameLine();
    if (ImGui::Button(question->quit ? "Don't quit" : "Cancel") ||
        ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        answer(UltimateAnswer::Cancel);
    }
    itemTooltip(question->quit ? "flipSID keeps running." : "The device stays as it was.");
    ImGui::EndPopup();
}

} // namespace flipsid::ui
