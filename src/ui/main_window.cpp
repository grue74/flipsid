// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/ui/fonts.h>
#include <flipsid/ui/main_window.h>

#include <imgui.h>
#include <imgui_internal.h> // DockBuilder: the default layout

#include <string_view>

namespace flipsid::ui {
namespace {

// ImGui swaps Cmd and Ctrl on macOS (io.ConfigMacOSXBehaviors), so ImGuiMod_Ctrl is the
// Cmd key there, but GetKeyChordName() still says "Ctrl".
const char* shortcutLabel(char key)
{
    static char label[16];
    const bool mac = ImGui::GetIO().ConfigMacOSXBehaviors;
    ImFormatString(label, sizeof(label), "%s+%c", mac ? "Cmd" : "Ctrl", key);
    return label;
}

std::string_view fileName(std::string_view path)
{
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

void textCentered(const char* text)
{
    const float width = ImGui::CalcTextSize(text).x;
    const float available = ImGui::GetContentRegionAvail().x;
    if (width < available) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (available - width) * 0.5f);
    }
    ImGui::TextUnformatted(text);
}

#ifndef NDEBUG
// The Debug menu's windows. Debug builds only: in release builds nothing references
// ImGui's demo code, so the linker leaves it out. File-level rather than MainWindow
// members so the class looks the same in every build.
struct DebugWindows {
    bool demo = false;
    bool metrics = false;
    bool styleEditor = false;
};
DebugWindows debugWindows;
#endif

// Docks the panels into the dockspace the first time; after that the ini file has the
// user's layout.
void buildDefaultLayout(ImGuiID dockspace, const ImGuiViewport* viewport)
{
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, viewport->WorkSize);
    ImGui::DockBuilderDockWindow(nowPlayingPanelName, dockspace);
    ImGui::DockBuilderFinish(dockspace);
}

} // namespace

Commands MainWindow::draw(const NowPlaying& nowPlaying)
{
    Commands commands;

    // Global routes: they work whichever panel has focus, but a focused text field that
    // claims the chord still gets it first.
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, ImGuiInputFlags_RouteGlobal)) {
        commands.openFile = true;
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Q, ImGuiInputFlags_RouteGlobal)) {
        commands.quit = true;
    }

    drawMenuBar(commands);

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImGuiID dockspace = ImGui::GetID("MainDockSpace");
    if (!ImGui::DockBuilderGetNode(dockspace)) {
        buildDefaultLayout(dockspace, viewport);
    }
    ImGui::DockSpaceOverViewport(dockspace, viewport);

    if (showNowPlaying_) {
        drawNowPlaying(nowPlaying);
    }

#ifndef NDEBUG
    if (debugWindows.demo) {
        ImGui::ShowDemoWindow(&debugWindows.demo);
    }
    if (debugWindows.metrics) {
        ImGui::ShowMetricsWindow(&debugWindows.metrics);
    }
    if (debugWindows.styleEditor) {
        ImGui::Begin("Style Editor", &debugWindows.styleEditor);
        ImGui::ShowStyleEditor();
        ImGui::End();
    }
#endif

    return commands;
}

void MainWindow::drawMenuBar(Commands& commands)
{
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open…", shortcutLabel('O'))) {
            commands.openFile = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", shortcutLabel('Q'))) {
            commands.quit = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem(nowPlayingPanelName, nullptr, &showNowPlaying_);
        ImGui::EndMenu();
    }
#ifndef NDEBUG
    if (ImGui::BeginMenu("Debug")) {
        ImGui::MenuItem("ImGui Demo", nullptr, &debugWindows.demo);
        ImGui::MenuItem("ImGui Metrics", nullptr, &debugWindows.metrics);
        ImGui::MenuItem("Style Editor", nullptr, &debugWindows.styleEditor);
        ImGui::EndMenu();
    }
#endif
    ImGui::EndMainMenuBar();
}

void MainWindow::drawNowPlaying(const NowPlaying& nowPlaying)
{
    if (!ImGui::Begin(nowPlayingPanelName, &showNowPlaying_)) {
        ImGui::End();
        return;
    }

    const Fonts& f = fonts();
    if (nowPlaying.path.empty()) {
        ImGui::Dummy(ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.35f));
        {
            ScopedFont title(f.semiBold, titleFontSize);
            textCentered("Nothing playing");
        }
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        textCentered("Drop a SID file on this window,");
        char hint[64];
        ImFormatString(hint, sizeof(hint), "or open one with File > Open (%s).", shortcutLabel('O'));
        textCentered(hint);
        ImGui::PopStyleColor();
        ImGui::End();
        return;
    }

    const std::string_view name = fileName(nowPlaying.path);
    {
        ScopedFont title(f.semiBold, titleFontSize);
        ImGui::TextUnformatted(name.data(), name.data() + name.size());
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(nowPlaying.path.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();

    ImGui::Spacing();
    if (ImGui::BeginTable("details", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextDisabled("Subtune");
        ImGui::TableNextColumn();
        // Inter, not the mono font: ImGui top-aligns text, so a smaller font next to the
        // label would sit higher than it. Inter's digits are tabular anyway.
        if (nowPlaying.subtune > 0) {
            ImGui::Text("%d", nowPlaying.subtune);
        } else {
            ImGui::TextUnformatted("start song");
        }
        ImGui::EndTable();
    }

    ImGui::Spacing();
    ImGui::TextDisabled("Playback isn't implemented yet.");
    ImGui::End();
}

} // namespace flipsid::ui
