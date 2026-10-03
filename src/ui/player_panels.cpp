// SPDX-License-Identifier: GPL-2.0-or-later
//
// The player's panels: Now Playing, Transport, Engine and Output (main_window.h).

#include "widgets.h"

#include <flipsid/engines/chip_presets.h>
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

std::string_view fileName(std::string_view path)
{
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

void textCentered(std::string_view text)
{
    const float width = ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
    const float available = ImGui::GetContentRegionAvail().x;
    if (width < available) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (available - width) * 0.5f);
    }
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
}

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
                const std::function<bool()>& items, const std::function<std::string()>& tooltip)
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool picked = false;
    if (ImGui::BeginCombo(id, nullptr, ImGuiComboFlags_CustomPreview)) {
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

void MainWindow::drawNowPlaying(const PlayerSnapshot& player, const LikedSongs* liked,
                                Commands& commands)
{
    if (!ImGui::Begin(nowPlayingPanelName, &showNowPlaying_)) {
        ImGui::End();
        return;
    }

    const Fonts& f = fonts();
    const TuneInfo* tune = player.tune.get();
    if (tune == nullptr) {
        ImGui::Dummy(ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.3f));
        {
            ScopedFont title(f.semiBold, titleFontSize);
            textCentered(player.activity == PlayerActivity::Loading ? "Loading\xE2\x80\xA6"
                                                                     : "Nothing playing");
        }
        if (player.activity != PlayerActivity::Loading) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            textCentered("Drop a SID file on this window,");
            char hint[64];
            std::snprintf(hint, sizeof(hint), "or open one with File > Open (%s).",
                          widgets::shortcutLabel('O'));
            textCentered(hint);
            ImGui::PopStyleColor();
        }
        ImGui::End();
        return;
    }

    {
        ScopedFont title(f.semiBold, titleFontSize);
        // The heart likes the subtune that's heard, as L does.
        if (const auto like = toggledLike(player, liked)) {
            if (widgets::heartToggle("like", !like->liked,
                                     like->liked ? "Like this subtune (L)"
                                                 : "Liked: click to remove it from Liked Songs (L)")) {
                commands.like = like;
            }
            ImGui::SameLine();
        }
        textWrapped(tune->title.empty() ? fileName(tune->path) : std::string_view(tune->title));
    }
    textWrapped(tune->author.empty() ? std::string_view("Unknown author") : tune->author);
    if (!tune->released.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        textWrapped(tune->released);
        ImGui::PopStyleColor();
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (beginDetailsTable("details")) {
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

        rowLabel("Format");
        ImGui::TextUnformatted(shortFormatName(*tune).c_str());
        ImGui::SetItemTooltip("%s", tune->format.c_str());

        // Chip and clock are the header's; what's emulated, and why, is in the status bar.
        rowLabel(tune->sidCount > 1 ? "Chips" : "Chip");
        ImGui::TextUnformatted(headerChips(*tune).c_str());
        ImGui::SetItemTooltip("What the tune's header asks for");

        rowLabel("Clock");
        ImGui::TextUnformatted(clockName(tune->clock).data());
        ImGui::SetItemTooltip("What the tune's header asks for");

        if (tune->sidCount > 1) {
            rowLabel("Addresses");
            std::string addresses;
            for (std::uint32_t i = 0; i < std::min<std::uint32_t>(tune->sidCount, 3); ++i) {
                char text[16];
                std::snprintf(text, sizeof(text), "%s$%04X", i > 0 ? ", " : "", tune->sidAddresses[i]);
                addresses += text;
            }
            ScopedFont mono(f.mono, monoFontSize);
            ImGui::TextUnformatted(addresses.c_str());
        }

        // Heard without the ROMs it needs: say so where it's noticed, the silence. (What
        // plays and why is the status bar's, DESIGN §5.)
        if (player.tuneHeard && tune->basic && !player.romsInUse.basic) {
            rowLabel("Needs");
            ImGui::PushStyleColor(ImGuiCol_Text, widgets::errorColor());
            textWrapped("the C64's BASIC and KERNAL ROMs: choose their folder in "
                        "File > Settings");
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("A BASIC program, which libsidplayfp can't run without "
                                  "the real ROMs. They're copyrighted, so flipSID can't "
                                  "include them; VICE comes with them.");
        }

        rowLabel("MD5");
        {
            ScopedFont mono(f.mono, monoFontSize);
            widgets::copyableText("md5", tune->md5);
        }

        rowLabel("File");
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        textWrapped(tune->path);
        ImGui::PopStyleColor();
        ImGui::EndTable();
    }
    ImGui::End();
}

void MainWindow::drawTransport(const PlayerSnapshot& player, const LibraryView& library,
                               Commands& commands)
{
    if (!ImGui::Begin(transportPanelName, &showTransport_)) {
        ImGui::End();
        return;
    }
    const bool loaded = player.tune != nullptr;
    ImGui::BeginDisabled(!loaded);

    const float button = std::round(ImGui::GetFrameHeight() * 1.6f);
    const ImVec2 size(std::round(button * 1.25f), button);
    using widgets::Icon;
    // Playing the playlist, they step through it; the subtunes stay Left and Right's.
    const bool inPlaylist = library.playingList == PlayList::Playlist;
    if (widgets::iconButton("##previous", Icon::Previous, size,
                            inPlaylist ? "Previous in the playlist" : "Previous subtune (Left)")) {
        (inPlaylist ? commands.previousEntry : commands.previousSubtune) = true;
    }
    ImGui::SameLine();
    const bool playing = player.state == PlayState::Playing;
    if (widgets::iconButton("##playpause", playing ? Icon::Pause : Icon::Play, size,
                            playing ? "Pause (Space)" : "Play (Space)")) {
        commands.playPause = true;
    }
    ImGui::SameLine();
    if (widgets::iconButton("##stop", Icon::Stop, size, "Stop (Esc)") &&
        player.state != PlayState::Stopped) {
        commands.stop = true;
    }
    ImGui::SameLine();
    if (widgets::iconButton("##next", Icon::Next, size,
                            inPlaylist ? "Next in the playlist" : "Next subtune (Right)")) {
        (inPlaylist ? commands.nextEntry : commands.nextSubtune) = true;
    }
    // A mode rather than an action on the tune, so it works without one too.
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool forever = player.songEnd.playForever;
    if (widgets::iconButton("##forever", Icon::Forever, size,
                            forever ? "Play forever is on: tunes don't end (F)"
                                    : "Play forever (F): tunes don't end at their length or on "
                                      "silence",
                            forever)) {
        commands.playForever = !forever;
    }
    ImGui::BeginDisabled(!loaded);

    // The elapsed time and the length, big, at the end of the row.
    {
        ScopedFont title(fonts().semiBold, titleFontSize * 1.4f);
        const std::string time = formatTime(player.positionMs);
        const std::string length =
            loaded && player.lengthMs > 0 ? " / " + formatTime(player.lengthMs) : std::string();
        const float width = ImGui::CalcTextSize((time + length).c_str()).x;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        ImGui::SameLine();
        // Too narrow for both (the default layout's middle column, at 1280 points), the
        // time goes on a line of its own under the buttons. Whether it fits is judged by
        // the widest the tune's time can get, so it doesn't jump between lines as the
        // digits change.
        std::string widest = formatTime(std::max<std::uint64_t>(player.lengthMs, player.positionMs));
        std::replace_if(widest.begin(), widest.end(), [](char c) { return c >= '0' && c <= '9'; }, '8');
        const float widestWidth =
            ImGui::CalcTextSize(length.empty() ? widest.c_str() : (widest + " / " + widest).c_str()).x;
        const bool fits = ImGui::GetContentRegionAvail().x >= std::max(width, widestWidth) + spacing;
        if (!fits) {
            ImGui::NewLine();
        }
        const float x = ImGui::GetCursorPosX() +
                        std::max(fits ? spacing : 0.0f, ImGui::GetContentRegionAvail().x - width);
        ImGui::SetCursorPosX(x);
        if (fits) {
            // Vertically centred on the buttons.
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (button - ImGui::GetTextLineHeight()) * 0.5f);
        }
        ImGui::TextUnformatted(time.c_str());
        if (!length.empty()) {
            // Drawn onto the same baseline: a second text item after SameLine() lands a
            // few pixels higher, since the row's frame padding applies to the first only.
            const ImVec2 at(ImGui::GetItemRectMax().x, ImGui::GetItemRectMin().y);
            ImGui::GetWindowDrawList()->AddText(at, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                                length.c_str());
        }
    }

    // Where a seek is going (sent and not heard yet, or being worked on) shows at once.
    std::optional<std::uint64_t> target = pendingSeekMs_;
    if (!target && player.activity == PlayerActivity::Seeking) {
        target = player.seekTargetMs;
    }
    // Played on past its length (play forever): full.
    const std::uint64_t range = std::max<std::uint64_t>(player.lengthMs, player.positionMs);
    if (const auto seek = widgets::seekBar("seekbar", player.positionMs, range, target, loaded)) {
        commands.seekMs = *seek;
        pendingSeekMs_ = *seek;
    }

    ImGui::Spacing();
    if (beginDetailsTable("transport")) {
        rowLabel("Subtune", true);
        const std::uint32_t count = loaded ? player.tune->subtunes : 0;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (ImGui::BeginCombo("##subtune", subtuneText(player).c_str(),
                              ImGuiComboFlags_HeightLarge)) {
            // The file name's subtune, when the tune has it (#208).
            const std::uint32_t named =
                loaded && player.tune->request.source == SubtuneSource::FileName &&
                        player.tune->requestInRange()
                    ? player.tune->request.subtune
                    : 0;
            for (std::uint32_t i = 1; i <= count; ++i) {
                char label[64];
                const bool known = player.lengths && i <= player.lengths->size();
                const bool start = loaded && i == player.tune->startSubtune;
                const char* note = start && i == named ? "  (start, file name)"
                                   : start             ? "  (start)"
                                   : i == named        ? "  (file name)"
                                                       : "";
                std::snprintf(label, sizeof(label), "%u   %s%s", i,
                              known ? formatTime((*player.lengths)[i - 1].ms).c_str() : "", note);
                const bool selected = i == player.subtune;
                if (ImGui::Selectable(label, selected) && !selected) {
                    commands.subtune = i;
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }

        rowLabel("Seek", true);
        if (ImGui::Button("\xE2\x88\x92" "10 s")) { // minus sign
            seekBy(player, -10'000, commands);
        }
        ImGui::SetItemTooltip("Back 10 seconds (Shift+Left)");
        ImGui::SameLine();
        if (ImGui::Button("+10 s")) {
            seekBy(player, 10'000, commands);
        }
        ImGui::SetItemTooltip("Forward 10 seconds (Shift+Right)");

        rowLabel("Go to", true);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        const bool entered =
            ImGui::InputTextWithHint("##goto", "m:ss", goToText_.data(), goToText_.size(),
                                     ImGuiInputTextFlags_EnterReturnsTrue |
                                         ImGuiInputTextFlags_CharsNoBlank);
        if (ImGui::IsItemEdited()) {
            goToInvalid_ = false;
        }
        ImGui::SameLine();
        const bool go = ImGui::Button("Go");
        if (entered || go) {
            if (const auto ms = parseTime(goToText_.data())) {
                commands.seekMs = *ms;
                pendingSeekMs_ = *ms;
                goToInvalid_ = false;
            } else {
                goToInvalid_ = true;
            }
        }
        if (goToInvalid_) {
            ImGui::SameLine();
            ImGui::TextColored(widgets::errorColor(), "Try m:ss, e.g. 1:30");
        }

        // How the playlist plays: modes, so they work without a tune too.
        ImGui::EndDisabled();
        rowLabel("Playlist", true);
        PlayModes modes = library.playModes;
        const float small = ImGui::GetFrameHeight();
        const ImVec2 modeSize(std::round(small * 1.4f), small);
        if (widgets::iconButton("##shuffle", Icon::Shuffle, modeSize,
                                modes.shuffle ? "Shuffle is on" : "Shuffle", modes.shuffle)) {
            modes.shuffle = !modes.shuffle;
        }
        ImGui::SameLine();
        const char* repeatTip = modes.repeat == RepeatMode::Off ? "Repeat: off (click for all)"
                                : modes.repeat == RepeatMode::All ? "Repeat: all (click for one)"
                                                                  : "Repeat: this one (click for off)";
        if (widgets::iconButton("##repeat", modes.repeat == RepeatMode::One ? Icon::RepeatOne : Icon::Repeat,
                                modeSize, repeatTip, modes.repeat != RepeatMode::Off)) {
            modes.repeat = modes.repeat == RepeatMode::Off ? RepeatMode::All
                           : modes.repeat == RepeatMode::All ? RepeatMode::One
                                                             : RepeatMode::Off;
        }
        ImGui::SameLine();
        if (widgets::iconButton("##stopafter", Icon::StopAfter, modeSize,
                                modes.stopAfterCurrent ? "Stops after this entry"
                                                       : "Stop after this entry",
                                modes.stopAfterCurrent)) {
            modes.stopAfterCurrent = !modes.stopAfterCurrent;
        }
        ImGui::SameLine();
        ImGui::Checkbox("All subtunes", &modes.allSubtunes);
        ImGui::SetItemTooltip("A whole tune plays all its subtunes in turn; off, only its "
                              "start subtune");
        if (modes != library.playModes) {
            commands.playModes = modes;
        }
        ImGui::BeginDisabled(!loaded);
        ImGui::EndTable();
    }

    if (player.activity == PlayerActivity::Seeking) {
        char overlay[64];
        std::snprintf(overlay, sizeof(overlay), "Seeking to %s",
                      formatTime(player.seekTargetMs).c_str());
        ImGui::ProgressBar(player.activityProgress, ImVec2(-FLT_MIN, 0.0f), overlay);
    }

    ImGui::EndDisabled();
    ImGui::End();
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
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##name", "Name", profileName_.data(), profileName_.size());
        profileNameActive_ = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit() && profileName_[0] != '\0') {
            profile.name = profileName_.data();
            changed = true;
        }
    }
    ImGui::Spacing();

    ImGui::BeginDisabled(builtIn);
    {
        ScopedFont heading(fonts().semiBold, headingFontSize);
        static constexpr const char* engines[] = {"reSIDfp", "reSID"};
        int engine = profile.engine.engine == Engine::ReSidFp ? 0 : 1;
        if (widgets::segmented("engine", engine, engines, std::round(ImGui::GetFrameHeight() * 2.0f))) {
            profile.engine.engine = engine == 0 ? Engine::ReSidFp : Engine::ReSid;
            changed = true;
        }
    }
    ImGui::EndDisabled();
    if (player.switchingEngine) {
        textDim("Switching\xE2\x80\xA6 the new engine is catching up with the tune.");
    } else if (view.playing.abEngine) {
        ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram),
                           "Comparing: playing with %s (Tab switches back).",
                           engineName(*view.playing.abEngine).data());
    } else {
        textDim("Tab plays the tune with the other engine, to compare.");
    }
    ImGui::Spacing();

    // The profile decides the chip, so only its model's settings are shown.
    const ChipModel model = profile.model;
    const bool is6581 = model == ChipModel::Mos6581;
    const std::array<ChipModel, 1> chip{model};
    const EngineControls controls = engineControls(profile.engine, chip);
    const auto labels = {"Sampling", "Filter", "Chip", "Preset", "Clock",
                         "Digis",    "Curve",  "Waveforms", "Bias"};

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

        // Every preset has values for both engines, so both offer all of them.
        rowLabel("Preset", true);
        if (is6581) {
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
    if (ImGui::CollapsingHeader("Advanced") && beginDetailsTable("advanced", labels)) {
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
            ImGui::SetItemTooltip(is6581 ? "Filter centre frequency: 0 dark, 1 bright"
                                         : "Filter centre frequency: 0 bright, 1 dark "
                                           "(the other way round from the 6581)");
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
    ImGui::SetItemTooltip("This chip's default settings; the name stays");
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
