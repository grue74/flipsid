// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "widgets.h"

#include <flipsid/ui/about_window.h>
#include <flipsid/ui/engine_controls.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/theme.h>
#include <flipsid/ui/settings_window.h>

#include <imgui.h>
#include <imgui_internal.h> // DockBuilder: the default layout; the status bar

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <numeric>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace flipsid::ui {
namespace {

constexpr const char* panelNames[] = {enginePanelName, outputPanelName, browserPanelName,
                                      searchPanelName, tuneInfoPanelName, playlistPanelName};

// The panel the top bar replaced (2026-10-05). A layout that still has it gets the
// default layout once, or its node would stay as an empty hole under Tune Info.
constexpr const char* oldTransportName = "Transport";

constexpr std::int64_t seekStepMs = 10'000;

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

// Whether the ini file has a place for every panel. A layout saved before a panel existed
// would leave the new one floating over the others.
bool layoutKnowsAllPanels(ImGuiID dockspace)
{
    if (ImGui::DockBuilderGetNode(dockspace) == nullptr) {
        return false;
    }
    for (const char* name : panelNames) {
        if (ImGui::FindWindowSettingsByID(ImHashStr(name)) == nullptr) {
            return false;
        }
    }
    return true;
}

// Docks a panel as the node's tab number `order`. The tab bar sorts tabs that appear in
// the same frame by this order, and by the order the panels are drawn without it.
void dockTab(const char* name, ImGuiID node, short order)
{
    ImGui::DockBuilderDockWindow(name, node);
    const ImGuiID id = ImHashStr(name);
    if (ImGuiWindow* window = ImGui::FindWindowByID(id)) {
        window->DockOrder = order;
    }
    if (ImGuiWindowSettings* settings = ImGui::FindWindowSettingsByID(id)) {
        settings->DockOrder = order;
    }
}

// The tab in front of a node built in this frame (otherwise the last one to appear).
void selectTab(ImGuiID node, const char* name)
{
    if (ImGuiDockNode* dockNode = ImGui::DockBuilderGetNode(node)) {
        // A window's tab id, as ImGuiWindow's constructor makes it.
        dockNode->SelectedTabId = ImHashStr("#TAB", 0, ImHashStr(name));
    }
}

// Three columns (decided with the user, 2026-10-06, the right one retuned 2026-10-09):
// the Browser down the left, tall, as file managers have their trees, with Search as a
// tab behind it (Cmd/Ctrl+F brings it forward); the Playlist in the middle, as wide; and
// a narrower info column, the whole height, with Tune Info, Engine and Output as tabs.
void buildDefaultLayout(ImGuiID dockspace, ImVec2 size)
{
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, size);
    // 35 %, 35 %, 30 %. A split's far side keeps the dockspace's central node, which
    // stays in place as an empty hole when its panels are closed; other nodes give their
    // room to their neighbours. So the splits leave it to the Playlist, which is never
    // hidden with a side (the top bar's side buttons).
    ImGuiID browser = 0;
    ImGuiID others = 0;
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, 0.35f, &browser, &others);
    ImGuiID info = 0;
    ImGuiID playlist = 0;
    ImGui::DockBuilderSplitNode(others, ImGuiDir_Right, 0.30f / 0.65f, &info, &playlist);
    dockTab(browserPanelName, browser, 0);
    dockTab(searchPanelName, browser, 1);
    ImGui::DockBuilderDockWindow(playlistPanelName, playlist);
    dockTab(tuneInfoPanelName, info, 0);
    dockTab(enginePanelName, info, 1);
    dockTab(outputPanelName, info, 2);
    // Not a panel (see panelNames), but a HardSID Debug window that has a place goes back
    // to its default one with the rest; rebuilding the dockspace would leave it floating.
    const ImGuiID debugId = ImHashStr(usbSidDebugWindowId);
    if (ImGui::FindWindowByID(debugId) != nullptr ||
        ImGui::FindWindowSettingsByID(debugId) != nullptr) {
        dockTab(usbSidDebugWindowId, info, 3);
    }
    ImGui::DockBuilderFinish(dockspace);
    selectTab(browser, browserPanelName);
    selectTab(info, tuneInfoPanelName);
}

// ImGui gives a dockspace's size changes to its central node alone: the other panels
// keep their sizes in points. That left the Engine and Output column a 33 pt sliver in a
// 480 pt window, and Output absorbing all the extra room in a big one. Scaling every
// node's reference size with the dockspace keeps the proportions instead (the central
// node takes what's left, as before). User-dragged splitters set those same sizes, so
// they scale too.
void scaleDockSizes(ImGuiDockNode* node, ImVec2 scale)
{
    if (node == nullptr) {
        return;
    }
    node->SizeRef.x *= scale.x;
    node->SizeRef.y *= scale.y;
    scaleDockSizes(node->ChildNodes[0], scale);
    scaleDockSizes(node->ChildNodes[1], scale);
}

void statusSeparator()
{
    ImGui::SameLine();
    widgets::textDim("\xC2\xB7"); // middle dot
    ImGui::SameLine();
}

} // namespace

void MainWindow::editProfile(std::string id)
{
    editedProfile_ = std::move(id);
    dragged_.reset();
}

Commands MainWindow::draw(const PlayerSnapshot& player, const OutputView& output,
                          std::string_view notice, const LibraryView& library,
                          const ProfilesView& profiles, const HvscView& hvsc)
{
    Commands commands;
    externalPlayback_ = output.ultimateActive;

    if (player.tune != lastTune_) {
        // A new tune: the seek and error state of the old one don't apply.
        if (player.tune) {
            dismissedError_ = player.errorCount;
        }
        lastTune_ = player.tune;
        pendingSeekMs_.reset();
    }
    // Heard, or given up: relative seeks go from the audible position again.
    if (pendingSeekMs_ && !player.busy) {
        pendingSeekMs_.reset();
    }

    handleShortcuts(player, library, commands);
    // The menu bar and the status bar take their room from the viewport's edges; the top
    // bar and the dockspace share what's left.
    drawMenuBar(library, hvsc, commands);
    // For the HardSID menu's Save (#315): an entry to save to.
    playingFromPlaylist_ = library.playingList == PlayList::Playlist && library.playingEntry.has_value();
    drawStatusBar(player, output, notice, profiles, hvsc, commands);
    auto* viewport = static_cast<ImGuiViewportP*>(ImGui::GetMainViewport());
    const ImRect work = viewport->GetBuildWorkRect();
    const float barHeight = std::min(topBarHeight(), work.GetHeight());
    drawTopBar(player, library, work.Min, ImVec2(work.GetWidth(), barHeight), commands);
    const ImVec2 dockPos(work.Min.x, work.Min.y + barHeight);
    const ImVec2 dockSize(work.GetWidth(), std::max(1.0f, work.GetHeight() - barHeight));

    const ImGuiID dockspace = ImGui::GetID("MainDockSpace");
    const bool oldTransport = ImGui::FindWindowSettingsByID(ImHashStr(oldTransportName)) != nullptr;
    if (resetLayout_ || oldTransport || !layoutKnowsAllPanels(dockspace)) {
        buildDefaultLayout(dockspace, dockSize);
        if (oldTransport) {
            ImGui::ClearWindowSettings(oldTransportName);
        }
        resetLayout_ = false;
        showEngine_ = showOutput_ = true;
        showBrowser_ = showSearch_ = showTuneInfo_ = showPlaylists_ = true;
        hiddenGroups_.clear();
    }
    if (ImGuiDockNode* root = ImGui::DockBuilderGetNode(dockspace)) {
        // The first time, the size the layout was saved (or built) at.
        const ImVec2 from = dockWidth_ > 0.0f ? ImVec2(dockWidth_, dockHeight_) : root->Size;
        const ImVec2 to = dockSize;
        if (from.x > 0.0f && from.y > 0.0f && to.x > 0.0f && to.y > 0.0f &&
            (from.x != to.x || from.y != to.y)) {
            scaleDockSizes(root, ImVec2(to.x / from.x, to.y / from.y));
        }
        dockWidth_ = to.x;
        dockHeight_ = to.y;
    }
    // As DockSpaceOverViewport() does, under the top bar.
    {
        ImGui::SetNextWindowPos(dockPos);
        ImGui::SetNextWindowSize(dockSize);
        ImGui::SetNextWindowViewport(viewport->ID);
        constexpr ImGuiWindowFlags flags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
            ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
            ImGuiWindowFlags_NoSavedSettings;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("##DockHost", nullptr, flags);
        ImGui::PopStyleVar(3);
        ImGui::DockSpace(dockspace, ImVec2(0.0f, 0.0f));
        ImGui::End();
    }
    if (fillCentralNode(dockspace)) {
        redrawWithin(commands, 0.0);
    }

    if (openAdvanced_) {
        // In front, so what it opens can be seen (a docked tab behind another draws nothing).
        showEngine_ = true;
        ImGui::SetWindowFocus(enginePanelName);
    }
    if (showEngine_) {
        drawEngine(player, profiles, commands);
    }
    if (showOutput_) {
        drawOutput(player, output, commands);
    }
    if (showBrowser_) {
        browser_.draw(&showBrowser_, library, player, selection_, commands);
    }
    if (showSearch_) {
        SearchCommands search = search_.draw(&showSearch_, library, player, selection_);
        commands.search = std::move(search.search);
        if (search.play) {
            commands.playFile = std::move(search.play);
        }
        commands.openSettings = commands.openSettings || search.openSettings;
        if (search.like) {
            commands.like = std::move(search.like);
        }
        if (search.setTuneMarker) {
            commands.setTuneMarker = std::move(search.setTuneMarker);
        }
        if (!search.askTrash.empty()) {
            commands.askTrash = std::move(search.askTrash);
        }
        for (std::string& file : search.trashFiles) {
            commands.trashFiles.push_back(std::move(file));
        }
        commands.tunes.take(std::move(search.tunes));
        commands.show.take(std::move(search.show));
        if (search.addToPlaylist) {
            commands.addToPlaylist = std::move(search.addToPlaylist);
        }
        commands.refreshLibrary = commands.refreshLibrary || search.options.refresh;
        commands.rereadLibrary = commands.rereadLibrary || search.options.reread;
        if (search.options.browserFollowsSearch) {
            commands.browserFollowsSearch = search.options.browserFollowsSearch;
        }
        if (search.options.browserFollowsPlayback) {
            commands.browserFollowsPlayback = search.options.browserFollowsPlayback;
        }
        if (search.redrawIn) {
            redrawWithin(commands, *search.redrawIn);
        }
        commands.searchShown = std::move(search.shown);
    }
    // Last, so it shows what the Browser or Search selected in this frame.
    // The Browser's (and Search's) requests for the Playlist panel.
    if (commands.openPlaylist) {
        playlist_.openPlaylist(*commands.openPlaylist);
    }
    if (commands.askRenamePlaylist) {
        playlist_.askRename(*commands.askRenamePlaylist);
    }
    if (commands.askDeletePlaylist) {
        playlist_.askDelete(*commands.askDeletePlaylist);
    }
    if (!commands.askTrash.empty()) {
        askTrash(std::exchange(commands.askTrash, {}));
    }
    if (commands.tunes.askLength) {
        playlist_.askTuneLength(*std::exchange(commands.tunes.askLength, std::nullopt));
    }
    if (const auto ask = std::exchange(commands.askEntryLength, std::nullopt); ask && !ask->rows.empty()) {
        playlist_.askEntryLength(ask->playlist, ask->rows.front(), ask->ms.value_or(1));
    }
    // "Add to > New Playlist" too: the name first.
    if (commands.addToPlaylist && commands.addToPlaylist->newPlaylist) {
        commands.askNewPlaylist = std::move(commands.addToPlaylist->entries);
        commands.addToPlaylist.reset();
    }
    if (commands.askNewPlaylist) {
        playlist_.askNewPlaylist(std::move(*commands.askNewPlaylist));
        commands.askNewPlaylist.reset();
    }
    if (showPlaylists_) {
        playlist_.draw(&showPlaylists_, library, player, selection_, commands);
        // Its own rows' "Enter…" for a length everywhere, asked after the hand-over above.
        if (commands.tunes.askLength) {
            playlist_.askTuneLength(*std::exchange(commands.tunes.askLength, std::nullopt));
        }
    }
    // The Show menus, the Browser's and Search's too.
    applyShow(std::exchange(commands.show, {}));
    if (showTuneInfo_) {
        tuneInfo_.draw(&showTuneInfo_, library, player, selection_, commands);
        // Its values' Search items (#378).
        applyShow(std::exchange(commands.show, {}));
    }
    if (showFilterCurves_) {
        // The Engine panel's profile as it shows it: a slider being dragged, the draft, or
        // the playing profile before the panel has shown any.
        const Profile* edited = nullptr;
        if (dragged_) {
            edited = &*dragged_;
        } else if (profiles.profiles != nullptr) {
            edited = profiles.profiles->playable(editedProfile_.empty() ? profiles.playing.id
                                                                        : editedProfile_);
        }
        filterCurves_.draw(&showFilterCurves_, edited);
    }
    drawUsbSidDebug(output);
    drawSidChips(output, commands);
    // Its songs: a tune in the Browser, a playlist entry in its tab.
    applyShow(std::exchange(commands.show, {}));
    if (const auto entry = std::exchange(commands.showEntry, std::nullopt)) {
        playlist_.revealEntry(entry->playlist, entry->row);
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

    drawUltimateQuestion(output, commands);
    drawThemeBannerQuestion(commands);
    drawTrashQuestion(commands);
    drawSidFilesQuestion(commands);
    return commands;
}

void MainWindow::drawThemeMenu(Commands& commands)
{
    // The list is read again as the menu opens, so a theme folder just copied in shows up.
    // By id: ImGui asserts on a string id with AnyPopupLevel (the id is BeginMenu()'s, the
    // label's in this window).
    const bool wasOpen = ImGui::IsPopupOpen(ImGui::GetID("Theme"), ImGuiPopupFlags_AnyPopupLevel);
    if (!ImGui::BeginMenu("Theme")) {
        return;
    }
    if (!wasOpen) {
        commands.listThemes = true;
    }
    for (const ThemeEntry& theme : themes_) {
        ImGui::PushID(theme.id.c_str());
        const bool current = theme.id == currentTheme_;
        if (ImGui::MenuItem(theme.name.c_str(), nullptr, current, !themesLocked_ || current) &&
            !current) {
            commands.theme = theme.id;
        }
        if (themesLocked_ && !current) {
            widgets::setItemTooltip("Save or revert the theme being edited first");
            ImGui::PopID();
            continue;
        }
        if (!theme.author.empty() || theme.userTheme) {
            std::string tip = theme.author.empty() ? std::string() : "By " + theme.author;
            if (theme.userTheme) {
                tip += tip.empty() ? "In your themes folder" : ", in your themes folder";
            }
            widgets::setItemTooltip("%s", tip.c_str());
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Edit Theme\xE2\x80\xA6")) {
        commands.editTheme = true;
    }
    if (ImGui::MenuItem("Open Themes Folder")) {
        commands.openThemesFolder = true;
    }
    widgets::setItemTooltip("Where your own themes go: a folder each, with its theme.json");
    ImGui::EndMenu();
}

void redrawWithin(Commands& commands, double seconds)
{
    commands.redrawIn = commands.redrawIn ? std::min(*commands.redrawIn, seconds) : seconds;
}

bool fadingNow(const PlayerSnapshot& player)
{
    return player.fadeMs >= 1000 && player.tuneHeard && player.positionMs >= player.fadeStartMs &&
           player.positionMs < player.fadeStartMs + player.fadeMs;
}

std::string MainWindow::steadyText(SteadyText& steady, std::string now, const PlayerSnapshot& player,
                                   Commands& commands)
{
    constexpr double grace = 0.4;
    const bool transient = player.busy || player.activity == PlayerActivity::Loading ||
                           (player.tune && !player.tuneHeard);
    const double time = ImGui::GetTime();
    if (!transient) {
        steady.transientSince = -1.0;
        steady.shown = now;
        return now;
    }
    if (steady.transientSince < 0.0) {
        steady.transientSince = time;
    }
    if (time - steady.transientSince < grace && !steady.shown.empty()) {
        // The new text if it's still in between then.
        redrawWithin(commands, grace - (time - steady.transientSince));
        return steady.shown;
    }
    steady.shown = now;
    return now;
}

void MainWindow::drawThemeBannerQuestion(Commands& commands)
{
    constexpr const char* popup = "Theme banner";
    if (themeBannerQuestion_ && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        ImGui::OpenPopup(popup);
        themeBannerRemember_ = false;
    }
    if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    const auto answer = [&](bool use) {
        commands.useThemeBanner = use;
        commands.themeBannerRemember = themeBannerRemember_;
        themeBannerQuestion_.reset();
        ImGui::CloseCurrentPopup();
    };
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
    ImGui::Text("The %s theme has a banner of its own. Show it instead of flipSID's?",
                themeBannerQuestion_ ? themeBannerQuestion_->c_str() : "");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::Checkbox("Remember this choice", &themeBannerRemember_);
    widgets::setItemTooltip("For every theme with a banner. A banner of your own, set in "
                          "Settings, always wins over a theme's.");
    ImGui::Spacing();
    if (ImGui::Button("Use the theme's")) {
        answer(true);
    }
    ImGui::SameLine();
    if (ImGui::Button("Keep flipSID's") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        answer(false);
    }
    ImGui::EndPopup();
}

void MainWindow::drawSidFilesQuestion(Commands& commands)
{
    constexpr const char* popup = "SID files";
    // After any other question: it waits, it isn't urgent.
    if (sidFilesQuestion_ && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        ImGui::OpenPopup(popup);
    }
    if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    const auto answer = [&](bool open) {
        commands.openSidFiles = open;
        sidFilesQuestion_ = false;
        ImGui::CloseCurrentPopup();
    };
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    // Plain words (the user's request, 2026-12-13): what Yes does, and on Windows the
    // page that may open, since Windows lets only the user pick a default.
    ImGui::TextUnformatted("Make flipSID the default for SID files?");
    ImGui::Spacing();
    // All three: Windows claims each extension, macOS and Linux the type they map to.
    widgets::textDim("Double-clicking a .sid, .psid or .rsid file will then play it in flipSID.");
#ifdef _WIN32
    widgets::textDim("Windows may open Default apps for you to choose flipSID there.");
#endif
    widgets::textDim("Asked only once. You can do it later in Settings > System.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (ImGui::Button("Yes")) {
        answer(true);
    }
    ImGui::SameLine();
    // Not on a held key's repeat: an Escape that closed the question before must not
    // answer this one, which is never asked again.
    if (ImGui::Button("No") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        answer(false);
    }
    ImGui::EndPopup();
}

void MainWindow::drawTrashQuestion(Commands& commands)
{
    constexpr const char* popup = "Delete SID files";
    if (!trashQuestion_.empty() && !ImGui::IsPopupOpen(popup)) {
        ImGui::OpenPopup(popup);
    }
    if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    const std::size_t count = trashQuestion_.size();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
    if (count == 1) {
        ImGui::Text("Move \"%s\" to the %s?", trashQuestion_.front().name.c_str(), trashName);
    } else {
        ImGui::Text("Move these %zu SID files to the %s?", count, trashName);
    }
    ImGui::Spacing();
    // The files themselves, a dozen at most, so it's clear what goes.
    constexpr std::size_t shown = 12;
    for (std::size_t i = 0; i < std::min(count, shown); ++i) {
        widgets::textDim(trashQuestion_[i].file);
    }
    if (count > shown) {
        widgets::textDim("and " + std::to_string(count - shown) + " more");
    }
    ImGui::Spacing();
    ImGui::Text(count == 1 ? "It's deleted from the disk, not only from lists; the %s can give it back."
                           : "They're deleted from the disk, not only from lists; the %s can give them back.",
                trashName);
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    const std::string move = std::string("Move to ") + trashName;
    if (ImGui::Button(move.c_str())) {
        for (TrashFile& f : trashQuestion_) {
            commands.trashFiles.push_back(std::move(f.file));
        }
        trashQuestion_.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        trashQuestion_.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

namespace {

// A window's place among its node's tabs, live or saved; -1 when unknown.
short dockOrderOf(const char* name)
{
    if (const ImGuiWindow* window = ImGui::FindWindowByName(name)) {
        return window->DockOrder;
    }
    if (const ImGuiWindowSettings* settings = ImGui::FindWindowSettingsByID(ImHashStr(name))) {
        return settings->DockOrder;
    }
    return -1;
}

} // namespace

bool MainWindow::TabGroup::allShown() const
{
    return std::ranges::count(shown, false) == 0;
}

bool MainWindow::TabGroup::anyShown() const
{
    return std::ranges::count(shown, true) != 0;
}

bool MainWindow::willDraw(const char* window) const
{
    const std::pair<const char*, bool> known[] = {{browserPanelName, showBrowser_},
                                                  {searchPanelName, showSearch_},
                                                  {playlistPanelName, showPlaylists_},
                                                  {tuneInfoPanelName, showTuneInfo_},
                                                  {enginePanelName, showEngine_},
                                                  {outputPanelName, showOutput_},
                                                  {filterCurvesPanelName, showFilterCurves_},
                                                  {sidChipsWindowName, showSidChips_}};
    for (const auto& [name, shown] : known) {
        if (std::strcmp(window, name) == 0) {
            return shown;
        }
    }
    if (std::string_view(window).ends_with(usbSidDebugWindowId)) {
        return !usbSidDebug_.empty();
    }
    return true; // not ours to hide
}

bool MainWindow::fillCentralNode(ImGuiID dockspace)
{
    // The dockspace's central node stays as an empty hole when its windows close, where
    // every other node gives its room to its neighbours: ImGui keeps it so a dockspace
    // always has a node to dock into. With the Playlist (the default layout's central
    // node) hideable and movable, the flag goes to a node that shows windows instead,
    // the last focused one when it does, as ImGui itself moves it when a node tree is
    // dropped onto the central node. The empty node stays, invisible, with the windows'
    // DockId still pointing at it, so a hidden window comes back where it was.
    ImGuiDockNode* root = ImGui::DockBuilderGetNode(dockspace);
    if (root == nullptr || root->IsLeafNode()) {
        return false;
    }
    // A node's windows are what it had last frame: one hidden this frame leaves it a
    // frame later. Going by what this frame draws, the flag moves in the frame the
    // panel goes, and the frame asked for shows the layout without it.
    const auto drawn = [this](const ImGuiDockNode* node) {
        for (const ImGuiWindow* window : node->Windows) {
            if (willDraw(window->Name)) {
                return true;
            }
        }
        return false;
    };
    const auto leafWithWindows = [&](auto& self, ImGuiDockNode* node) -> ImGuiDockNode* {
        if (node == nullptr) {
            return nullptr;
        }
        if (node->IsLeafNode()) {
            return drawn(node) ? node : nullptr;
        }
        if (ImGuiDockNode* found = self(self, node->ChildNodes[0])) {
            return found;
        }
        return self(self, node->ChildNodes[1]);
    };
    ImGuiDockNode* central = root->CentralNode;
    if (central != nullptr && (!central->IsLeafNode() || drawn(central))) {
        return false;
    }
    ImGuiDockNode* to = ImGui::DockContextFindNodeByID(ImGui::GetCurrentContext(), root->LastFocusedNodeId);
    if (to == nullptr || !to->IsLeafNode() || !drawn(to) || ImGui::DockNodeGetRootNode(to) != root) {
        to = leafWithWindows(leafWithWindows, root);
    }
    if (to == nullptr || to == central) {
        return false; // every node empty: the hole is the whole dockspace anyway
    }
    if (central != nullptr) {
        central->SetLocalFlags(central->LocalFlags & ~ImGuiDockNodeFlags_CentralNode);
    }
    to->SetLocalFlags(to->LocalFlags | ImGuiDockNodeFlags_CentralNode);
    root->CentralNode = to;
    ImGui::MarkIniSettingsDirty();
    return true;
}

std::vector<MainWindow::TabGroup> MainWindow::tabGroups() const
{
    struct Tab {
        const char* name;
        std::string label;
        bool shown;
    };
    std::vector<Tab> tabs = {
        {browserPanelName, browserPanelName, showBrowser_},
        {searchPanelName, searchPanelName, showSearch_},
        {playlistPanelName, playlistPanelTitle, showPlaylists_},
        {tuneInfoPanelName, tuneInfoPanelName, showTuneInfo_},
        {enginePanelName, enginePanelName, showEngine_},
        {outputPanelName, outputPanelName, showOutput_},
        {filterCurvesPanelName, filterCurvesPanelName, showFilterCurves_},
        {sidChipsWindowName, sidChipsWindowName, showSidChips_},
    };
    // The HardSID Debug window (#342) while there is one, open or hidden from here.
    if (!usbSidDebug_.empty() || !usbSidDebugHidden_.empty()) {
        std::string label = "Debug";
        if (const ImGuiWindow* window = ImGui::FindWindowByName(usbSidDebugWindowId)) {
            label.assign(window->Name, static_cast<std::size_t>(ImGui::FindRenderedTextEnd(window->Name) - window->Name));
        }
        tabs.push_back({usbSidDebugWindowId, label, !usbSidDebug_.empty()});
    }
    std::vector<TabGroup> groups;
    for (const Tab& tab : tabs) {
        const ImGuiID nodeId = widgets::dockNodeOf(tab.name);
        // The placeless each on their own: nothing says they'd open together.
        auto group = nodeId == 0 ? groups.end()
                                 : std::ranges::find_if(groups, [&](const TabGroup& g) { return g.node == nodeId; });
        if (group == groups.end()) {
            TabGroup made;
            made.node = nodeId;
            if (const ImGuiDockNode* node = nodeId != 0 ? ImGui::DockBuilderGetNode(nodeId) : nullptr) {
                made.floating = ImGui::DockNodeGetRootNode(const_cast<ImGuiDockNode*>(node))->IsFloatingNode();
            }
            groups.push_back(std::move(made));
            group = std::prev(groups.end());
        }
        group->tabs.emplace_back(tab.name);
        group->labels.push_back(tab.label);
        group->shown.push_back(tab.shown);
    }
    // Each group's tabs in their tab order, when it's known (hidden tabs keep theirs).
    for (TabGroup& group : groups) {
        std::vector<std::size_t> order(group.tabs.size());
        std::iota(order.begin(), order.end(), 0);
        std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) {
            const short oa = dockOrderOf(group.tabs[a].c_str());
            const short ob = dockOrderOf(group.tabs[b].c_str());
            return (oa < 0 ? SHRT_MAX : oa) < (ob < 0 ? SHRT_MAX : ob);
        });
        TabGroup sorted = group;
        for (std::size_t i = 0; i < order.size(); ++i) {
            sorted.tabs[i] = group.tabs[order[i]];
            sorted.labels[i] = group.labels[order[i]];
            sorted.shown[i] = group.shown[order[i]];
        }
        group = std::move(sorted);
    }
    // Docked groups left to right, then top to bottom; floating ones after them; the
    // placeless last.
    const auto key = [](const TabGroup& group) {
        const ImGuiDockNode* node = group.node != 0 ? ImGui::DockBuilderGetNode(group.node) : nullptr;
        const int kind = group.node == 0 ? 2 : group.floating ? 1 : 0;
        return std::tuple(kind, node != nullptr ? std::round(node->Pos.x) : 0.0f,
                          node != nullptr ? std::round(node->Pos.y) : 0.0f);
    };
    std::ranges::stable_sort(groups, [&](const TabGroup& a, const TabGroup& b) { return key(a) < key(b); });
    return groups;
}

void MainWindow::showTab(std::string_view name, bool show)
{
    const std::pair<const char*, bool*> known[] = {{browserPanelName, &showBrowser_},
                                                   {searchPanelName, &showSearch_},
                                                   {playlistPanelName, &showPlaylists_},
                                                   {tuneInfoPanelName, &showTuneInfo_},
                                                   {enginePanelName, &showEngine_},
                                                   {outputPanelName, &showOutput_},
                                                   {filterCurvesPanelName, &showFilterCurves_},
                                                   {sidChipsWindowName, &showSidChips_}};
    for (const auto& [panel, shown] : known) {
        if (name == panel) {
            *shown = show;
            return;
        }
    }
    if (name == usbSidDebugWindowId) {
        // Hidden, the app is asked for no values; shown again, its tab is where it was, in
        // front or not (no focus asked for).
        if (!show && !usbSidDebug_.empty()) {
            usbSidDebugHidden_ = std::exchange(usbSidDebug_, {});
        } else if (show && usbSidDebug_.empty()) {
            usbSidDebug_ = std::exchange(usbSidDebugHidden_, {});
        }
    }
}

void MainWindow::showGroup(ImGuiID node, bool show)
{
    for (const TabGroup& group : tabGroups()) {
        if (group.node != node) {
            continue;
        }
        if (!show) {
            std::vector<std::string> was;
            for (std::size_t i = 0; i < group.tabs.size(); ++i) {
                if (group.shown[i]) {
                    was.push_back(group.tabs[i]);
                }
                showTab(group.tabs[i], false);
            }
            // Hidden already (a tab opened into it meanwhile, the Debug window by its
            // button): the ones remembered then come back too.
            std::vector<std::string>& remembered = hiddenGroups_[node];
            for (std::string& tab : was) {
                if (std::ranges::find(remembered, tab) == remembered.end()) {
                    remembered.push_back(std::move(tab));
                }
            }
            return;
        }
        // Back as they were; all of them when none is remembered (closed one by one, or
        // hidden in an earlier run), or when some show already.
        const auto found = hiddenGroups_.find(node);
        const bool all = found == hiddenGroups_.end() || found->second.empty() || group.anyShown();
        for (const std::string& tab : group.tabs) {
            if (all || std::ranges::find(found->second, tab) != found->second.end()) {
                showTab(tab, true);
            }
        }
        hiddenGroups_.erase(node);
        return;
    }
}

void MainWindow::toggleBrowserSearch(const LibraryView& library)
{
    if (library.index == nullptr) {
        return;
    }
    const ImGuiWindow* nav = ImGui::GetCurrentContext()->NavWindow;
    const bool inBrowser = nav != nullptr && std::strcmp(nav->RootWindow->Name, browserPanelName) == 0;
    const auto tune = selection_.selected() ? findSelectedTune(*library.index, *selection_.selected()) : std::nullopt;
    if (inBrowser && backToPlaylist_) {
        showPlaylists_ = true;
        ImGui::SetWindowFocus(playlistPanelName);
        playlist_.focusList();
    } else if (inBrowser) {
        showSearch_ = true;
        search_.showTune(tune ? library.index->tune(*tune).md5 : library::Md5{});
    } else if (tune) {
        showInBrowser(*tune);
    }
}

void MainWindow::showInBrowser(std::uint32_t tune)
{
    showBrowser_ = true;
    browser_.reveal(tune);
}

void MainWindow::setBrowserFilter(std::string_view text)
{
    browser_.setFilterText(text);
}

std::map<std::string, bool> MainWindow::panelVisibility() const
{
    return {{enginePanelName, showEngine_},
            {outputPanelName, showOutput_},
            {browserPanelName, showBrowser_},
            {searchPanelName, showSearch_},
            {tuneInfoPanelName, showTuneInfo_},
            {playlistPanelTitle, showPlaylists_},
            {filterCurvesPanelName, showFilterCurves_}};
}

void MainWindow::setPanelVisibility(const std::map<std::string, bool>& panels)
{
    const std::pair<const char*, bool*> known[] = {{enginePanelName, &showEngine_},
                                                   {outputPanelName, &showOutput_},
                                                   {browserPanelName, &showBrowser_},
                                                   {searchPanelName, &showSearch_},
                                                   {tuneInfoPanelName, &showTuneInfo_},
                                                   {playlistPanelTitle, &showPlaylists_},
                                                   {filterCurvesPanelName, &showFilterCurves_}};
    for (const auto& [name, show] : known) {
        if (const auto found = panels.find(name); found != panels.end()) {
            *show = found->second;
        }
    }
}

void MainWindow::closeFrontPlaylist()
{
    // A copy: closing changes which playlist is in front.
    const std::string id = playlist_.activePlaylist();
    playlist_.closePlaylist(id);
}

void MainWindow::handleShortcuts(const PlayerSnapshot& player, const LibraryView& library,
                                 Commands& commands)
{
    const LikedSongs* liked = library.liked.get();
    // Global routes: they work whichever panel has focus, but a focused text field that
    // claims the chord still gets it first.
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, ImGuiInputFlags_RouteGlobal)) {
        commands.openFile = true;
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Comma, ImGuiInputFlags_RouteGlobal)) {
        commands.openSettings = true;
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Q, ImGuiInputFlags_RouteGlobal)) {
        commands.quit = true;
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F, ImGuiInputFlags_RouteGlobal)) {
        showSearch_ = true;
        search_.focus();
    }
    // The selected tune in the Browser, which comes to the front (#407); from the Browser,
    // back to the playlist or Search, whichever had the keys last (#411, user decisions
    // 2026-10-25).
    if (const ImGuiWindow* nav = ImGui::GetCurrentContext()->NavWindow; nav != nullptr) {
        if (std::strcmp(nav->RootWindow->Name, playlistPanelName) == 0) {
            backToPlaylist_ = true;
        } else if (std::strcmp(nav->RootWindow->Name, searchPanelName) == 0) {
            backToPlaylist_ = false;
        }
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_B, ImGuiInputFlags_RouteGlobal)) {
        toggleBrowserSearch(library);
    }

    // The Settings and HVSC windows, forms, keep their keys: Tab between fields, Space on a
    // button, Escape to close them. So do popups (go to a time).
    const ImGuiWindow* focused = ImGui::GetCurrentContext()->NavWindow;
    const bool form = (focused != nullptr && focused->RootWindow != nullptr &&
                       (std::strcmp(focused->RootWindow->Name, settingsWindowName) == 0 ||
                        std::strcmp(focused->RootWindow->Name, hvscWindowName) == 0 ||
                        std::strcmp(focused->RootWindow->Name, aboutWindowName) == 0)) ||
                      ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
    // Tab goes round the lists and their filter boxes, from a filter box being typed in too.
    // The key itself is claimed (not a shortcut's route), or ImGui's navigation would take
    // Shift+Tab, which it reads from the key alone; a form gets it back.
    const ImGuiID tabOwner = ImGui::GetID("##tabStops");
    ImGui::SetKeyOwner(ImGuiKey_Tab, form ? ImGuiKeyOwner_NoOwner : tabOwner);
    if (form) {
        return;
    }
    // The playlist tab in front, as Cmd+W closes a tab elsewhere. Not over a form or a
    // popup (above), where it would close something the user isn't looking at.
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_W, ImGuiInputFlags_RouteGlobal)) {
        closeFrontPlaylist();
    }
    // Read past any owner: a filter box being typed in claims every key while it's active.
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, ImGuiInputFlags_Repeat, ImGuiKeyOwner_Any) && !ImGui::GetIO().KeyCtrl &&
        !ImGui::GetIO().KeyAlt && !ImGui::GetIO().KeySuper) {
        cycleFocus(ImGui::GetIO().KeyShift ? -1 : 1);
    }
    // The player's single keys. While text is being typed they edit the text instead.
    if (ImGui::GetIO().WantTextInput) {
        return;
    }
    // Over ImGui's keyboard navigation, which would otherwise take Space to press the
    // focused button and the arrows to move between widgets: these routes make the player
    // the keys' owner, and navigation only reads unowned keys. Tab is navigation's again
    // (it compared the engines until 2026-10-06; the Engine panel has a button for that).
    constexpr ImGuiInputFlags keys = ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_RouteOverFocused;
    // A mode, like the engine: it works without a tune too.
    if (ImGui::Shortcut(ImGuiKey_F, keys)) {
        commands.playForever = !player.songEnd.playForever;
    }
    // Like or unlike the subtune that's heard (Liked Songs).
    if (ImGui::Shortcut(ImGuiKey_L, keys)) {
        commands.like = toggledLike(player, liked);
    }
    const bool loaded = player.tune != nullptr;
    // An Ultimate device can't pause (DESIGN §7.1), so Space only starts playback then.
    if (ImGui::Shortcut(ImGuiKey_Space, keys)) {
        if (library.resume) {
            // Nothing loaded or stopped: on from where listening stopped in the tab in
            // front (#371).
            commands.playEntry = Commands::EntryRef{library.resume->playlist, library.resume->row};
        } else if (loaded && !(externalPlayback_ && player.state == PlayState::Playing)) {
            commands.playPause = true;
        }
    }
    // Left and Right give way to a panel that has the focus and wants them (the Browser
    // opens and closes folders with them); everywhere else they're the player's.
    constexpr ImGuiInputFlags arrows = ImGuiInputFlags_RouteGlobal;
    if (ImGui::Shortcut(ImGuiKey_LeftArrow, arrows) && loaded) {
        commands.previousSubtune = true;
    }
    if (ImGui::Shortcut(ImGuiKey_RightArrow, arrows) && loaded) {
        commands.nextSubtune = true;
    }
    // Cmd/Ctrl+Left and Right: what the top bar's Previous and Next do (user request
    // 2026-11-12): the playlist's entries while it plays, else the subtunes.
    const bool inPlaylist = library.playingList == PlayList::Playlist;
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_LeftArrow, keys) && loaded) {
        (inPlaylist ? commands.previousEntry : commands.previousSubtune) = true;
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_RightArrow, keys) && loaded) {
        (inPlaylist ? commands.nextEntry : commands.nextSubtune) = true;
    }
    // Held down, these repeat: the player drops the seeks it hasn't started yet.
    // Nor seek.
    const bool canSeek = loaded && !externalPlayback_;
    if (ImGui::Shortcut(ImGuiMod_Shift | ImGuiKey_LeftArrow, keys | ImGuiInputFlags_Repeat) && canSeek) {
        seekBy(player, -seekStepMs, commands);
    }
    if (ImGui::Shortcut(ImGuiMod_Shift | ImGuiKey_RightArrow, keys | ImGuiInputFlags_Repeat) && canSeek) {
        seekBy(player, seekStepMs, commands);
    }
    // Escape also closes popups and cancels a drag: only when nothing else wants it.
    const bool escapeFree = !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
                            !ImGui::IsAnyItemActive();
    if (escapeFree && ImGui::Shortcut(ImGuiKey_Escape, keys) && loaded &&
        player.state != PlayState::Stopped) {
        commands.stop = true;
    }
}

void MainWindow::cycleFocus(int step)
{
    // 0 the Browser's filter, 1 its list, 2 the Playlist's filter, 3 its list.
    constexpr int stops = 4;
    const auto shown = [this](int stop) {
        return stop < 2 ? showBrowser_ : showPlaylists_ && (stop == 3 || playlist_.hasFilter());
    };
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    int current = -1;
    const ImGuiWindow* focused = g.NavWindow != nullptr ? g.NavWindow->RootWindow : nullptr;
    for (const auto& [name, first] : {std::pair{browserPanelName, 0}, std::pair{playlistPanelName, 2}}) {
        if (focused != nullptr && std::strcmp(focused->Name, name) == 0) {
            ImGuiWindow* window = ImGui::FindWindowByName(name);
            const bool inFilter = g.ActiveId != 0 && window != nullptr && g.ActiveId == window->GetID("##filter");
            current = inFilter ? first : first + 1;
        }
    }
    int next = current < 0 ? (step > 0 ? -1 : 0) : current;
    for (int i = 0; i < stops; ++i) {
        next = (next + step + stops) % stops;
        if (shown(next)) {
            break;
        }
    }
    if (!shown(next)) {
        return;
    }
    // A filter box being typed in lets go: focusing a window doesn't end the edit of a box
    // in the same panel.
    ImGui::ClearActiveID();
    if (next < 2) {
        ImGui::SetWindowFocus(browserPanelName); // in front of Search, if it was behind it
        if (next == 0) {
            browser_.focusFilter();
        } else {
            browser_.focusList();
        }
    } else {
        ImGui::SetWindowFocus(playlistPanelName);
        if (next == 2) {
            playlist_.focusFilter();
        } else {
            playlist_.focusList();
        }
    }
}

void MainWindow::seekBy(const PlayerSnapshot& player, std::int64_t deltaMs, Commands& commands)
{
    std::optional<std::uint64_t> pending = pendingSeekMs_;
    if (!pending && player.activity == PlayerActivity::Seeking) {
        pending = player.seekTargetMs;
    }
    const std::uint64_t target = relativeSeekTarget(player.positionMs, pending, deltaMs);
    commands.seekMs = target;
    pendingSeekMs_ = target;
}

void MainWindow::applyShow(const ShowRequests& show)
{
    if (show.inBrowser) {
        showInBrowser(*show.inBrowser);
    }
    if (show.author || show.folder || show.text || show.year) {
        // Just that filter (or those words): all of them.
        library::SearchFilters filters;
        filters.folder = show.folder.value_or(std::string());
        filters.author = show.author.value_or(std::string());
        filters.minYear = filters.maxYear = show.year.value_or(0);
        showSearch_ = true;
        search_.focus();
        search_.setText(show.text.value_or(std::string()));
        search_.setFilters(std::move(filters));
    }
}

void MainWindow::drawMenuBar(const LibraryView& library, const HvscView& hvsc, Commands& commands)
{
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open\xE2\x80\xA6", widgets::shortcutLabel('O'))) {
            commands.openFile = true;
        }
        if (ImGui::MenuItem("Import Playlist\xE2\x80\xA6")) {
            commands.importPlaylist = true;
        }
        widgets::setItemTooltip("Make playlists from .m3u files; they can be dropped on the window too");
        exportPlaylistMenu({}, true, commands);
        if (tuneExportRunning_) {
            if (ImGui::MenuItem("Cancel Tune Export")) {
                commands.cancelTuneExport = true;
            }
            widgets::setItemTooltip("Stops the export; the file isn't written");
        } else {
            if (ImGui::MenuItem("Export Tune as WAV\xE2\x80\xA6", nullptr, false,
                                tuneExportAvailable_)) {
                commands.exportTune = true;
            }
            widgets::setItemTooltip(
                "Writes the playing subtune to a WAV file as it's heard: its profile, dual SID "
                "and stereo, to its song length with the fade-out. Faster than real time; "
                "the volume isn't applied");
        }
        if (ImGui::MenuItem("Reload Playlists from Disk")) {
            commands.reloadPlaylists = true;
        }
        widgets::setItemTooltip("Read the playlists folder again: files added, changed or removed outside "
                              "flipSID");
        if (ImGui::MenuItem("Close Playlist Tab", widgets::shortcutLabel('W'), false,
                            !playlist_.activePlaylist().empty())) {
            closeFrontPlaylist();
        }
        if (ImGui::MenuItem("Search Library\xE2\x80\xA6", widgets::shortcutLabel('F'))) {
            showSearch_ = true;
            search_.focus();
        }
        if (ImGui::MenuItem("Refresh Library")) {
            commands.refreshLibrary = true;
        }
        widgets::setItemTooltip("Look through the collection again for new and changed tunes");
        if (ImGui::MenuItem("High Voltage SID Collection (HVSC)\xE2\x80\xA6")) {
            commands.openHvsc = true;
        }
        widgets::setItemTooltip("Download the High Voltage SID Collection, or update it to a new release");
        if (ImGui::MenuItem("Settings\xE2\x80\xA6", widgets::shortcutLabel(','))) {
            commands.openSettings = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", widgets::shortcutLabel('Q'))) {
            commands.quit = true;
        }
        ImGui::EndMenu();
    }
    if (openViewMenu_) {
        openViewMenu_ = false;
        ImGui::OpenPopup("View");
    }
    if (ImGui::BeginMenu("View")) {
        // The layout's tab groups (#471), each with All and its tabs; a group of one tab
        // is that tab's item; the windows without a place (Filter curves and SID Chips
        // until they're docked) last, after a line.
        bool placed = true;
        for (const TabGroup& group : tabGroups()) {
            if (placed && group.node == 0) {
                placed = false;
                ImGui::Separator();
            }
            if (group.tabs.size() == 1) {
                bool shown = group.shown.front();
                if (ImGui::MenuItem(group.labels.front().c_str(), nullptr, &shown)) {
                    showTab(group.tabs.front(), shown);
                }
                continue;
            }
            std::string title;
            for (const std::string& label : group.labels) {
                title += (title.empty() ? "" : ", ") + label;
            }
            if (group.floating) {
                title += " (floating)";
            }
            ImGui::PushID(static_cast<int>(group.node));
            if (!openViewGroup_.empty() && std::ranges::find(group.tabs, openViewGroup_) != group.tabs.end()) {
                openViewGroup_.clear();
                ImGui::OpenPopup(title.c_str());
            }
            if (ImGui::BeginMenu(title.c_str())) {
                bool all = group.allShown();
                if (ImGui::MenuItem("All", nullptr, &all)) {
                    showGroup(group.node, all);
                }
                ImGui::Separator();
                for (std::size_t i = 0; i < group.tabs.size(); ++i) {
                    bool shown = group.shown[i];
                    if (ImGui::MenuItem(group.labels[i].c_str(), nullptr, &shown)) {
                        showTab(group.tabs[i], shown);
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        drawThemeMenu(commands);
        if (ImGui::MenuItem("Reset Layout")) {
            resetLayout_ = true;
        }
        ImGui::Separator();
        // At the end, where it was looked for (user request 2026-10-25), not in Settings.
        if (ImGui::MenuItem("Mark Covers", nullptr, library.markCovers)) {
            commands.markCovers = !library.markCovers;
        }
        widgets::setItemTooltip("A small star in the lists after a subtune that STIL says covers another "
                              "tune, and after a tune whose only subtune does");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("About flipSID\xE2\x80\xA6")) {
            commands.openAbout = true;
        }
        if (ImGui::MenuItem("HardSID USB Help\xE2\x80\xA6")) {
            commands.openHardsidHelp = HardSidHelpTopic::Access;
        }
        widgets::setItemTooltip("What the system needs before flipSID may open a HardSID, and what to "
                              "do when audio keeps dropping out beside one");
#if defined(__linux__)
        // Linux only (#200): Windows raises the threads with no setup (#426, #448); macOS
        // gets QoS, and whether it needs more is #427.
        if (ImGui::MenuItem("Playback Priority Help\xE2\x80\xA6")) {
            commands.openPriorityHelp = true;
        }
        widgets::setItemTooltip("Whether this system lets flipSID's audio threads run at real-time priority, "
                              "and the one-time setup that allows it, so a busy computer doesn't make "
                              "playback skip");
#endif
        if (ImGui::MenuItem("Open User Files Folder")) {
            commands.openUserFolder = true;
        }
        widgets::setItemTooltip("Settings, playlists, Liked Songs, profiles and overrides");
        if (ImGui::MenuItem("Open Playlists Folder")) {
            commands.openPlaylistsFolder = true;
        }
        widgets::setItemTooltip("A playlist file is read when flipSID starts, and with File > Reload Playlists from Disk");
        const bool hvscFolder = !hvsc.collection.empty() && !hvsc.collectionMissing;
        if (ImGui::MenuItem("Open HVSC Folder", nullptr, false, hvscFolder)) {
            commands.openHvscFolder = true;
        }
        widgets::setItemTooltip("%s", hvscFolder ? "The SID collection set in Settings > HVSC"
                              : hvsc.collection.empty() ? "No HVSC folder is set (Settings > HVSC)"
                                                        : "The HVSC folder isn't there: moved or deleted?");
        if (ImGui::MenuItem("Open Log Folder")) {
            commands.openLogFolder = true;
        }
        widgets::setItemTooltip("For a problem report: the log of this run and of the one before");
        ImGui::Separator();
        if (ImGui::MenuItem("Report a Bug or Idea\xE2\x80\xA6")) {
            // As TextLinkOpenURL() does: the SDL3 backend opens it with SDL_OpenURL.
            if (ImGuiPlatformIO& platform = ImGui::GetPlatformIO(); platform.Platform_OpenInShellFn) {
                platform.Platform_OpenInShellFn(ImGui::GetCurrentContext(), issuesUrl);
            }
        }
        widgets::setItemTooltip("Opens flipSID's GitLab issues in the browser: %s", issuesUrl);
        ImGui::EndMenu();
    }
#ifndef NDEBUG
    // FLIPSID_NO_DEBUG_MENU=1: screenshots from a debug build (which has the hooks for
    // them) without the menu a release build doesn't have.
    static const bool debugMenu = [] {
        const char* off = std::getenv("FLIPSID_NO_DEBUG_MENU");
        return off == nullptr || *off != '1';
    }();
    if (debugMenu && ImGui::BeginMenu("Debug")) {
        ImGui::MenuItem("ImGui Demo", nullptr, &debugWindows.demo);
        ImGui::MenuItem("ImGui Metrics", nullptr, &debugWindows.metrics);
        ImGui::MenuItem("Style Editor", nullptr, &debugWindows.styleEditor);
        ImGui::EndMenu();
    }
#endif
    ImGui::EndMainMenuBar();
}

// One item per active output, in a fixed order (DESIGN §5, #333): the emulation while this
// computer plays it, each active Ultimate, each ticked HardSID entry. While a tune plays
// that is where it plays; with nothing playing, it is every output that is on.
void MainWindow::drawStatusOutputs(const PlayerSnapshot& player, const OutputView& output,
                                   const ProfilesView& profiles, Commands& commands)
{
    const auto item = [](const std::string& text, const ImVec4* color) {
        if (color != nullptr) {
            ImGui::PushStyleColor(ImGuiCol_Text, *color);
        }
        const bool clicked = ImGui::Selectable(text.c_str(), false, ImGuiSelectableFlags_None,
                                               ImGui::CalcTextSize(text.c_str(), nullptr, true));
        if (color != nullptr) {
            ImGui::PopStyleColor();
        }
        return clicked;
    };
    const ImVec4 warning = themeColor(Color::Warning);
    const ImVec4 error = widgets::errorColor();
    bool any = false;
    // Nothing plays: the bar lists what is ticked, since no tune says where it plays.
    const bool idle = player.state == PlayState::Empty || player.state == PlayState::Stopped;

    // The emulation: the profile's name; what it means (chips, clock, engine and the
    // reasons) in the tooltip. A click shows the profile in the Engine panel.
    if (output.localOutput && output.open && !output.silent) {
        any = true;
        statusSeparator();
        // Stopped, the profile's name would say what played, not what plays (user
        // request, 2026-10-12): the item is as with nothing loaded.
        const PlayingStatus playing =
            idle ? playingStatus(PlayerSnapshot{}, {}) : playingStatus(player, profiles.playing);
        const bool comparing = !profiles.playing.comparingId.empty() && player.tuneHeard && !idle;
        if (item(playing.line, comparing ? &warning : nullptr)) {
            showEngine_ = true;
            ImGui::SetWindowFocus(enginePanelName);
            // The profile heard: the compared one while comparing.
            if (!profiles.playing.comparingId.empty()) {
                editProfile(std::string(profiles.playing.comparingId));
            } else if (!profiles.playing.id.empty()) {
                editProfile(std::string(profiles.playing.id));
            }
        }
        std::string details = playing.details;
        if (output.sampleRate != 0) {
            details += "\nSample rate: " + sampleRateText(output.sampleRate);
            if (output.deviceSampleRate != 0 && output.deviceSampleRate != output.sampleRate) {
                details += " (the device runs at " + sampleRateText(output.deviceSampleRate) +
                           ", and miniaudio converts" +
                           (output.rateChangePending ? " until the next tune, subtune, stop or seek)"
                                                     : ")");
            }
        }
        widgets::setItemTooltip("%s", details.c_str());
    }

    for (std::size_t i = 0; i < output.ultimateDevices.size(); ++i) {
        const OutputView::UltimateDevice& device = output.ultimateDevices[i];
        // Where the tune plays, not what is ticked: the Output panel's row has the rest.
        if (!device.settings->active || (device.state != "Playing" && !idle)) {
            continue;
        }
        any = true;
        statusSeparator();
        const std::string& name = device.settings->name.empty() ? device.settings->host
                                                                : device.settings->name;
        const StatusItem text =
            ultimateStatusItem(name, device.state, device.message, player.sidCount);
        ImGui::PushID(static_cast<int>(i));
        if (item(text.text, device.problem ? &error : nullptr)) {
            showOutputPanel();
            deviceSelected_ = device.settings->id;
            deviceScroll_ = true;
        }
        ImGui::PopID();
        widgets::setItemTooltip("%s", text.tooltip.c_str());
    }

    for (const OutputView::UsbSidDevice& device : output.usbSidDevices) {
        if (device.statusText.empty() || (!device.statusPlays && !idle)) {
            continue;
        }
        any = true;
        statusSeparator();
        constexpr const char* menu = "##playOn";
        ImGui::PushID(device.settings->id.c_str());
        const bool asked = playOnMenuAsked_ == device.settings->id;
        if (item(std::string(device.statusText), device.statusProblem   ? &error
                                                 : device.statusWarning ? &warning
                                                                        : nullptr) ||
            asked) {
            ImGui::OpenPopup(menu);
            playOnMenuAsked_.clear();
        }
        // Above the item: the bar is the window's last line.
        const ImVec2 corner = ImGui::GetItemRectMin();
        if (!ImGui::IsPopupOpen(menu)) {
            widgets::setItemTooltip("%.*s", static_cast<int>(device.statusTooltip.size()),
                                  device.statusTooltip.data());
        }
        ImGui::SetNextWindowPos(corner, ImGuiCond_Appearing, ImVec2(0.0f, 1.0f));
        if (ImGui::BeginPopup(menu)) {
            // The quick SID switch: the socket the tune's first SID plays on, at once.
            ImGui::TextDisabled("Play on");
            ImGui::Separator();
            for (const OutputView::UsbSidDevice::PlayOnChoice& choice : device.playOnChoices) {
                const std::string label(choice.label);
                if (ImGui::MenuItem(label.c_str(), nullptr, choice.current) && !choice.current) {
                    commands.usbSidPlayOn =
                        Commands::UsbSidPlayOn{device.settings->id, choice.playOn};
                }
            }
            // The other ticked units' SIDs (#315, part 2): the tune moves to that unit.
            for (const OutputView::UsbSidDevice& other : output.usbSidDevices) {
                if (!other.settings->active || other.settings->id == device.settings->id) {
                    continue;
                }
                const std::string name =
                    other.settings->name.empty() ? std::string(usbSidKindLabel(other.settings->kind)) : other.settings->name;
                ImGui::PushID(other.settings->id.c_str());
                ImGui::Separator();
                ImGui::TextDisabled("%s", name.c_str());
                for (const OutputView::UsbSidDevice::PlayOnChoice& choice : other.playOnChoices) {
                    if (choice.playOn == 0) {
                        continue;
                    }
                    const std::string label(choice.label);
                    if (ImGui::MenuItem(label.c_str(), nullptr, choice.current)) {
                        commands.usbSidPlayOn = Commands::UsbSidPlayOn{other.settings->id, choice.playOn};
                    }
                }
                ImGui::PopID();
            }
            // A switch holds for this session only (#315); Save keeps it for the tune.
            const bool switched = device.settings->playOn != 0;
            ImGui::Separator();
            if (ImGui::BeginMenu("Save for", switched && player.tune != nullptr)) {
                if (ImGui::MenuItem("This Tune Everywhere")) {
                    commands.saveSidChoice = Commands::SidChoiceScope::Tune;
                }
                widgets::setItemTooltip("Every subtune of it, wherever it plays");
                if (ImGui::MenuItem("This Subtune Everywhere", nullptr, false, player.tune->subtunes > 1)) {
                    commands.saveSidChoice = Commands::SidChoiceScope::Subtune;
                }
                if (ImGui::MenuItem("This Playlist Entry", nullptr, false, playingFromPlaylist_)) {
                    commands.saveSidChoice = Commands::SidChoiceScope::Entry;
                }
                ImGui::EndMenu();
            }
            if (!switched) {
                widgets::setItemTooltip("After a switch above: keeps it for the tune");
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }

    if (!any && output.open && !output.silent && player.state != PlayState::Stopped) {
        // A tune is loaded and nothing sounds it: this computer's sound is off, and no
        // ticked device plays it.
        statusSeparator();
        if (item("No output active", &warning)) {
            showOutputPanel();
        }
        widgets::setItemTooltip("Nothing plays the tune: this computer's sound is off and no "
                              "ticked device is playing it. Click for the Output panel.");
    }

    // Silent on purpose (local output off, #421) is nothing to warn of.
    if (output.silent && !output.silentByChoice) {
        statusSeparator();
        if (item("No audio device", &warning)) {
            showOutputPanel();
        }
        widgets::setItemTooltip("This computer is silent: no audio device could be opened, and "
                              "the tune plays on the SID hardware only. Click for the "
                              "Output panel, which has Try again.");
    } else if (!output.open) {
        statusSeparator();
        ImGui::TextColored(error, "No audio output");
    }
}

void MainWindow::drawStatusBar(const PlayerSnapshot& player, const OutputView& output,
                               std::string_view notice, const ProfilesView& profiles,
                               const HvscView& hvsc, Commands& commands)
{
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
    const float height = ImGui::GetFrameHeight();
    if (ImGui::BeginViewportSideBar("##StatusBar", viewport, ImGuiDir_Down, height, flags) &&
        ImGui::BeginMenuBar()) {
        std::string state(stateName(player.state));
        if (fadingNow(player)) {
            state = "Fading out";
            if (player.state != PlayState::Playing) {
                redrawWithin(commands, 0.1); // a Stop fades with nothing else drawing
            }
        } else if (player.activity == PlayerActivity::Loading) {
            state = "Loading\xE2\x80\xA6";
        } else if (player.activity == PlayerActivity::Seeking) {
            char text[64];
            std::snprintf(text, sizeof(text), "Seeking to %s (%.0f %%)",
                          formatTime(player.seekTargetMs).c_str(),
                          static_cast<double>(player.activityProgress) * 100.0);
            state = text;
        } else if (player.switchingEngine) {
            state += ", switching engine\xE2\x80\xA6";
        }
        state = steadyText(steadyState_, std::move(state), player, commands);
        ImGui::TextUnformatted(state.c_str());

        // Mute and volume last from one launch to the next, and their controls may be on a
        // tab behind Engine: say so here, or "Playing" would come with silence.
        if (player.muted) {
            statusSeparator();
            ImGui::PushStyleColor(ImGuiCol_Text, widgets::errorColor());
            if (ImGui::Selectable("Muted", false, ImGuiSelectableFlags_None,
                                  ImGui::CalcTextSize("Muted"))) {
                commands.muted = false;
            }
            ImGui::PopStyleColor();
            widgets::setItemTooltip("Click to unmute");
        } else if (const int percent = percentFromGain(player.volume); percent < 100) {
            statusSeparator();
            char text[32];
            std::snprintf(text, sizeof(text), "%d %%", percent);
            widgets::textDim(text);
            widgets::setItemTooltip("The volume, set in the top bar or the Output panel");
        }

        // An active mixer's channel muted (its Mute is the user's alone, so flipSID only says
        // so): the real SIDs behind it are silent.
        for (const MixerSettings& mixer : output.mixers) {
            const bool muted = mixer.active && std::ranges::any_of(output.mixerStates, [&](const auto& mixerState) {
                return mixerState.id == mixer.id && mixerState.muted && *mixerState.muted;
            });
            if (!muted) {
                continue;
            }
            statusSeparator();
            const std::string text = (mixer.name.empty() ? std::string("Mixer") : mixer.name) + " muted";
            ImGui::PushStyleColor(ImGuiCol_Text, widgets::errorColor());
            if (ImGui::Selectable((text + "###mixerMuted" + mixer.id).c_str(), false, ImGuiSelectableFlags_None,
                                  ImGui::CalcTextSize(text.c_str()))) {
                focusOutput_ = true;
            }
            ImGui::PopStyleColor();
            widgets::setItemTooltip("Channel %u is muted on the mixer, so what comes in on it is silent. Click "
                                  "for the Output panel, where its Mute button unmutes it.",
                                  mixer.channel);
        }
        // Faded out with its row's button: silent too, by the user's choice, so only dim.
        for (const MixerSettings& mixer : output.mixers) {
            const bool fadedOut = mixer.active && std::ranges::any_of(output.mixerStates, [&](const auto& mixerState) {
                return mixerState.id == mixer.id && mixerState.userFadedOut;
            });
            if (!fadedOut) {
                continue;
            }
            statusSeparator();
            const std::string text = (mixer.name.empty() ? std::string("Mixer") : mixer.name) + " faded out";
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable((text + "###mixerFadedOut" + mixer.id).c_str(), false, ImGuiSelectableFlags_None,
                                  ImGui::CalcTextSize(text.c_str()))) {
                focusOutput_ = true;
            }
            ImGui::PopStyleColor();
            widgets::setItemTooltip("Channel %u is faded out with its Fade out button. Click for the Output "
                                  "panel, where Fade in brings it back.",
                                  mixer.channel);
        }

        drawStatusOutputs(player, output, profiles, commands);

        // A new HVSC release, or the update that runs (DESIGN §8.1): before the figures,
        // where a long notice at the bar's end can't push it off.
        if (const HvscStatusItem item = hvscStatusItem(hvsc); !item.text.empty()) {
            statusSeparator();
            // An ID of its own: the text changes with every percent, and a click whose
            // press and release saw two of them would be no click.
            const std::string label = item.text + "###hvscStatus";
            if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_None,
                                  ImGui::CalcTextSize(item.text.c_str()))) {
                commands.openHvsc = true;
            }
            widgets::setItemTooltip("%s", item.tooltip.c_str());
        }

        // A sound card that keeps dropping out, or a HardSID running dry (#421): the
        // problem and the way to its fix, where it's seen.
        if (!dropoutWarning_.empty()) {
            statusSeparator();
            ImGui::PushStyleColor(ImGuiCol_Text, themeColor(Color::Warning));
            if (ImGui::Selectable((dropoutWarning_ + "###dropoutWarning").c_str(), false, ImGuiSelectableFlags_None,
                                  ImGui::CalcTextSize(dropoutWarning_.c_str()))) {
                commands.openHardsidHelp = HardSidHelpTopic::Dropouts;
            }
            ImGui::PopStyleColor();
            widgets::setItemTooltip("%s", dropoutWarningTooltip_.c_str());
        }

        // Settings from another computer may name an image that isn't here (#417): said
        // where it's seen, not only in the log, until it's mended in Settings.
        if (!bannerWarning_.empty()) {
            statusSeparator();
            ImGui::PushStyleColor(ImGuiCol_Text, themeColor(Color::Warning));
            if (ImGui::Selectable(bannerWarning_.c_str(), false, ImGuiSelectableFlags_None,
                                  ImGui::CalcTextSize(bannerWarning_.c_str()))) {
                commands.openSettingsAt = SettingsPath::Banner;
            }
            ImGui::PopStyleColor();
            widgets::setItemTooltip("%s", bannerWarningTooltip_.c_str());
        }

        // Only while it renders: paused or stopped, the last values would just stay up,
        // and with nothing loaded they say nothing (user request, 2026-10-12).
        if (player.state == PlayState::Playing || player.busy) {
            statusSeparator();
            ImGui::Text("Underruns %u", player.underrunEvents);
            widgets::setItemTooltip("Times the audio device ran dry; %llu frames of silence in all",
                                  static_cast<unsigned long long>(player.underrunFrames));
            statusSeparator();
            ImGui::Text("Load %.0f %%", static_cast<double>(player.renderLoad) * 100.0);
            widgets::setItemTooltip("Emulation time per audio time: 100 %% is as much as the "
                                  "machine can keep up with");
        }

        const bool showError = !player.lastError.empty() && player.errorCount != dismissedError_;
        if (showError || !notice.empty()) {
            statusSeparator();
            const std::string text = showError ? player.lastError : std::string(notice);
            ImGui::PushStyleColor(ImGuiCol_Text, showError        ? widgets::errorColor()
                                                 : noticeWarning_ ? themeColor(Color::Warning)
                                                                  : ImGui::GetStyleColorVec4(ImGuiCol_Text));
            if (ImGui::Selectable(text.c_str(), false, ImGuiSelectableFlags_None,
                                  ImGui::CalcTextSize(text.c_str())) &&
                showError) {
                dismissedError_ = player.errorCount;
            }
            ImGui::PopStyleColor();
            if (showError) {
                widgets::setItemTooltip("Click to dismiss");
            } else {
                widgets::itemTooltip(text); // the status bar may cut it off
            }
        }
        ImGui::EndMenuBar();
    }
    ImGui::End();
}

} // namespace flipsid::ui
