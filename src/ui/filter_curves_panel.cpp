// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/filter_curves_panel.h>

#include "widgets.h"

#include <flipsid/engines/filter_curves.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/theme.h>

#include <imgui.h>
#include <implot.h>
#include <implot_internal.h> // ImPlot::GetItem(): whether a legend entry is shown

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace flipsid::ui {

using widgets::itemTooltip;
using widgets::textDim;

namespace {

// The cutoff graphs' axes: FC's full range, and the gnuplot's 170 Hz to 24 kHz with some
// room below for the 8580s and the lowest presets.
constexpr double minHz = 100.0;
constexpr double maxHz = 24000.0;
// The response graph's: the audible range, and from deep stop to resonance's peak.
constexpr double responseMinHz = 20.0;
constexpr double responseMaxHz = 20000.0;
constexpr double responseMinDb = -48.0;
constexpr double responseMaxDb = 18.0;

// FC 0, 4, ... 2044 and 2047: every curve's detail at a fraction of 2048 points' cost.
constexpr int fcSamples = 513;

struct Curve {
    std::array<double, fcSamples> fc{};
    std::array<double, fcSamples> hz{};
};

template <typename HzAt>
Curve sampled(HzAt hzAt)
{
    Curve curve;
    for (int i = 0; i < fcSamples; ++i) {
        const unsigned fc = std::min(static_cast<unsigned>(i) * 4u, 2047u);
        curve.fc[static_cast<std::size_t>(i)] = fc;
        curve.hz[static_cast<std::size_t>(i)] = hzAt(fc);
    }
    return curve;
}

// What a Lankila profile's model plays, and for a 6581 what its values were fitted with.
Curve playedCurve(const LankilaSettings& settings, ChipModel model)
{
    if (model == ChipModel::Mos8580) {
        return sampled([&](unsigned fc) { return lankilaCutoffHz(settings.mos8580, fc); });
    }
    return sampled([&](unsigned fc) { return lankilaCutoffHz(settings.mos6581, fc); });
}

Curve fittedCurve(const Lankila6581& values)
{
    return sampled([&](unsigned fc) { return lankilaFittedCutoffHz(values, fc); });
}

// The chip a preset was fitted to, if it was measured.
const MeasuredCurve* fittedChip(ChipModel model, LankilaPreset preset)
{
    if (preset == LankilaPreset::Custom) {
        return nullptr;
    }
    const std::string_view key = lankilaPresetKey(model, preset);
    for (const MeasuredCurve& curve : measuredCurves()) {
        if (curve.model == model && curve.presetKey == key) {
            return &curve;
        }
    }
    return nullptr;
}

const LankilaSettings* lankilaOf(const Profile* profile)
{
    return profile != nullptr ? std::get_if<LankilaSettings>(&profile->sound.values) : nullptr;
}

LankilaPreset presetOf(const LankilaSettings& settings, ChipModel model)
{
    return model == ChipModel::Mos8580 ? settings.preset8580 : settings.preset6581;
}

std::string measuredLabel(const MeasuredCurve& curve)
{
    if (curve.reference) {
        return std::string(curve.chip);
    }
    return std::string(curve.chip) + ", " + std::string(curve.measuredBy);
}

// A measured curve as a line, its points as the file has them.
void plotMeasured(const char* label, const MeasuredCurve& curve, const ImPlotSpec& spec)
{
    std::vector<double> fc(curve.points.size());
    std::vector<double> hz(curve.points.size());
    for (std::size_t i = 0; i < curve.points.size(); ++i) {
        fc[i] = curve.points[i].fc;
        hz[i] = curve.points[i].hz;
    }
    ImPlot::PlotLine(label, fc.data(), hz.data(), static_cast<int>(fc.size()), spec);
}

void plotCurve(const char* label, const Curve& curve, const ImPlotSpec& spec)
{
    ImPlot::PlotLine(label, curve.fc.data(), curve.hz.data(), fcSamples, spec);
}

ImVec4 withAlpha(ImVec4 color, float alpha)
{
    color.w *= alpha;
    return color;
}

// The engine's curves (the theme's text colour by default), so they stand out from the
// chips' many.
ImVec4 profileColor()
{
    return themeColor(Color::CurveProfile);
}

// The inline graph's one chip.
ImVec4 chipColor()
{
    return themeColor(Color::CurveChip);
}

ImVec4 otherChipColor()
{
    return themeColor(Color::CurveOther);
}

ImVec4 markerColor()
{
    return themeColor(Color::CurveMarker);
}

void setupCutoffAxes(ImPlotAxisFlags flags)
{
    ImPlot::SetupAxes("FC", "Cutoff", flags, flags);
    ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
    ImPlot::SetupAxisLimits(ImAxis_X1, 0.0, 2047.0, ImPlotCond_Once);
    ImPlot::SetupAxisLimits(ImAxis_Y1, minHz, maxHz, ImPlotCond_Once);
    ImPlot::SetupAxisLimitsConstraints(ImAxis_X1, 0.0, 2047.0);
    ImPlot::SetupAxisLimitsConstraints(ImAxis_Y1, 20.0, 100000.0);
    ImPlot::SetupAxisFormat(ImAxis_Y1, [](double value, char* buffer, int size, void*) {
        return std::snprintf(buffer, static_cast<std::size_t>(size), "%s",
                             cutoffText(value).c_str());
    });
}

// A hovered cutoff graph's read-out: the FC under the mouse and each named curve's cutoff
// there.
struct ReadOut {
    std::string name;
    double hz;
};

void cutoffTooltip(double fc, const std::vector<ReadOut>& lines)
{
    if (!widgets::beginTooltip()) {
        return;
    }
    ImGui::Text("FC %.0f", fc);
    for (const ReadOut& line : lines) {
        ImGui::TextUnformatted((line.name + ": " + cutoffText(line.hz)).c_str());
    }
    widgets::endTooltip();
}

// Whether a plotted item is shown (its legend entry not clicked off).
bool shown(const char* label)
{
    const ImPlotItem* item = ImPlot::GetItem(label);
    return item == nullptr || item->Show;
}

// The profile's curves, named for what they are (#408: "Fitted / Plays" didn't read).
// Legend entries are ImPlot item ids, so the same string goes everywhere.
constexpr const char* playsLabel = "Plays (quiet signals)";
constexpr const char* fittedLabel = "Fitted to the chip";
constexpr const char* measuredChipLabel = "Measured chip";

// One line on a curve when its legend entry is hovered; the help popup has the whole story.
void legendTooltips(bool is6581, bool withFitted)
{
    const char* text = nullptr;
    if (ImPlot::IsLegendEntryHovered(playsLabel)) {
        text = "Where the engine cuts off with these values, for quiet signals: louder ones "
               "through the 6581's filter raise it. The read-out under Cutoff says the same.";
    } else if (is6581 && withFitted && ImPlot::IsLegendEntryHovered(fittedLabel)) {
        text = "The curve these values draw through the plain formula the community fitted the "
               "presets to the measured chips with. The engine plays about 0.71 times it at "
               "attenuation 0.5 (the square root of the attenuation).";
    } else if (ImPlot::IsLegendEntryHovered(measuredChipLabel)) {
        text = "The real chip this preset was fitted to, as measured in 2008-2009; the "
               "Fitted curve follows it.";
    }
    if (text != nullptr && widgets::beginTooltip()) {
        ImGui::TextUnformatted(text);
        widgets::endTooltip();
    }
}

} // namespace

void drawFilterCurvesHelp()
{
    if (ImGui::SmallButton("?")) {
        ImGui::OpenPopup("##filterCurvesHelp");
    }
    itemTooltip("What the curves mean, and why Plays runs below Fitted.");
    if (ImGui::BeginPopup("##filterCurvesHelp")) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
        ImGui::TextUnformatted("The curves");
        ImGui::Separator();
        ImGui::Bullet();
        ImGui::TextUnformatted(
            "Plays (quiet signals): where the engine's filter cuts off at each FC with the "
            "profile's values, for quiet signals. This is what you hear. On the 6581, louder "
            "signals through the filter raise the cutoff, as on the real chip.");
        ImGui::Bullet();
        ImGui::TextUnformatted(
            "Fitted to the chip (6581): the same values through the plain formula the "
            "community fitted the presets to the measured chips with, 1 / (2 pi R C). It "
            "follows the measured chip; the engine doesn't play it as such.");
        ImGui::Bullet();
        ImGui::TextUnformatted(
            "Measured chip: the real chip the preset was fitted to, measured in 2008-2009 "
            "for resid-fp.");
        ImGui::Spacing();
        ImGui::TextUnformatted("Why Plays runs below Fitted");
        ImGui::Separator();
        ImGui::TextUnformatted(
            "The 6581 filter loop scales its feedback by the Attenuation value, which moves "
            "the cutoff by its square root: at the presets' 0.5 the engine cuts at about 0.71 "
            "times the fitted curve for quiet signals, and loud passages bring the middle FC "
            "range close to the chip's. The presets were fitted without that factor. This is "
            "the sound the presets were approved with, so it stays as it is.");
        ImGui::Spacing();
        ImGui::TextUnformatted(
            "Attenuation 1 makes Plays meet Fitted, but it also halves the resonance's Q "
            "(0.71 at 0.5, 0.5 at 1), so it isn't simply \"as measured\": a preset that "
            "matches its chip 1:1 needs a fit of its own.");
        ImGui::PopTextWrapPos();
        ImGui::EndPopup();
    }
}

void drawLankilaCutoffGraph(const Profile& profile, float height)
{
    const LankilaSettings* settings = lankilaOf(&profile);
    if (settings == nullptr) {
        return;
    }
    const ChipModel model = profile.model;
    const bool is6581 = model != ChipModel::Mos8580;
    const Curve played = playedCurve(*settings, model);
    const MeasuredCurve* chip = fittedChip(model, presetOf(*settings, model));

    // Locked axes: the wheel scrolls the panel, not the graph.
    constexpr ImPlotFlags flags = ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect |
                                  ImPlotFlags_NoMouseText | ImPlotFlags_NoTitle;
    if (!ImPlot::BeginPlot("##lankilaCutoff", ImVec2(-1.0f, height), flags)) {
        return;
    }
    setupCutoffAxes(ImPlotAxisFlags_Lock | ImPlotAxisFlags_NoLabel);
    // Bottom right: high FC and low Hz, where no curve goes.
    ImPlot::SetupLegend(ImPlotLocation_SouthEast, ImPlotLegendFlags_NoButtons);

    std::vector<ReadOut> lines;
    const double fc = std::clamp(std::round(ImPlot::GetPlotMousePos().x), 0.0, 2047.0);
    const auto fcIndex = static_cast<unsigned>(fc);
    if (chip != nullptr) {
        plotMeasured(measuredChipLabel, *chip, ImPlotSpec(ImPlotProp_LineColor, ImGui::GetColorU32(chipColor()),
                                                          ImPlotProp_LineWeight, 1.5f));
        if (const auto hz = measuredHzAt(chip->points, fc)) {
            lines.push_back({measuredChipLabel, *hz});
        }
    }
    if (is6581) {
        plotCurve(fittedLabel, fittedCurve(settings->mos6581),
                  ImPlotSpec(ImPlotProp_LineColor, ImGui::GetColorU32(withAlpha(profileColor(), 0.45f)),
                             ImPlotProp_LineWeight, 1.5f));
        lines.push_back({fittedLabel, lankilaFittedCutoffHz(settings->mos6581, fcIndex)});
    }
    plotCurve(playsLabel, played,
              ImPlotSpec(ImPlotProp_LineColor, ImGui::GetColorU32(profileColor()),
                         ImPlotProp_LineWeight, 2.5f));
    lines.push_back({playsLabel, is6581 ? lankilaCutoffHz(settings->mos6581, fcIndex)
                                        : lankilaCutoffHz(settings->mos8580, fcIndex)});
    legendTooltips(is6581, true);
    if (ImPlot::IsPlotHovered() && !ImPlot::IsLegendEntryHovered(playsLabel) &&
        !ImPlot::IsLegendEntryHovered(fittedLabel) && !ImPlot::IsLegendEntryHovered(measuredChipLabel)) {
        cutoffTooltip(fc, lines);
    }
    ImPlot::EndPlot();
}

void FilterCurvesPanel::draw(bool* open, const Profile* profile)
{
    const float font = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(font * 52.0f, font * 44.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(filterCurvesPanelName, open)) {
        ImGui::End();
        return;
    }
    // Follows the edited profile's chip when it changes, and stays on a model picked here
    // until then.
    if (profile != nullptr && profile->model != followedModel_) {
        followedModel_ = profile->model;
        model_ = profile->model;
    }
    const bool is6581 = model_ != ChipModel::Mos8580;
    const LankilaSettings* lankila = lankilaOf(profile);
    // Only comparable curves together: the profile's only on its own chip's graph.
    const bool profileCurves = lankila != nullptr && profile->model == model_;

    // The chip, and what to show.
    {
        if (ImGui::RadioButton("6581", is6581)) {
            model_ = ChipModel::Mos6581;
        }
        itemTooltip("The 6581's curves: the measured chips, and the profile's when it's a 6581 "
                    "one.");
        ImGui::SameLine();
        if (ImGui::RadioButton("8580", !is6581)) {
            model_ = ChipModel::Mos8580;
        }
        itemTooltip("The 8580's curves: the measured chips, and the profile's when it's an 8580 "
                    "one.");
        ImGui::SameLine();
        ImGui::Checkbox("Measured chips", &showMeasured_);
        itemTooltip("Real chips' cutoff curves, measured by the C64 community in 2008-2009 for "
                    "resid-fp: the curves Lankila's presets were fitted to. Click a name in "
                    "the legend to hide or show it.",
                    "sidplay-residfp SVN, trunk/fc-curves (Alankila, Grue, KruLLo, Lord "
                    "Nightmare, Nata, Trurl, ZrX).");
        ImGui::SameLine();
        ImGui::Checkbox("reSID 0.16", &showReferences_);
        itemTooltip("The curve classic reSID 0.16 used for this chip, which the measurements "
                    "were first compared with.",
                    "fc-curves/resid/: reSID's f0_points.");
        if (is6581) {
            ImGui::SameLine();
            ImGui::Checkbox("Fitted", &showFitted_);
            itemTooltip("The profile's values through the plain formula the presets were fitted "
                        "to the chips with (\"Fitted to the chip\" in the legend). The engine "
                        "plays sqrt(attenuation) times this (about 0.71 times at the presets' "
                        "0.5) for quiet signals; the ? explains.",
                        "1 / (2 pi x 470 pF x R), without the attenuation.");
            ImGui::SameLine();
            ImGui::Checkbox("Styles", &showStyles_);
            itemTooltip("The families of 6581 curves, named after the composers whose tunes "
                        "need them, where they cross 2 kHz.",
                        "fc-curves/render-all.gnuplot's labels.");
        }
        ImGui::SameLine();
        ImGui::Checkbox("Presets", &showPresets_);
        itemTooltip("Every Lankila preset for this chip, as the engine plays it, thin and grey "
                    "behind the rest: one legend entry for all of them.");
    }

    // The profile line, with the help beside it (the toolbar above fills the width).
    drawFilterCurvesHelp();
    ImGui::SameLine();
    if (profile == nullptr) {
        textDim("No profile to show.");
    } else if (lankila == nullptr) {
        textDim(profile->name + ": the engine's own curves are shown for Lankila profiles so "
                "far; reSIDfp's and reSID's come later.");
    } else if (!profileCurves) {
        textDim(profile->name + " is a " + std::string(modelKey(profile->model)) +
                " profile: its curves are on the " + std::string(modelKey(profile->model)) +
                " graph.");
    } else {
        textDim(profile->name + (profile->sound.filter ? "" : " (its filter is off)"));
    }

    // The cutoff against FC.
    const float available = ImGui::GetContentRegionAvail().y;
    const float cutoffHeight = std::max(font * 14.0f, available * 0.6f);
    if (ImPlot::BeginPlot("Cutoff##cutoff", ImVec2(-1.0f, cutoffHeight),
                          ImPlotFlags_NoTitle | ImPlotFlags_NoBoxSelect)) {
        setupCutoffAxes(ImPlotAxisFlags_None);
        ImPlot::SetupLegend(ImPlotLocation_East, ImPlotLegendFlags_Outside);
        const double fc = std::clamp(std::round(ImPlot::GetPlotMousePos().x), 0.0, 2047.0);
        const auto fcIndex = static_cast<unsigned>(fc);
        std::vector<ReadOut> lines;

        // The profile's curves draw last, over the chips', but head the legend: an item's
        // place in it is where it was first seen.
        const ImPlotSpec playsSpec(ImPlotProp_LineColor, ImGui::GetColorU32(profileColor()),
                                   ImPlotProp_LineWeight, 3.0f);
        const ImPlotSpec fittedSpec(ImPlotProp_LineColor,
                                    ImGui::GetColorU32(withAlpha(profileColor(), 0.45f)),
                                    ImPlotProp_LineWeight, 2.0f);
        const MeasuredCurve* chip =
            profileCurves ? fittedChip(model_, presetOf(*lankila, model_)) : nullptr;
        const ImPlotSpec chipSpec(ImPlotProp_LineColor, ImGui::GetColorU32(chipColor()),
                                  ImPlotProp_LineWeight, 2.0f);
        if (profileCurves) {
            ImPlot::PlotDummy(playsLabel, playsSpec);
            if (is6581 && showFitted_) {
                ImPlot::PlotDummy(fittedLabel, fittedSpec);
            }
        }

        if (showPresets_) {
            const ImPlotSpec spec(ImPlotProp_LineColor,
                                  ImGui::GetColorU32(withAlpha(otherChipColor(), 0.6f)),
                                  ImPlotProp_LineWeight, 1.0f);
            const auto plotPresets = [&](const auto& presets, const auto& cutoff) {
                for (const auto& preset : presets) {
                    plotCurve("Lankila presets",
                              sampled([&](unsigned at) { return cutoff(preset.values, at); }), spec);
                }
            };
            if (is6581) {
                plotPresets(lankilaPresets6581(),
                            [](const Lankila6581& v, unsigned at) { return lankilaCutoffHz(v, at); });
            } else {
                plotPresets(lankilaPresets8580(),
                            [](const Lankila8580& v, unsigned at) { return lankilaCutoffHz(v, at); });
            }
        }
        // The nearest measured curve to the mouse, on the log scale.
        const double mouseHz = ImPlot::GetPlotMousePos().y;
        std::optional<ReadOut> nearest;
        double nearestDistance = 0.0;
        int index = 0;
        for (const MeasuredCurve& curve : measuredCurves()) {
            ++index;
            if (curve.model != model_ || (curve.reference ? !showReferences_ : !showMeasured_)) {
                continue;
            }
            const std::string name =
                measuredLabel(curve) + (&curve == chip ? " (preset's chip)" : "");
            const std::string label = name + "##measured" + std::to_string(index);
            ImPlotSpec spec(ImPlotProp_LineWeight, 1.0f);
            if (&curve == chip) {
                spec = chipSpec; // the chip the profile's preset was fitted to
            } else if (curve.reference) {
                spec.LineColor = withAlpha(otherChipColor(), 0.9f);
                spec.Marker = ImPlotMarker_Circle;
                spec.MarkerSize = 2.5f;
            }
            plotMeasured(label.c_str(), curve, spec);
            if (!shown(label.c_str())) {
                continue;
            }
            if (const auto hz = measuredHzAt(curve.points, fc)) {
                const double distance = std::abs(std::log(*hz / std::max(mouseHz, 1.0)));
                if (!nearest || distance < nearestDistance) {
                    nearest = ReadOut{name + (curve.note.empty() ? "" : " (unreliable)"), *hz};
                    nearestDistance = distance;
                }
            }
        }
        if (is6581 && showStyles_) {
            ImPlot::PushStyleColor(ImPlotCol_InlayText, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            // Every other one a line lower, so that neighbours don't run into each other on
            // a narrow graph.
            float offset = 0.0f;
            for (const FilterStyleLabel& style : filterStyleLabels()) {
                ImPlot::PlotText(std::string(style.text).c_str(), style.fc, style.hz,
                                 ImVec2(0.0f, offset));
                offset = offset == 0.0f ? font * 1.2f : 0.0f;
            }
            ImPlot::PopStyleColor();
        }
        if (profileCurves) {
            if (is6581 && showFitted_) {
                plotCurve(fittedLabel, fittedCurve(lankila->mos6581), fittedSpec);
                if (shown(fittedLabel)) {
                    lines.push_back({fittedLabel, lankilaFittedCutoffHz(lankila->mos6581, fcIndex)});
                }
            }
            plotCurve(playsLabel, playedCurve(*lankila, model_), playsSpec);
            if (shown(playsLabel)) {
                lines.push_back({playsLabel, is6581 ? lankilaCutoffHz(lankila->mos6581, fcIndex)
                                                    : lankilaCutoffHz(lankila->mos8580, fcIndex)});
            }
            legendTooltips(is6581, showFitted_);
            // The response graph's FC, which can be dragged here too.
            if (ImPlot::DragLineX(0, &fc_, withAlpha(markerColor(), 0.8f),
                                  1.5f)) {
                fc_ = std::clamp(std::round(fc_), 0.0, 2047.0);
            }
        }
        if (nearest) {
            lines.push_back(*nearest);
        }
        if (ImPlot::IsPlotHovered()) {
            cutoffTooltip(fc, lines);
        }
        ImPlot::EndPlot();
    }

    // The frequency response at one filter state.
    ImGui::Spacing();
    if (!profileCurves) {
        textDim("The frequency response is drawn for a Lankila profile on its own chip's graph.");
        ImGui::End();
        return;
    }
    {
        int fc = static_cast<int>(fc_);
        ImGui::SetNextItemWidth(font * 14.0f);
        if (ImGui::SliderInt("FC", &fc, 0, 2047)) {
            fc_ = fc;
        }
        itemTooltip("The filter's cutoff register (11 bits), as a tune sets it. The vertical line "
                    "in the cutoff graph above is the same, and can be dragged.",
                    "$D415 bits 0-2 and $D416.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(font * 8.0f);
        ImGui::SliderInt("Resonance", &resonance_, 0, 15);
        itemTooltip("The resonance register: higher values make a peak at the cutoff.",
                    "$D417 bits 4-7.");
        ImGui::SameLine();
        ImGui::Checkbox("LP", &lowPass_);
        itemTooltip("Low-pass: the filter's output below the cutoff.", "$D418 bit 4.");
        ImGui::SameLine();
        ImGui::Checkbox("BP", &bandPass_);
        itemTooltip("Band-pass: around the cutoff.", "$D418 bit 5.");
        ImGui::SameLine();
        ImGui::Checkbox("HP", &highPass_);
        itemTooltip("High-pass: above the cutoff. The 6581's is the attenuation quieter than its "
                    "other outputs in resid-fp (-6 dB at 0.5).",
                    "$D418 bit 6.");
    }
    LankilaFilterState state;
    state.model = model_;
    state.mos6581 = lankila->mos6581;
    state.mos8580 = lankila->mos8580;
    state.fc = static_cast<unsigned>(fc_);
    state.resonance = static_cast<unsigned>(resonance_);
    state.mode = static_cast<std::uint8_t>((lowPass_ ? FilterLowPass : 0) |
                                           (bandPass_ ? FilterBandPass : 0) |
                                           (highPass_ ? FilterHighPass : 0));
    const double cutoff = is6581 ? lankilaCutoffHz(state.mos6581, state.fc)
                                 : lankilaCutoffHz(state.mos8580, state.fc);
    if (ImPlot::BeginPlot("Response##response", ImVec2(-1.0f, -1.0f),
                          ImPlotFlags_NoTitle | ImPlotFlags_NoBoxSelect | ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes("Frequency", "Gain (dB)");
        ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Log10);
        ImPlot::SetupAxisLimits(ImAxis_X1, responseMinHz, responseMaxHz, ImPlotCond_Once);
        ImPlot::SetupAxisLimits(ImAxis_Y1, responseMinDb, responseMaxDb, ImPlotCond_Once);
        ImPlot::SetupAxisLimitsConstraints(ImAxis_X1, 5.0, 100000.0);
        ImPlot::SetupAxisFormat(ImAxis_X1, [](double value, char* buffer, int size, void*) {
            return std::snprintf(buffer, static_cast<std::size_t>(size), "%s",
                                 cutoffText(value).c_str());
        });
        constexpr int points = 241;
        std::array<double, points> hz{};
        std::array<double, points> db{};
        for (int i = 0; i < points; ++i) {
            const auto at = static_cast<std::size_t>(i);
            hz[at] = responseMinHz * std::pow(responseMaxHz / responseMinHz,
                                              static_cast<double>(i) / (points - 1));
            db[at] = std::max(lankilaFilterGainDb(state, hz[at]), responseMinDb * 4.0);
        }
        ImPlot::PlotLine("Response", hz.data(), db.data(), points,
                         ImPlotSpec(ImPlotProp_LineColor, ImGui::GetColorU32(profileColor()),
                                    ImPlotProp_LineWeight, 2.5f));
        ImPlot::PlotInfLines("Cutoff", &cutoff, 1,
                             ImPlotSpec(ImPlotProp_LineColor,
                                        ImGui::GetColorU32(withAlpha(markerColor(), 0.8f))));
        ImPlot::TagX(cutoff, withAlpha(markerColor(), 0.8f), "%s",
                     cutoffText(cutoff).c_str());
        if (ImPlot::IsPlotHovered()) {
            const double mouseHz = std::clamp(ImPlot::GetPlotMousePos().x, 1.0, 100000.0);
            if (widgets::beginTooltip()) {
                ImGui::TextUnformatted(cutoffText(mouseHz).c_str());
                if (state.mode != 0) {
                    ImGui::Text("%+.1f dB", lankilaFilterGainDb(state, mouseHz));
                }
                widgets::endTooltip();
            }
        }
        ImPlot::EndPlot();
    }
    ImGui::End();
}

} // namespace flipsid::ui
