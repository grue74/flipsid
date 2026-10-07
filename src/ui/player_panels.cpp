// SPDX-License-Identifier: GPL-2.0-or-later
//
// The player's panels: Engine and Output, and Tune Info's rows for what plays
// (main_window.h). The transport is the top bar's (top_bar.cpp).

#include "widgets.h"

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/profiles/profile_store.h>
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
#include <utility>
#include <variant>
#include <vector>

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

// A full-width combo that shows `preview`. items() draws the list and returns whether the
// user picked something else; tooltip() the combo's own tooltip.
bool previewCombo(const char* id, std::string_view preview, const std::function<bool()>& items,
                  const std::function<std::string()>& tooltip,
                  ImGuiComboFlags flags = ImGuiComboFlags_None)
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool picked = false;
    if (ImGui::BeginCombo(id, std::string(preview).c_str(), flags)) {
        picked = items();
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%s", tooltip().c_str());
    }
    return picked;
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
            ImGui::SetItemTooltip("%s\n%s", p.about.data(), valuesLine(settings, p.values).c_str());
        }
        ImGui::Selectable("Custom", current == Preset::Custom, ImGuiSelectableFlags_Disabled);
        ImGui::SetItemTooltip("Made by changing this chip's settings under Advanced");
        return picked;
    };
    const auto tooltip = [&] {
        const ChipPreset* p = chipPreset(current);
        const std::string about = p != nullptr ? std::string(p->about)
                                               : std::string("Changed by hand under Advanced");
        return about + "\n" + currentValuesLine(settings, model) +
               "\n\nThe SOASC presets are fitted to the chips SOASC recorded HVSC with, one "
               "per revision.";
    };
    return previewCombo(id, presetName(current), items, tooltip);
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
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                LankilaSettings values = settings;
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
               "cutoff curve. Each is a ready-made profile too.";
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
    // Without the filter only the voice nonlinearity still does something (the DACs).
    bool filterOnly = true;
    if constexpr (std::is_same_v<Values, Lankila6581>) {
        filterOnly = field.value != &Lankila6581::voiceNonlinearity;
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
        return std::string("Combined waveforms: how strongly two waveforms played together pull "
                           "each other's bits down.\nEach strength is fitted to one sampled "
                           "chip. A tune with a 6581 gets the 6581's on all its chips.");
    };
    return previewCombo(id, preview, items, tooltip);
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
    if (ImGui::BeginCombo(id, nullptr, ImGuiComboFlags_CustomPreview | ImGuiComboFlags_HeightLargest)) {
        const bool appearing = ImGui::IsWindowAppearing();
        if (appearing) {
            state.filter[0] = '\0';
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
        const std::vector<PickerRow> rows =
            profilePickerRows(set, playingId, state.filter.data());
        if (appearing) {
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
            textDim("No profile has that in its name.");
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
            ImGui::SetItemTooltip("%s %s profile%s%s", engineName(row.engine).data(),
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
            ImGui::SetItemTooltip("The SID profile to show here: the playing one (\xE2\x96\xB6) "
                                  "until another is picked");
            ImGui::SameLine();
            const bool last = set.lastOfModel(profile.id);
            ImGui::BeginDisabled(last);
            if (ImGui::Button("Delete")) {
                askDelete_ = true;
            }
            ImGui::EndDisabled();
            if (last) {
                ImGui::SetItemTooltip("The last %s profile: tunes need one. Make another first "
                                      "(Save as new\xE2\x80\xA6).",
                                      modelKey(saved != nullptr ? saved->model : profile.model).data());
            } else {
                ImGui::SetItemTooltip("Delete this profile (it asks first)");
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
            ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram), "Modified");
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
                ImGui::SetItemTooltip("Keep the changes in this profile");
            } else {
                ImGui::SetItemTooltip("It's the last %s profile: Save as new\xE2\x80\xA6, or make "
                                      "another %s profile first",
                                      modelKey(saved->model).data(), modelKey(saved->model).data());
            }
            ImGui::SameLine();
        }
        if (ImGui::Button("Save as new\xE2\x80\xA6")) {
            askSaveAs_ = true;
        }
        ImGui::SetItemTooltip(modified ? "A new profile with the changes; this one goes back to "
                                         "how it was saved"
                                       : "A copy of this profile, to change without touching it");
        if (modified) {
            ImGui::SameLine();
            if (ImGui::Button("Revert")) {
                commands.revertProfile = profile.id;
            }
            ImGui::SetItemTooltip("Back to how the profile was saved");
        }
        ImGui::Spacing();

        {
            ScopedFont heading(fonts().semiBold, headingFontSize);
            static constexpr const char* engines[] = {"reSIDfp", "reSID", "Lankila"};
            static_assert(std::size(engines) == allEngines.size());
            static constexpr const char* tooltips[] = {
                "libsidplayfp's reSIDfp: today's model, fitted to sampled chips",
                "Classic reSID 1.0, as in VICE",
                ("Antti Lankila's original resid-fp, sidplay2-fp's engine (from libsidplayfp "
                 "0.1.1), with its community filter presets: Grue's, Trurl's and others'")};
            int engine = static_cast<int>(std::ranges::find(allEngines, profile.sound.engine()) -
                                          allEngines.begin());
            if (widgets::segmented("engine", engine, engines, std::round(ImGui::GetFrameHeight() * 2.0f),
                                   tooltips)) {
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
            ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram),
                               "Comparing: playing \"%.*s\".",
                               static_cast<int>(view.playing.comparingName.size()),
                               view.playing.comparingName.data());
            ImGui::SameLine();
            if (ImGui::SmallButton("Back")) {
                commands.endCompare = true;
            }
            ImGui::SetItemTooltip("Play the tune's own profile again");
            ImGui::SameLine();
            if (ImGui::SmallButton("Edit")) {
                editProfile(std::string(view.playing.comparingId));
            }
            ImGui::SetItemTooltip("Show the compared profile here");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (const auto other = profilePicker("##compareOther", set, view.playing.comparingId,
                                                 view.playing.id, "Other\xE2\x80\xA6")) {
                commands.compareProfile = *other;
            }
            ImGui::SetItemTooltip("Compare with another profile");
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
            ImGui::SetItemTooltip("Plays the tune with another profile for a moment, without "
                                  "changing anything; Back returns");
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
                                 "Waveforms", "Bias", "Passband", "Gain", "DAC leakage",
                                 "6581 offset", "DC blocker"};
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
            int sampling = profile.sound.sampling == Sampling::Interpolate ? 0 : 1;
            if (widgets::segmented("sampling", sampling, samplings)) {
                profile.sound.sampling = sampling == 0 ? Sampling::Interpolate : Sampling::Resample;
                changed = true;
            }
            if (resid != nullptr) {
                changed |= ImGui::Checkbox("Fast sampling", &resid->fastSampling);
                ImGui::SetItemTooltip("Interpolate: no per-cycle clocking, audible aliasing but "
                                      "about 3x faster.\nResample: a big lookup table (6 MB per chip).");
                ImGui::SameLine();
                changed |= ImGui::Checkbox("Dither", &resid->dither);
                ImGui::SetItemTooltip("Triangular dither of \xC2\xB1" "1 LSB where the output is "
                                      "rounded to 16 bits");
            }

            rowLabel("Filter", true);
            changed |= ImGui::Checkbox("Emulate the filter", &profile.sound.filter);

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
            ImGui::SetItemTooltip("Every tune plays on this chip with this profile. The tune's "
                                  "header picks the profile (Defaults below).");

            rowLabel("Preset", true);
            if (lankila != nullptr) {
                changed |= lankilaPresetCombo(is6581 ? "##lankila6581" : "##lankila8580", *lankila,
                                              model);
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
        const bool openSections = openAdvanced_;
        if (openAdvanced_) {
            ImGui::SetNextItemOpen(true);
            openAdvanced_ = false;
        }
        // Indented, so it reads as part of Profiles.
        const float indent = ImGui::GetStyle().IndentSpacing * 0.5f;
        ImGui::Indent(indent);
        const bool advancedOpen = ImGui::CollapsingHeader("Advanced");
        if ((advancedOpen || committing) && beginDetailsTable("advanced", labels)) {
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
                ImGui::SetItemTooltip("%s\n%s+click to type a value.",
                                      is6581 ? "Filter centre frequency: 0 dark, 1 bright"
                                             : "Filter centre frequency: 0 bright, 1 dark "
                                               "(the other way round from the 6581)",
                                      widgets::commandKeyName());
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
                    ImGui::SetItemTooltip("Filter DAC bias: positive raises the cutoff. VICE's "
                                          "SidResidFilterBias, default 500 there.\n"
                                          "%s+click to type a value.", widgets::commandKeyName());
                } else {
                    ImGui::SetItemTooltip("Filter gate voltage bias: positive raises the cutoff. "
                                          "VICE's SidResid8580FilterBias, default 0 there.\n"
                                          "%s+click to type a value.", widgets::commandKeyName());
                }
                ImGui::EndDisabled();

                // The resampler's: no use without it. [PROPOSED] Hz rather than VICE's
                // percent of half the sample rate, so reSID's own default (20 kHz) is one
                // value at every output rate.
                ImGui::BeginDisabled(!controls.resampleTuning);
                const float passband =
                    slider("Passband", "##passband", static_cast<float>(resid->passband),
                           static_cast<float>(residPassbandRange.min),
                           static_cast<float>(residPassbandRange.max), "%.0f Hz");
                applySliderValue(resid->passband, passband);
                ImGui::SetItemTooltip(
                    "Resample only: where the resampler's low-pass starts rolling off. Lower "
                    "rolls the treble off earlier and lets more aliasing through: the filter "
                    "only reaches its stop band at the sample rate minus this. At most 90%% "
                    "of half the sample rate (19845 Hz at 44.1 kHz).\nreSID's pass_freq, default 20000 Hz; VICE's "
                    "SidResidPassband in percent.\n%s+click to type a value.",
                    widgets::commandKeyName());
                const float gain =
                    slider("Gain", "##resamplerGain", static_cast<float>(resid->resamplerGain),
                           static_cast<float>(residGainRange.min),
                           static_cast<float>(residGainRange.max), "%.0f %%");
                applySliderValue(resid->resamplerGain, gain);
                ImGui::SetItemTooltip(
                    "Resample only: the resampler's gain, headroom against clipping. reSID's "
                    "filter_scale, VICE's SidResidGain: 90..100%%, default 97%%.\n"
                    "%s+click to type a value.",
                    widgets::commandKeyName());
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
                ImGui::SetItemTooltip("Where the filter cuts off at FC 0, 1024 and 2047, from these "
                                      "values%s",
                                      is6581 ? ", for quiet signals: louder ones through the filter "
                                               "raise it, as on the real 6581"
                                             : "");
            }
            ImGui::PopID();
            ImGui::EndTable();
        }

        // reSIDfp's values no preset sets (DESIGN §2.4), kept out of Advanced: fitting
        // SOASC's chips found them making no difference worth a preset. [PROPOSED]
        if (controls.experimental && residFp != nullptr) {
            if (openSections) {
                ImGui::SetNextItemOpen(true);
            }
            if (ImGui::CollapsingHeader("Experimental")) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                textWrapped("For experimenting: when the presets were fitted to SOASC's real "
                            "chips, DAC leakage moved the fit by 0.06 dB at most and the 6581 "
                            "offset by 0.02-0.09 dB, the same on every chip. The DC blocker "
                            "wasn't tried.");
                ImGui::PopStyleColor();
                if (beginDetailsTable("experimental", labels)) {
                    ImGui::PushID(profile.id.c_str());
                    ReSidFpExperimental& x = residFp->experimental;
                    // The same sliders as Advanced's, over libresidfp's 0..1.
                    const auto unitSlider = [&](const char* label, const char* id, double& value,
                                                const char* format) {
                        rowLabel(label, true);
                        float moved = static_cast<float>(value);
                        released |= releasedSlider(id, moved,
                                                   static_cast<float>(residFpExperimentalRange.min),
                                                   static_cast<float>(residFpExperimentalRange.max),
                                                   format, dragging);
                        applySliderValue(value, moved);
                    };
                    unitSlider("DAC leakage", "##dacLeakage", x.dacLeakage, "%.2f");
                    ImGui::SetItemTooltip("How much the bits of the waveform and envelope DACs "
                                          "leak, as a share of the model's measured leakage.\n"
                                          "libresidfp's SID::setDacLeakage(), 0..1, default 1.\n"
                                          "%s+click to type a value.",
                                          widgets::commandKeyName());
                    if (is6581) {
                        // The DAC code it puts the zero at, beside the value.
                        char format[48];
                        std::snprintf(format, sizeof(format), "%%.2f (DAC 0x%03X)",
                                      0x380u + static_cast<unsigned>((1.0 - x.offset6581) * 0x200));
                        unitSlider("6581 offset", "##offset6581", x.offset6581, format);
                        ImGui::SetItemTooltip(
                            "The waveform DAC's zero level: DAC code 0x380 + (1 - x) \xC3\x97 "
                            "0x200. Moves the DC each voice adds with its envelope, so clicks, "
                            "volume digis and what the filter gets.\nlibresidfp's "
                            "SID::setOffset6581(), 0..1, default 1 (0x380); upstream calls a "
                            "reasonable range undetermined.\n%s+click to type a value.",
                            widgets::commandKeyName());
                    }
                    {
                        const double ohms = 1e3 + (1.0 - x.dcbRes) * 9e3;
                        const double hz = 1.0 / (2.0 * 3.14159265358979 * ohms * 10e-6);
                        char format[48];
                        std::snprintf(format, sizeof(format), "%%.2f (%.1f kohm, %.1f Hz)",
                                      ohms / 1e3, hz);
                        unitSlider("DC blocker", "##dcbRes", x.dcbRes, format);
                    }
                    ImGui::SetItemTooltip("The C64's DC blocker after the chip: its resistor "
                                          "from 10 kohm at 0 to 1 kohm at 1, a high-pass with "
                                          "the board's 10 uF from 1.6 to 16 Hz.\nlibresidfp's "
                                          "SID::setDCBRes(), 0..1, default 0.\n"
                                          "%s+click to type a value.",
                                          widgets::commandKeyName());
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

void MainWindow::drawProfileDefaults(const ProfileSet& set, const ProfilesView& view,
                                     Commands& commands)
{
    if (!ImGui::CollapsingHeader("Defaults", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Spacing();
        return;
    }
    const auto labels = {"6581 tunes", "8580 tunes", "Unknown chip", "Clock", "Unknown clock"};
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

        // [PROPOSED placement] The clock is the tune's (a profile's before #241); a forced
        // one applies to every tune until per-tune choices come (#158).
        rowLabel("Clock", true);
        static constexpr const char* clocks[] = {"Auto", "PAL", "NTSC"};
        int forced = static_cast<int>(view.forcedClock);
        if (widgets::segmented("clock", forced, clocks)) {
            commands.forcedClock = static_cast<ClockMode>(forced);
        }
        ImGui::SetItemTooltip("Auto follows the tune's header; PAL or NTSC is forced on every "
                              "tune. Per-tune choices come later.");

        rowLabel("Unknown clock", true);
        ImGui::BeginDisabled(view.forcedClock != ClockMode::Auto);
        static constexpr const char* unknownClocks[] = {"PAL", "NTSC"};
        int clock = set.defaults().clock == ClockMode::Ntsc ? 1 : 0;
        if (widgets::segmented("unknownClock", clock, unknownClocks)) {
            commands.preferredClock = clock == 0 ? ClockMode::Pal : ClockMode::Ntsc;
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("For tunes whose header says neither PAL nor NTSC, or both, while "
                              "the clock is Auto");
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
        ImGui::SetItemTooltip("Every ready-made profile is there");
    } else {
        ImGui::SetItemTooltip("Adds the %zu ready-made profile%s that %s missing",
                              plan.missing.size(), plan.missing.size() == 1 ? "" : "s",
                              plan.missing.size() == 1 ? "is" : "are");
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
            ImGui::SameLine();
            const bool save = ImGui::Button("Save");
            if (!defaults.empty()) {
                // Saving what plays mustn't change what's heard: the new one takes its
                // place [PROPOSED].
                ImGui::Checkbox(("Use it for " + defaults).c_str(), &saveAsTakeDefaults_);
                ImGui::SetItemTooltip("\"%s\" is the default for %s. Without this it plays as "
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
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                ImGui::CloseCurrentPopup();
            }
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
            ImGui::SetItemTooltip("Your profiles with those names go; the defaults that named "
                                  "them name the ready-made ones");
            ImGui::SameLine();
            if (ImGui::Button("Keep mine")) {
                commands.restoreProfiles = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SetItemTooltip("Adds only the ready-made profiles whose names are free");
        } else if (ImGui::Button("Add")) {
            commands.restoreProfiles = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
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

        rowLabel("Stereo", true);
        bool stereo = output.stereo;
        if (ImGui::Checkbox("Mix multi-SID tunes in stereo", &stereo)) {
            commands.stereo = stereo;
        }
        ImGui::SetItemTooltip("SID 2 and 3 to the left and right; off, every chip in the middle. "
                              "One-SID tunes and mono outputs are mono anyway.");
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
