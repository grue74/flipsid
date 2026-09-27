// SPDX-License-Identifier: GPL-2.0-or-later
//
// The player's panels: Now Playing, Transport, Engine and Output (main_window.h).

#include "widgets.h"

#include <flipsid/ui/engine_controls.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/main_window.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>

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
// when released (MainWindow::engineDraft_).
bool releasedSlider(const char* id, float& value, float min, float max, const char* format,
                    bool& active)
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::SliderFloat(id, &value, min, max, format, ImGuiSliderFlags_AlwaysClamp);
    active = active || ImGui::IsItemActive();
    return ImGui::IsItemDeactivatedAfterEdit();
}

} // namespace

void MainWindow::drawNowPlaying(const PlayerSnapshot& player)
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
        if (tune->subtunes > 1 && tune->startSubtune != player.subtune) {
            ImGui::SameLine();
            ImGui::TextDisabled("(start %u)", tune->startSubtune);
        }

        rowLabel("Elapsed");
        ImGui::TextUnformatted(formatTime(player.positionMs).c_str());

        rowLabel("Format");
        ImGui::TextUnformatted(shortFormatName(*tune).c_str());
        ImGui::SetItemTooltip("%s", tune->format.c_str());

        // Chip and clock are the header's; what's emulated, and why, is "Emulated as".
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

        // Nothing until this tune has been heard: the settings alone don't say what
        // libsidplayfp makes of the header, and until then the snapshot has the last
        // tune's.
        if (const std::string emulated = emulatedAs(player); !emulated.empty()) {
            rowLabel("Emulated as");
            textWrapped(emulated);
            ImGui::SetItemTooltip("What plays now: the engine, each SID chip and the C64's "
                                  "clock as libsidplayfp set them up, why, and the sample rate");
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

void MainWindow::drawTransport(const PlayerSnapshot& player, Commands& commands)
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
    if (widgets::iconButton("##previous", Icon::Previous, size, "Previous subtune (Left)")) {
        commands.previousSubtune = true;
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
    if (widgets::iconButton("##next", Icon::Next, size, "Next subtune (Right)")) {
        commands.nextSubtune = true;
    }

    // The elapsed time, big, at the end of the row.
    {
        ScopedFont title(fonts().semiBold, titleFontSize * 1.4f);
        const std::string time = formatTime(player.positionMs);
        const float width = ImGui::CalcTextSize(time.c_str()).x;
        ImGui::SameLine();
        const float x = ImGui::GetCursorPosX() +
                        std::max(ImGui::GetStyle().ItemSpacing.x,
                                 ImGui::GetContentRegionAvail().x - width);
        ImGui::SetCursorPosX(x);
        // Vertically centred on the buttons.
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (button - ImGui::GetTextLineHeight()) * 0.5f);
        ImGui::TextUnformatted(time.c_str());
    }

    ImGui::Spacing();
    if (beginDetailsTable("transport")) {
        rowLabel("Subtune", true);
        const std::uint32_t count = loaded ? player.tune->subtunes : 0;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (ImGui::BeginCombo("##subtune", subtuneText(player).c_str(),
                              ImGuiComboFlags_HeightLarge)) {
            for (std::uint32_t i = 1; i <= count; ++i) {
                char label[32];
                std::snprintf(label, sizeof(label), "%u%s", i,
                              loaded && i == player.tune->startSubtune ? "  (start)" : "");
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

void MainWindow::drawEngine(const PlayerSnapshot& player, Commands& commands)
{
    if (!ImGui::Begin(enginePanelName, &showEngine_)) {
        ImGui::End();
        return;
    }

    EngineSettings settings = engineDraft_.value_or(player.requestedEngine);
    bool changed = false;
    bool released = false;
    bool dragging = false;

    // A/B: the one control everybody uses, so it's big.
    {
        ScopedFont heading(fonts().semiBold, headingFontSize);
        static constexpr const char* engines[] = {"reSIDfp", "reSID"};
        int engine = settings.engine == Engine::ReSidFp ? 0 : 1;
        if (widgets::segmented("engine", engine, engines, std::round(ImGui::GetFrameHeight() * 2.0f))) {
            settings.engine = engine == 0 ? Engine::ReSidFp : Engine::ReSid;
            changed = true;
        }
    }
    if (player.switchingEngine) {
        textDim("Switching\xE2\x80\xA6 the new engine is catching up with the tune.");
    } else {
        textDim("Tab switches engines; the tune plays on from the same place.");
    }
    ImGui::Spacing();

    const std::uint32_t chipCount = player.tune ? std::min<std::uint32_t>(player.sidCount, 3) : 0;
    const EngineControls controls =
        engineControls(settings, std::span<const ChipModel>(player.chips.data(), chipCount));

    if (beginDetailsTable("engine", {"Sampling", "Filter", "6581 curve", "8580 curve", "6581 bias",
                                     "8580 bias", "Chip", "Clock", "Digis"})) {
        rowLabel("Sampling", true);
        static constexpr const char* samplings[] = {"Interpolate", "Resample"};
        int sampling = settings.sampling == Sampling::Interpolate ? 0 : 1;
        if (widgets::segmented("sampling", sampling, samplings)) {
            settings.sampling = sampling == 0 ? Sampling::Interpolate : Sampling::Resample;
            changed = true;
        }
        if (controls.fastSampling) {
            changed |= ImGui::Checkbox("Fast sampling", &settings.fastSampling);
            ImGui::SetItemTooltip("Interpolate: no per-cycle clocking, audible aliasing but "
                                  "about 3x faster.\nResample: a big lookup table (6 MB per chip).");
        }
        if (controls.dither) {
            if (controls.fastSampling) {
                ImGui::SameLine();
            }
            changed |= ImGui::Checkbox("Dither", &settings.dither);
            ImGui::SetItemTooltip("Triangular dither of \xC2\xB1" "1 LSB where the output is "
                                  "rounded to 16 bits");
        }

        rowLabel("Filter", true);
        changed |= ImGui::Checkbox("Emulate the filter", &settings.filter);

        // Settings for a chip the tune doesn't use stay editable (they apply to the next
        // tune) but say so, inside the slider where there's room for it.
        const auto sliderFormat = [](const char* format, bool used) {
            return used ? std::string(format) : std::string(format) + "  (not used by this tune)";
        };
        if (controls.filterCurves) {
            ImGui::BeginDisabled(!controls.filterTuning);
            rowLabel("6581 curve", true);
            float curve6581 = static_cast<float>(settings.filter6581Curve);
            released |= releasedSlider("##curve6581", curve6581, 0.0f, 1.0f,
                                       sliderFormat("%.2f", controls.uses6581).c_str(), dragging);
            settings.filter6581Curve = curve6581;
            ImGui::SetItemTooltip("Filter centre frequency: 0 dark, 1 bright");
            rowLabel("8580 curve", true);
            float curve8580 = static_cast<float>(settings.filter8580Curve);
            released |= releasedSlider("##curve8580", curve8580, 0.0f, 1.0f,
                                       sliderFormat("%.2f", controls.uses8580).c_str(), dragging);
            settings.filter8580Curve = curve8580;
            ImGui::SetItemTooltip("Filter centre frequency: 0 bright, 1 dark (the other way "
                                  "round from the 6581)");
            ImGui::EndDisabled();
        }
        if (controls.filterBias) {
            ImGui::BeginDisabled(!controls.filterTuning);
            rowLabel("6581 bias", true);
            float bias6581 = static_cast<float>(settings.residBias6581);
            const float range6581 = static_cast<float>(maxResidBias6581);
            released |= releasedSlider("##bias6581", bias6581, -range6581, range6581,
                                       sliderFormat("%.0f mV", controls.uses6581).c_str(), dragging);
            settings.residBias6581 = bias6581;
            ImGui::SetItemTooltip("Filter DAC bias: positive raises the cutoff. VICE's "
                                  "SidResidFilterBias, default 500 there.\n"
                                  "%s+click to type a value.", widgets::commandKeyName());
            rowLabel("8580 bias", true);
            float bias8580 = static_cast<float>(settings.residBias8580);
            const float range8580 = static_cast<float>(maxResidBias8580);
            released |= releasedSlider("##bias8580", bias8580, -range8580, range8580,
                                       sliderFormat("%.0f mV", controls.uses8580).c_str(), dragging);
            settings.residBias8580 = bias8580;
            ImGui::SetItemTooltip("Filter gate voltage bias: positive raises the cutoff. VICE's "
                                  "SidResid8580FilterBias, default 0 there.\n"
                                  "%s+click to type a value.", widgets::commandKeyName());
            ImGui::EndDisabled();
        }

        rowLabel("Chip", true);
        static constexpr const char* chips[] = {"Auto", "6581", "8580"};
        int chip = static_cast<int>(settings.chip);
        if (widgets::segmented("chip", chip, chips)) {
            settings.chip = static_cast<ChipModel>(chip);
            changed = true;
        }
        ImGui::SetItemTooltip("Auto follows the tune's header (6581 when it doesn't say)");

        rowLabel("Clock", true);
        static constexpr const char* clocks[] = {"Auto", "PAL", "NTSC"};
        int clock = static_cast<int>(settings.clock);
        if (widgets::segmented("clock", clock, clocks)) {
            settings.clock = static_cast<ClockMode>(clock);
            changed = true;
        }

        rowLabel("Digis", true);
        changed |= ImGui::Checkbox("8580 digi boost", &settings.digiBoost);
        ImGui::SetItemTooltip("Makes volume-register samples audible on an 8580, like the "
                              "common hardware mod");
        if (!controls.uses8580) {
            ImGui::SameLine();
            textDim("(not used by this tune)");
        }
        ImGui::EndTable();
    }

    ImGui::Spacing();
    // The output decides the rate and channels, not the user.
    EngineSettings defaults;
    defaults.sampleRate = settings.sampleRate;
    defaults.stereo = settings.stereo;
    ImGui::BeginDisabled(settings == defaults);
    if (ImGui::Button("Reset to defaults")) {
        settings = defaults;
        changed = true;
    }
    ImGui::EndDisabled();

    if (changed || released) {
        commands.engine = settings;
        engineDraft_.reset();
    } else if (dragging) {
        engineDraft_ = settings;
    } else {
        engineDraft_.reset();
    }
    ImGui::End();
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
