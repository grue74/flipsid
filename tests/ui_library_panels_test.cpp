// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Browser and Tune Info panels drawn by ImGui without a window (fixtures/
// headless_imgui.h), over a small hand-made collection: every state draws, the keys move
// through the tree and play, the player's Left/Right give way to a focused Browser, and
// the filter and "show in browser" select what they should.

#include "fixtures/fake_library.h"
#include "fixtures/headless_imgui.h"

#include <flipsid/library/library_service.h>
#include <flipsid/library/search.h>
#include <flipsid/library/tree_filter.h>
#include <flipsid/library/user_song_lengths.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/playlist_panel.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cfloat>
#include <memory>
#include <optional>
#include <string>

namespace flipsid::ui {
namespace {

using test::FakeCollection;
using test::HeadlessImGui;

PlayerSnapshot playingTune(const std::string& md5)
{
    auto tune = std::make_shared<TuneInfo>();
    tune->path = "/elsewhere/Commando.sid";
    tune->title = "Commando";
    tune->format = "PlaySID one-file format (PSID)";
    tune->formatVersion = 2;
    tune->md5 = md5;
    tune->subtunes = 3;
    tune->startSubtune = 1;
    tune->sidCount = 1;
    PlayerSnapshot s;
    s.tune = tune;
    s.state = PlayState::Playing;
    s.subtune = 2;
    return s;
}

struct Fixture {
    FakeCollection collection;
    std::shared_ptr<const library::LibraryIndex> index = test::buildFakeIndex(collection);
    library::LibraryStatus status;
    HeadlessImGui imgui;
    MainWindow window;

    LibraryView view() const
    {
        LibraryView view;
        view.index = index;
        view.status = &status;
        view.configured = true;
        return view;
    }

    // Presses a key over two frames with the Browser focused (from the frame before, since
    // shortcut routes register a frame before they fire), and returns what was asked for.
    // `key` may carry ImGuiMod_Shift, held for the press.
    Commands press(ImGuiKey chord, const LibraryView& library, const PlayerSnapshot& player = {},
                   const char* focus = browserPanelName)
    {
        const auto focusIt = [focus] { ImGui::SetWindowFocus(focus); };
        const bool shift = (chord & ImGuiMod_Shift) != 0;
        const bool alt = (chord & ImGuiMod_Alt) != 0;
        const bool ctrl = (chord & ImGuiMod_Ctrl) != 0;
        const auto key = static_cast<ImGuiKey>(chord & ~ImGuiMod_Mask_);
        imgui.frame(window, player, {}, library, focusIt);
        ImGuiIO& io = ImGui::GetIO();
        if (shift) {
            io.AddKeyEvent(ImGuiMod_Shift, true);
        }
        if (alt) {
            io.AddKeyEvent(ImGuiMod_Alt, true);
        }
        // ImGui's Ctrl is Cmd on macOS (ConfigMacOSXBehaviors swaps the keys it's given).
        const ImGuiKey command = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        if (ctrl) {
            io.AddKeyEvent(command, true);
        }
        io.AddKeyEvent(key, true);
        Commands commands = imgui.frame(window, player, {}, library, focusIt);
        io.AddKeyEvent(key, false);
        if (shift) {
            io.AddKeyEvent(ImGuiMod_Shift, false);
        }
        if (alt) {
            io.AddKeyEvent(ImGuiMod_Alt, false);
        }
        if (ctrl) {
            io.AddKeyEvent(command, false);
        }
        const Commands after = imgui.frame(window, player, {}, library, focusIt);
        if (!commands.playFile) {
            commands.playFile = after.playFile;
        }
        commands.previousSubtune |= after.previousSubtune;
        commands.nextSubtune |= after.nextSubtune;
        if (!commands.like) {
            commands.like = after.like;
        }
        if (!commands.playEntry) {
            commands.playEntry = after.playEntry;
        }
        if (!commands.removeFromPlaylist) {
            commands.removeFromPlaylist = after.removeFromPlaylist;
        }
        if (!commands.moveInPlaylist) {
            commands.moveInPlaylist = after.moveInPlaylist;
        }
        return commands;
    }

    std::string selectedPath()
    {
        const auto& selected = window.selection().selected();
        return selected ? selected->path : std::string();
    }
};

// One playlist, "p1", in the view and open in the Playlist panel's tab.
void showPlaylist(Fixture& f, LibraryView& view, std::shared_ptr<const Playlist> playlist)
{
    view.playlists = {{"p1", std::move(playlist)}};
    f.window.playlistPanel().openPlaylist("p1");
}

TEST_CASE("library panels: they draw in every state of the library and dock by default")
{
    Fixture f;
    // Not set up: the first-run hint.
    for (int i = 0; i < 3; ++i) {
        const Commands commands = f.imgui.frame(f.window);
        CHECK_FALSE(commands.playFile);
        CHECK_FALSE(commands.browserFilter);
    }
    for (const char* name : {browserPanelName, searchPanelName, tuneInfoPanelName}) {
        CAPTURE(name);
        ImGuiWindow* panel = ImGui::FindWindowByName(name);
        REQUIRE(panel != nullptr);
        CHECK(panel->DockIsActive);
    }

    // The first scan, before there's an index.
    LibraryView loading;
    loading.configured = true;
    library::LibraryStatus reading;
    reading.activity = library::LibraryActivity::Reading;
    reading.filesToRead = 100;
    reading.filesRead = 40;
    loading.status = &reading;
    f.imgui.frame(f.window, {}, {}, loading);

    // The tree, with problems and a scan going on, and a playing tune from the index.
    f.status.problems = {"STIL.txt: nothing at /nowhere"};
    const PlayerSnapshot playing = playingTune(f.index->tune(0).md5.hex());
    for (int i = 0; i < 3; ++i) {
        CHECK_FALSE(f.imgui.frame(f.window, playing, {}, f.view()).playFile);
    }
    f.status.activity = library::LibraryActivity::Checking;
    f.imgui.frame(f.window, playing, {}, f.view());

    // Songlengths.md5 alone.
    LibraryView lengthsOnly = f.view();
    lengthsOnly.index = test::buildFakeIndex(f.collection, test::FakeLibraryOptions::songLengthsOnly());
    f.imgui.frame(f.window, playing, {}, lengthsOnly);
}

TEST_CASE("library panels: a click on the Browser's problems opens where they're mended")
{
    Fixture f;
    f.status.problems = {"C64Music: gone (C:/music/C64Music)"};
    LibraryView view = f.view();
    view.hvscFolderSet = true;
    for (int i = 0; i < 3; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    ImGuiWindow* browser = ImGui::FindWindowByName(browserPanelName);
    REQUIRE(browser != nullptr);

    // "1 problem" is where the mouse turns into a hand, on the status line at the bottom.
    ImGuiIO& io = ImGui::GetIO();
    ImVec2 at(-1.0f, -1.0f);
    for (float y = browser->Pos.y + browser->Size.y - 2.0f; y > browser->Pos.y && at.x < 0.0f; y -= 4.0f) {
        for (float x = browser->Pos.x + 2.0f; x < browser->Pos.x + browser->Size.x && at.x < 0.0f; x += 8.0f) {
            io.AddMousePosEvent(x, y);
            f.imgui.frame(f.window, {}, {}, view);
            if (ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand) {
                at = ImVec2(x, y);
            }
        }
    }
    REQUIRE(at.x >= 0.0f);

    const auto click = [&](const LibraryView& library) {
        Commands got;
        io.AddMousePosEvent(at.x, at.y);
        f.imgui.frame(f.window, {}, {}, library);
        io.AddMouseButtonEvent(0, true);
        const Commands pressed = f.imgui.frame(f.window, {}, {}, library);
        io.AddMouseButtonEvent(0, false);
        const Commands released = f.imgui.frame(f.window, {}, {}, library);
        got.openHvsc = pressed.openHvsc || released.openHvsc;
        got.openSettings = pressed.openSettings || released.openSettings;
        return got;
    };
    // The HVSC folder set: the HVSC window, to change it or download into it.
    Commands got = click(view);
    CHECK(got.openHvsc);
    CHECK_FALSE(got.openSettings);
    // Only Settings' own files: Settings.
    view.hvscFolderSet = false;
    got = click(view);
    CHECK_FALSE(got.openHvsc);
    CHECK(got.openSettings);
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
}

TEST_CASE("library panels: the Browser's keys walk the tree, and Enter plays")
{
    Fixture f;
    const LibraryView view = f.view();
    for (int i = 0; i < 3; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }

    f.press(ImGuiKey_DownArrow, view);
    CHECK(f.selectedPath() == "/MUSICIANS/");
    CHECK(f.window.selection().selected()->isFolder());
    f.press(ImGuiKey_RightArrow, view); // opens it
    CHECK(f.selectedPath() == "/MUSICIANS/");
    f.press(ImGuiKey_RightArrow, view); // into it
    CHECK(f.selectedPath() == "/MUSICIANS/G/");
    f.press(ImGuiKey_RightArrow, view);
    f.press(ImGuiKey_RightArrow, view);
    CHECK(f.selectedPath() == "/MUSICIANS/G/Galway_Martin/");
    f.press(ImGuiKey_RightArrow, view);
    f.press(ImGuiKey_DownArrow, view);
    CHECK(f.selectedPath() == "/MUSICIANS/G/Galway_Martin/Wizball.sid");
    CHECK_FALSE(f.window.selection().selected()->isFolder());

    const Commands play = f.press(ImGuiKey_Enter, view);
    REQUIRE(play.playFile);
    CHECK(play.playFile->path.ends_with("Wizball.sid"));
    CHECK(play.playFile->subtune == 0);
    CHECK(play.playFile->list == PlayList::Library);

    f.press(ImGuiKey_LeftArrow, view); // to its folder
    CHECK(f.selectedPath() == "/MUSICIANS/G/Galway_Martin/");
    f.press(ImGuiKey_Home, view);
    CHECK(f.selectedPath() == "/MUSICIANS/");
    f.press(ImGuiKey_End, view);
    CHECK(f.selectedPath() == "/my tunes/");
}

TEST_CASE("library panels: Left and Right are the Browser's while it has the focus")
{
    Fixture f;
    const LibraryView view = f.view();
    const PlayerSnapshot playing = playingTune(f.index->tune(0).md5.hex());
    for (int i = 0; i < 3; ++i) {
        f.imgui.frame(f.window, playing, {}, view);
    }
    const Commands inBrowser = f.press(ImGuiKey_RightArrow, view, playing);
    CHECK_FALSE(inBrowser.nextSubtune);
    const Commands elsewhere = f.press(ImGuiKey_RightArrow, view, playing, tuneInfoPanelName);
    CHECK(elsewhere.nextSubtune);
    CHECK(f.press(ImGuiKey_LeftArrow, view, playing, tuneInfoPanelName).previousSubtune);
}

TEST_CASE("library panels: the filter narrows the tree, and a tune can be shown in it")
{
    Fixture f;
    LibraryView view = f.view();
    for (int i = 0; i < 2; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }

    // What the app does with Commands::browserFilter, done here at once.
    f.window.setBrowserFilter("delta");
    view.filter = std::make_shared<const library::TreeFilterResult>(library::filterTree(f.index, "delta"));
    f.press(ImGuiKey_End, view);
    CHECK(f.selectedPath() == "/MUSICIANS/H/Hubbard_Rob/Delta.sid");
    const Commands play = f.press(ImGuiKey_Enter, view);
    REQUIRE(play.playFile);
    CHECK(play.playFile->path.ends_with("Delta.sid"));

    // Show a tune the filter hides: the filter goes, and the tune is selected.
    const std::uint32_t ace = test::tuneAt(*f.index, "/GAMES/A-F/Ace.sid");
    f.window.showInBrowser(ace);
    const Commands shown = f.imgui.frame(f.window, {}, {}, view);
    REQUIRE(shown.browserFilter);
    CHECK(shown.browserFilter->empty());
    view.filter = nullptr;
    f.imgui.frame(f.window, {}, {}, view);
    CHECK(f.selectedPath() == "/GAMES/A-F/Ace.sid");

    // Tune Info follows it; a playing tune doesn't take over from the selection.
    const PlayerSnapshot playing = playingTune(f.index->tune(0).md5.hex());
    for (int i = 0; i < 2; ++i) {
        f.imgui.frame(f.window, playing, {}, view);
    }
    CHECK(f.selectedPath() == "/GAMES/A-F/Ace.sid");
}

TEST_CASE("library panels: Search is a tab behind the Browser, which a reveal brings back")
{
    Fixture f;
    const LibraryView view = f.view();
    for (int i = 0; i < 2; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    ImGuiWindow* browser = ImGui::FindWindowByName(browserPanelName);
    ImGuiWindow* search = ImGui::FindWindowByName(searchPanelName);
    REQUIRE(browser != nullptr);
    REQUIRE(search != nullptr);
    CHECK(browser->DockNode != nullptr);
    CHECK(browser->DockNode == search->DockNode);
    CHECK(browser->DockTabIsVisible);
    CHECK_FALSE(search->DockTabIsVisible);

    // Cmd/Ctrl+F: Search in front.
    f.window.searchPanel().focus();
    for (int i = 0; i < 2; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    CHECK(search->DockTabIsVisible);
    CHECK_FALSE(browser->DockTabIsVisible);

    // Show in Browser (the playlist's and Search's menus): the Browser comes back, with the tune selected.
    f.window.showInBrowser(test::tuneAt(*f.index, "/GAMES/A-F/Ace.sid"));
    for (int i = 0; i < 2; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    CHECK(browser->DockTabIsVisible);
    CHECK(f.selectedPath() == "/GAMES/A-F/Ace.sid");
}

TEST_CASE("library panels: typing in the filter box asks for a filter, and Down goes to it")
{
    Fixture f;
    LibraryView view = f.view();
    for (int i = 0; i < 2; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    ImGuiWindow* browser = ImGui::FindWindowByName(browserPanelName);
    REQUIRE(browser != nullptr);
    const ImGuiID filterBox = browser->GetID("##filter");
    f.imgui.frame(f.window, {}, {}, view, [&] { ImGui::ActivateItemByID(filterBox); });
    f.imgui.frame(f.window, {}, {}, view);
    REQUIRE(ImGui::GetActiveID() == filterBox);

    ImGuiIO& io = ImGui::GetIO();
    io.AddInputCharactersUTF8("delta");
    std::optional<std::string> asked;
    for (int i = 0; i < 2 && !asked; ++i) {
        asked = f.imgui.frame(f.window, {}, {}, view).browserFilter;
    }
    REQUIRE(asked);
    CHECK(*asked == "delta");

    // The app's filter result arrives; Down leaves the box for the first tune.
    view.filter = std::make_shared<const library::TreeFilterResult>(library::filterTree(f.index, "delta"));
    f.imgui.frame(f.window, {}, {}, view);
    io.AddKeyEvent(ImGuiKey_DownArrow, true);
    f.imgui.frame(f.window, {}, {}, view);
    io.AddKeyEvent(ImGuiKey_DownArrow, false);
    f.imgui.frame(f.window, {}, {}, view);
    CHECK(f.selectedPath() == "/MUSICIANS/H/Hubbard_Rob/Delta.sid");
    CHECK(ImGui::GetActiveID() != filterBox);
}

} // namespace
TEST_CASE("library panels: the filter box takes typing while an Ultimate device plays")
{
    Fixture f;
    LibraryView view = f.view();
    std::vector<UltimateDeviceSettings> devices(1);
    devices[0].id = "a";
    devices[0].host = "u64";
    devices[0].active = true;
    std::vector<OutputView::UltimateDevice> items(1);
    items[0].settings = &devices[0];
    items[0].state = "Playing";
    OutputView output;
    output.ultimateDevices = items;
    output.ultimateActive = true;
    for (int i = 0; i < 2; ++i) {
        f.imgui.frame(f.window, {}, output, view);
    }
    ImGuiWindow* browser = ImGui::FindWindowByName(browserPanelName);
    REQUIRE(browser != nullptr);
    const ImGuiID filterBox = browser->GetID("##filter");
    f.imgui.frame(f.window, {}, output, view, [&] { ImGui::ActivateItemByID(filterBox); });
    f.imgui.frame(f.window, {}, output, view);
    CHECK(ImGui::GetActiveID() == filterBox);
    ImGuiIO& io = ImGui::GetIO();
    io.AddInputCharactersUTF8("delta");
    std::optional<std::string> asked;
    for (int i = 0; i < 2 && !asked; ++i) {
        asked = f.imgui.frame(f.window, {}, output, view).browserFilter;
    }
    REQUIRE(asked);
    CHECK(*asked == "delta");
}

TEST_CASE("library panels: Liked Songs in the Browser, and liking what plays")
{
    Fixture f;
    const std::uint32_t commando = test::tuneAt(*f.index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    const library::Md5 md5 = f.index->tune(commando).md5;
    LikedSongs liked;
    LikedSong song;
    song.md5 = md5;
    song.subtune = 2;
    song.hvscPath = "/MUSICIANS/H/Hubbard_Rob/Commando.sid";
    liked.like(song);
    LibraryView view = f.view();
    view.liked = std::make_shared<const LikedSongs>(liked);
    for (int i = 0; i < 3; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }

    // The first row is the Playlists folder, and Liked Songs the first in it; in that, the
    // song: its tune at subtune 2.
    f.press(ImGuiKey_DownArrow, view);
    CHECK_FALSE(f.window.selection().selected().has_value()); // the Playlists folder
    f.press(ImGuiKey_DownArrow, view);
    // Liked Songs itself: Tune Info sums it up.
    REQUIRE(f.window.selection().selected().has_value());
    CHECK(f.window.selection().selected()->likedSongs);
    f.press(ImGuiKey_RightArrow, view); // opens it
    f.press(ImGuiKey_RightArrow, view); // into it
    REQUIRE(f.window.selection().selected().has_value());
    CHECK(f.selectedPath() == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(f.window.selection().selected()->subtune == 2);
    const Commands play = f.press(ImGuiKey_Enter, view);
    REQUIRE(play.playFile);
    CHECK(play.playFile->path.ends_with("Commando.sid"));
    CHECK(play.playFile->subtune == 2);
    CHECK(play.playFile->list == PlayList::LikedSongs); // the list marks it, not the library

    // Playing from Liked Songs and from the library both draw (each marks its own row).
    PlayerSnapshot heard = playingTune(md5.hex());
    heard.tuneHeard = true;
    heard.subtune = 2;
    for (const PlayList list : {PlayList::LikedSongs, PlayList::Library}) {
        view.playingList = list;
        for (int i = 0; i < 2; ++i) {
            CHECK_FALSE(f.imgui.frame(f.window, heard, {}, view).playFile);
        }
    }

    // L likes the subtune that's heard, or unlikes it when it's liked.
    PlayerSnapshot playing = playingTune(md5.hex());
    playing.tuneHeard = true;
    playing.subtune = 3;
    Commands like = f.press(ImGuiKey_L, view, playing);
    REQUIRE(like.like);
    CHECK(like.like->md5 == md5);
    CHECK(like.like->subtune == 3);
    CHECK(like.like->liked);
    playing.subtune = 2;
    like = f.press(ImGuiKey_L, view, playing);
    REQUIRE(like.like);
    CHECK_FALSE(like.like->liked);
    // Nothing heard: nothing to like.
    playing.tuneHeard = false;
    CHECK_FALSE(f.press(ImGuiKey_L, view, playing).like);
}

// Commando's Songlengths: 3:55.594 1:01.288 0:06; Delta's: 12:00 0:30 (fake_collection.h).
PlaylistEntry entryAt(const library::LibraryIndex& index, const char* path, std::uint32_t subtune)
{
    const auto tune = index.findPath(path);
    REQUIRE_MESSAGE(tune, path);
    return playlistEntry(index, *tune, subtune);
}

TEST_CASE("library panels: a playlist's length, by each entry's own, the collection's or HVSC's (#348)")
{
    Fixture f;
    LibraryView view = f.view();
    view.playModes.allSubtunes = true;
    view.playModes.justSongs = false;
    Playlist playlist;
    playlist.entries.push_back(entryAt(*f.index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid", 2)); // 1:01.288
    PlaylistEntry own = entryAt(*f.index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid", 1);
    own.lengthMs = 10'000; // its own, in front of HVSC's 3:55.594
    playlist.entries.push_back(own);
    playlist.entries.push_back(entryAt(*f.index, "/MUSICIANS/H/Hubbard_Rob/Delta.sid", 0)); // 12:00 + 0:30
    PlaylistEntry outside;
    outside.md5 = *library::Md5::fromHex(std::string(32, 'e'));
    outside.subtune = 2;
    playlist.entries.push_back(outside); // no length anywhere

    PlaylistLength length = playlistLength(playlist, nullptr, view, true);
    CHECK(length.ms == 61'288 + 10'000 + 750'000);
    CHECK(length.unknown == 1);

    // In Liked Songs an entry has no length of its own.
    CHECK(playlistLength(playlist, nullptr, view, false).ms == 61'288 + 235'594 + 750'000);

    // The collection's override, in front of HVSC's, and for a tune it doesn't have too.
    auto users = std::make_shared<library::UserSongLengths>();
    users->set(playlist.entries[0].md5, 2, 2'000);
    users->set(outside.md5, 2, 5'000);
    view.userLengths = users;
    length = playlistLength(playlist, nullptr, view, true);
    CHECK(length.ms == 2'000 + 10'000 + 750'000 + 5'000);
    CHECK(length.unknown == 0);

    // A whole tune as it plays: the start subtune only, or all less the short ones.
    view.playModes.allSubtunes = false;
    CHECK(playlistLength(playlist, nullptr, view, true).ms == 2'000 + 10'000 + 720'000 + 5'000);
    view.playModes.allSubtunes = true;
    view.playModes.justSongs = true;
    view.skipShorterMs = 60'000;
    CHECK(playlistLength(playlist, nullptr, view, true).ms == 2'000 + 10'000 + 720'000 + 5'000);

    // Only the rows asked for (a filter's), a duplicate as often as it is there.
    const std::vector<std::size_t> rows{2, 2};
    CHECK(playlistLength(playlist, &rows, view, true).ms == 2 * 720'000);
    const std::vector<std::size_t> none;
    CHECK(playlistLength(playlist, &none, view, true).ms == 0);
}

TEST_CASE("library panels: the playlist's status row says its length, and counts again on a new override")
{
    Fixture f;
    auto playlist = std::make_shared<Playlist>();
    playlist->entries.push_back(entryAt(*f.index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid", 2)); // 1:01.288
    playlist->entries.push_back(entryAt(*f.index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid", 3)); // 0:06
    LibraryView view = f.view();
    showPlaylist(f, view, playlist);
    std::string text;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            f.imgui.frame([&] {
                ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
                f.window.draw({}, {}, {}, view);
                text = ImGui::GetCurrentContext()->LogBuffer.c_str();
                ImGui::LogFinish();
            });
        }
    };
    frames(3);
    ImGui::FocusWindow(ImGui::FindWindowByName(playlistPanelName));
    frames(2);
    CHECK(text.find("2 entries \xC2\xB7 1 min 7 s") != std::string::npos);
    CHECK(text.find("without a length") == std::string::npos);

    // An override everywhere is a new set of lengths: the total follows at once.
    auto users = std::make_shared<library::UserSongLengths>();
    users->set(playlist->entries[0].md5, 3, 3'600'000);
    view.userLengths = users;
    frames(1);
    CHECK(text.find("2 entries \xC2\xB7 1 h 1 min 1 s") != std::string::npos);

    // An entry of no known length is left out, and said.
    auto more = std::make_shared<Playlist>(*playlist);
    PlaylistEntry outside;
    outside.md5 = *library::Md5::fromHex(std::string(32, 'e'));
    outside.subtune = 1;
    more->entries.push_back(outside);
    showPlaylist(f, view, more);
    frames(2);
    // (A warning-coloured item of its own after the total.)
    CHECK(text.find("3 entries \xC2\xB7 1 h 1 min 1 s") != std::string::npos);
    CHECK(text.find("\xC2\xB7 1 without a length") != std::string::npos);
}

TEST_CASE("library panels: the playlist's keys select, play and remove entries")
{
    Fixture f;
    auto playlist = std::make_shared<Playlist>();
    for (const char* path : {"/MUSICIANS/H/Hubbard_Rob/Commando.sid",
                             "/MUSICIANS/G/Galway_Martin/Wizball.sid"}) {
        if (const auto tune = f.index->findPath(path)) {
            playlist->entries.push_back(playlistEntry(*f.index, *tune, 0));
        }
    }
    PlaylistEntry outside;
    outside.md5 = *library::Md5::fromHex(std::string(32, 'e'));
    outside.subtune = 2;
    outside.file = "/elsewhere/Gone.sid";
    outside.title = "Gone";
    playlist->entries.push_back(outside);
    REQUIRE(playlist->entries.size() == 3);

    LibraryView view = f.view();
    showPlaylist(f, view, playlist);
    for (int i = 0; i < 3; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    REQUIRE(ImGui::FindWindowByName(playlistPanelName) != nullptr);

    f.press(ImGuiKey_DownArrow, view, {}, playlistPanelName);
    REQUIRE(f.window.selection().selected().has_value());
    CHECK(f.window.selection().source() == SelectionModel::Source::Playlist);
    CHECK(f.selectedPath() == playlist->entries[0].hvscPath);
    const Commands play = f.press(ImGuiKey_Enter, view, {}, playlistPanelName);
    CHECK((play.playEntry && play.playEntry->playlist == "p1" && play.playEntry->row == 0));
    f.press(ImGuiKey_DownArrow, view, {}, playlistPanelName);
    const Commands remove = f.press(ImGuiKey_Delete, view, {}, playlistPanelName);
    REQUIRE(remove.removeFromPlaylist);
    CHECK(remove.removeFromPlaylist->rows == std::vector<std::size_t>{1});

    // Cmd/Ctrl+A: all of them.
    f.press(static_cast<ImGuiKey>(ImGuiMod_Ctrl | ImGuiKey_A), view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{0, 1, 2});
    f.press(ImGuiKey_DownArrow, view, {}, playlistPanelName); // one row again, row 2...
    f.press(ImGuiKey_UpArrow, view, {}, playlistPanelName);   // ...and back to row 1

    // Shift+Up from row 1: rows 0 and 1, and Delete takes both; Up without Shift is one
    // again.
    f.press(static_cast<ImGuiKey>(ImGuiMod_Shift | ImGuiKey_UpArrow), view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{0, 1});
    const Commands both = f.press(ImGuiKey_Delete, view, {}, playlistPanelName);
    REQUIRE(both.removeFromPlaylist);
    CHECK(both.removeFromPlaylist->rows == std::vector<std::size_t>{0, 1});
    f.press(ImGuiKey_DownArrow, view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{1});

    // Removed, the selection becomes one row: the one after the removed ones...
    auto shorter = [&](std::vector<std::size_t> gone) {
        auto p = std::make_shared<Playlist>(*view.playlists.front().playlist);
        removeEntries(*p, gone);
        LibraryView v = view;
        v.playlists = {{"p1", p}};
        return v;
    };
    f.press(static_cast<ImGuiKey>(ImGuiMod_Shift | ImGuiKey_UpArrow), view, {}, playlistPanelName);
    f.press(ImGuiKey_Delete, view, {}, playlistPanelName); // rows 0 and 1 of 3
    LibraryView after = shorter({0, 1});
    f.imgui.frame(f.window, {}, {}, after);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{0});
    // ...else the one before them...
    f.press(ImGuiKey_DownArrow, view, {}, playlistPanelName); // row 1 of 3
    f.press(ImGuiKey_DownArrow, view, {}, playlistPanelName); // row 2, the last
    f.press(ImGuiKey_Delete, view, {}, playlistPanelName);
    after = shorter({2});
    f.imgui.frame(f.window, {}, {}, after);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{1});
    // End and Home go to the last and first row; Shift+End selects to the end.
    f.press(ImGuiKey_End, view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{2});
    f.press(ImGuiKey_Home, view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{0});
    f.press(ImGuiKey_PageDown, view, {}, playlistPanelName); // a page is more than three rows
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{2});
    f.press(static_cast<ImGuiKey>(ImGuiMod_Shift | ImGuiKey_PageUp), view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{0, 1, 2});
    f.press(ImGuiKey_Home, view, {}, playlistPanelName);

    // Moved (Alt+Down), the selection follows: rows 0 and 1 down one are rows 1 and 2.
    f.press(ImGuiKey_UpArrow, view, {}, playlistPanelName);
    f.press(ImGuiKey_UpArrow, view, {}, playlistPanelName); // row 0
    f.press(static_cast<ImGuiKey>(ImGuiMod_Shift | ImGuiKey_DownArrow), view, {}, playlistPanelName);
    REQUIRE(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{0, 1});
    const Commands move = f.press(static_cast<ImGuiKey>(ImGuiMod_Alt | ImGuiKey_DownArrow), view, {},
                                  playlistPanelName);
    REQUIRE(move.moveInPlaylist);
    CHECK(move.moveInPlaylist->rows == std::vector<std::size_t>{0, 1});
    CHECK(move.moveInPlaylist->before == 3);
    {
        auto moved = std::make_shared<Playlist>(*view.playlists.front().playlist);
        moveEntries(*moved, move.moveInPlaylist->rows, move.moveInPlaylist->before);
        LibraryView v = view;
        v.playlists = {{"p1", moved}};
        f.imgui.frame(f.window, {}, {}, v);
        CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{1, 2});
    }
    // ...else nothing, when the playlist is empty.
    LibraryView one = shorter({1, 2});
    f.imgui.frame(f.window, {}, {}, one);
    f.press(ImGuiKey_UpArrow, one, {}, playlistPanelName);
    f.press(ImGuiKey_Delete, one, {}, playlistPanelName);
    LibraryView empty = one;
    empty.playlists = {{"p1", std::make_shared<Playlist>()}};
    f.imgui.frame(f.window, {}, {}, empty);
    CHECK(f.window.playlistPanel().selectedRows().empty());
    view = f.view();
    showPlaylist(f, view, playlist);

    // Playing from the playlist, and an entry outside the collection, draw.
    PlayerSnapshot heard = playingTune(playlist->entries[0].md5.hex());
    heard.tuneHeard = true;
    view.playingList = PlayList::Playlist;
    view.playingPlaylist = "p1";
    view.playingEntry = 0;
    for (int i = 0; i < 2; ++i) {
        f.imgui.frame(f.window, heard, {}, view);
    }
}

// #318, reported 2026-10-10: Liked Songs exported and imported twice, and the second copy
// showed the playing mark on the row the first one played.
TEST_CASE("library panels: only the playlist that plays marks its entry")
{
    LibraryView view;
    view.playingList = PlayList::Playlist;
    view.playingPlaylist = "first";
    view.playingEntry = 3;
    CHECK(view.playsFrom("first"));
    CHECK(view.playsEntry("first", 3));
    CHECK_FALSE(view.playsEntry("first", 2));
    // The same row of another playlist, whatever is in it.
    CHECK_FALSE(view.playsFrom("second"));
    CHECK_FALSE(view.playsEntry("second", 3));
    CHECK_FALSE(view.playsEntry("", 3));

    // Played from the library or Liked Songs' list: no playlist's entry, the last one's
    // number still being there.
    view.playingList = PlayList::Library;
    CHECK_FALSE(view.playsFrom("first"));
    CHECK_FALSE(view.playsEntry("first", 3));
    // Nothing started from a playlist yet.
    LibraryView fresh;
    fresh.playingList = PlayList::Playlist;
    CHECK_FALSE(fresh.playsEntry("first", 0));
    CHECK_FALSE(fresh.playsFrom("first"));
}

TEST_CASE("library panels: the playlist's filter shows matching entries, and the keys stay in them")
{
    Fixture f;
    auto playlist = std::make_shared<Playlist>();
    for (const char* path : {"/MUSICIANS/H/Hubbard_Rob/Commando.sid",
                             "/MUSICIANS/G/Galway_Martin/Wizball.sid",
                             "/MUSICIANS/H/Hubbard_Rob/Commando.sid"}) {
        if (const auto tune = f.index->findPath(path)) {
            playlist->entries.push_back(playlistEntry(*f.index, *tune, 0));
        }
    }
    PlaylistEntry outside;
    outside.md5 = *library::Md5::fromHex(std::string(32, 'e'));
    outside.file = "/elsewhere/Gone.sid";
    outside.title = "Gone";
    playlist->entries.push_back(outside);
    REQUIRE(playlist->entries.size() == 4);

    // The matching: every term, in any of the fields, case and accents aside.
    const auto matches = [&](const PlaylistEntry& entry, std::string_view text) {
        return playlistFilterMatches(f.index.get(), entry, library::searchTerms(text));
    };
    CHECK(matches(playlist->entries[0], ""));
    CHECK(matches(playlist->entries[0], "commando"));
    CHECK(matches(playlist->entries[0], "HUBBARD comm"));
    CHECK(matches(playlist->entries[0], "musicians/h/"));
    CHECK_FALSE(matches(playlist->entries[0], "commando wizball"));
    CHECK(matches(playlist->entries[1], "wizball"));
    CHECK(matches(outside, "gone"));
    CHECK(matches(outside, "elsewhere"));
    CHECK_FALSE(playlistFilterMatches(nullptr, outside, library::searchTerms("hubbard")));

    LibraryView view = f.view();
    showPlaylist(f, view, playlist);
    for (int i = 0; i < 3; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    ImGuiWindow* panel = ImGui::FindWindowByName(playlistPanelName);
    REQUIRE(panel != nullptr);
    const ImGuiID filterBox = panel->GetID("##filter");
    f.imgui.frame(f.window, {}, {}, view, [&] { ImGui::ActivateItemByID(filterBox); });
    f.imgui.frame(f.window, {}, {}, view);
    REQUIRE(ImGui::GetActiveID() == filterBox);
    ImGui::GetIO().AddInputCharactersUTF8("commando");
    for (int i = 0; i < 2; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    // Typed into the box, the playlist's keys leave it alone.
    f.imgui.frame(f.window, {}, {}, view, [] { ImGui::ClearActiveID(); });

    // Rows 0 and 2 are shown: Down, Down and Up walk them; End is the last shown.
    f.press(ImGuiKey_DownArrow, view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{0});
    f.press(ImGuiKey_DownArrow, view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{2});
    f.press(ImGuiKey_DownArrow, view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{2});
    f.press(ImGuiKey_Home, view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{0});
    // Shift+End selects the shown rows, not Wizball between them.
    f.press(static_cast<ImGuiKey>(ImGuiMod_Shift | ImGuiKey_End), view, {}, playlistPanelName);
    CHECK(f.window.playlistPanel().selectedRows() == std::vector<std::size_t>{0, 2});
    // Moving with Alt would pass Wizball unseen: it does nothing while filtered.
    CHECK_FALSE(f.press(static_cast<ImGuiKey>(ImGuiMod_Alt | ImGuiKey_UpArrow), view, {},
                        playlistPanelName).moveInPlaylist);
    // Enter plays the entry: the playlist's own, whatever is shown.
    f.press(ImGuiKey_Home, view, {}, playlistPanelName);
    CHECK(f.press(ImGuiKey_Enter, view, {}, playlistPanelName).playEntry->row == 0);
}

TEST_CASE("library panels: Tab goes round the Browser's and the Playlist's filters and lists")
{
    Fixture f;
    auto playlist = std::make_shared<Playlist>();
    if (const auto tune = f.index->findPath("/MUSICIANS/H/Hubbard_Rob/Commando.sid")) {
        playlist->entries.push_back(playlistEntry(*f.index, *tune, 0));
    }
    LibraryView view = f.view();
    showPlaylist(f, view, playlist);
    for (int i = 0; i < 3; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    ImGuiWindow* browser = ImGui::FindWindowByName(browserPanelName);
    ImGuiWindow* list = ImGui::FindWindowByName(playlistPanelName);
    REQUIRE(browser != nullptr);
    REQUIRE(list != nullptr);
    ImGuiIO& io = ImGui::GetIO();
    const auto tab = [&](bool shift) {
        if (shift) {
            io.AddKeyEvent(ImGuiMod_Shift, true);
        }
        io.AddKeyEvent(ImGuiKey_Tab, true);
        f.imgui.frame(f.window, {}, {}, view);
        io.AddKeyEvent(ImGuiKey_Tab, false);
        if (shift) {
            io.AddKeyEvent(ImGuiMod_Shift, false);
        }
        for (int i = 0; i < 2; ++i) {
            f.imgui.frame(f.window, {}, {}, view);
        }
    };
    const auto at = [&]() -> std::string {
        const ImGuiContext& g = *ImGui::GetCurrentContext();
        if (g.ActiveId == browser->GetID("##filter")) {
            return "browser filter";
        }
        if (g.ActiveId == list->GetID("##filter")) {
            return "playlist filter";
        }
        const ImGuiWindow* root = g.NavWindow != nullptr ? g.NavWindow->RootWindow : nullptr;
        return root == browser ? "browser list" : root == list ? "playlist list" : "elsewhere";
    };
    tab(false);
    CHECK(at() == "browser filter");
    tab(false);
    CHECK(at() == "browser list");
    // Nothing was selected there: its first row is, the Playlists folder, which isn't a
    // selection of the library's.
    CHECK_FALSE(f.window.selection().selected().has_value());
    tab(false);
    CHECK(at() == "playlist filter");
    tab(false);
    CHECK(at() == "playlist list");
    // The playlist's first entry, as it had none.
    CHECK(f.window.selection().source() == SelectionModel::Source::Playlist);
    CHECK(f.selectedPath() == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    tab(false);
    CHECK(at() == "browser filter");
    tab(false);
    CHECK(at() == "browser list");
    // The Browser's own row again, the Playlists folder, not the playlist's tune.
    CHECK_FALSE(f.window.selection().selected().has_value());
    tab(true);
    CHECK(at() == "browser filter");
    tab(true);
    CHECK(at() == "playlist list");
    tab(true);
    CHECK(at() == "playlist filter");

    // The library column hidden: only the Playlist's two.
    f.window.showTab(browserPanelName, false);
    f.window.showTab(searchPanelName, false);
    for (int i = 0; i < 2; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    tab(false);
    CHECK(at() == "playlist list");
    tab(false);
    CHECK(at() == "playlist filter");
    tab(false);
    CHECK(at() == "playlist list");
}

TEST_CASE("library panels: Cmd/Ctrl+W closes the playlist tab in front")
{
    Fixture f;
    LibraryView view = f.view();
    view.playlists = {{"p1", std::make_shared<Playlist>()}, {"p2", std::make_shared<Playlist>()},
                      {"p3", std::make_shared<Playlist>()}};
    PlaylistPanel& panel = f.window.playlistPanel();
    for (const char* id : {"p1", "p2", "p3"}) {
        panel.openPlaylist(id);
    }
    panel.openPlaylist("p2");
    for (int i = 0; i < 3; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    REQUIRE(panel.activePlaylist() == "p2");

    // From whichever panel has focus; the tab after it comes to the front.
    f.press(static_cast<ImGuiKey>(ImGuiMod_Ctrl | ImGuiKey_W), view);
    CHECK(panel.openPlaylists() == std::vector<std::string>{"p1", "p3"});
    CHECK(panel.activePlaylist() == "p3");
    f.press(static_cast<ImGuiKey>(ImGuiMod_Ctrl | ImGuiKey_W), view, {}, playlistPanelName);
    CHECK(panel.openPlaylists() == std::vector<std::string>{"p1"});
    CHECK(panel.activePlaylist() == "p1");

    // Not while a popup is open: it would close what's behind it.
    panel.askRename("p1");
    f.imgui.frame(f.window, {}, {}, view);
    REQUIRE(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));
    // Pressed by hand: press() focuses a panel, which would close the popup.
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiKey command = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
    io.AddKeyEvent(command, true);
    io.AddKeyEvent(ImGuiKey_W, true);
    f.imgui.frame(f.window, {}, {}, view);
    io.AddKeyEvent(ImGuiKey_W, false);
    io.AddKeyEvent(command, false);
    f.imgui.frame(f.window, {}, {}, view);
    CHECK(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));
    CHECK(panel.openPlaylists() == std::vector<std::string>{"p1"});
}

TEST_CASE("library panels: where files dropped from the file manager go in the playlist")
{
    Fixture f;
    auto playlist = std::make_shared<Playlist>();
    if (const auto tune = f.index->findPath("/MUSICIANS/H/Hubbard_Rob/Commando.sid")) {
        for (PlaylistEntry& e : allSubtunes(playlistEntry(*f.index, *tune, 0), 3)) {
            playlist->entries.push_back(std::move(e));
        }
    }
    REQUIRE(playlist->entries.size() == 3);
    LibraryView view = f.view();
    showPlaylist(f, view, playlist);
    for (int i = 0; i < 3; ++i) {
        f.imgui.frame(f.window, {}, {}, view);
    }
    const ImGuiWindow* panel = ImGui::FindWindowByName(playlistPanelName);
    REQUIRE(panel != nullptr);
    PlaylistPanel& p = f.window.playlistPanel();
    const float x = panel->Pos.x + panel->Size.x * 0.5f;
    // Off the panel: nowhere in particular (the end of the playlist).
    CHECK_FALSE(p.dropPlace(panel->Pos.x - 10.0f, panel->Pos.y + 10.0f).has_value());
    // Below the rows: the end.
    CHECK(p.dropPlace(x, panel->Pos.y + panel->Size.y - 2.0f) == std::size_t{3});
    // On a row: in front of it, or after it on its lower half.
    bool sawFront = false;
    for (float y = panel->Pos.y; y < panel->Pos.y + panel->Size.y; y += 1.0f) {
        const auto place = p.dropPlace(x, y);
        REQUIRE(place.has_value());
        sawFront = sawFront || *place == 0;
        CHECK(*place <= 3);
    }
    CHECK(sawFront);
    // A tune with several subtunes, dropped alone, asks; the question draws.
    WholeTune tune{playlist->entries[0], 3, 1};
    tune.entry.subtune = 0;
    p.askHowToAdd({tune}, 1, false, std::pair{x, panel->Pos.y + 40.0f});
    for (int i = 0; i < 2; ++i) {
        CHECK_FALSE(f.imgui.frame(f.window, {}, {}, view).addToPlaylist.has_value());
    }
    CHECK(ImGui::IsPopupOpen("##howToAdd", ImGuiPopupFlags_AnyPopupId));
}

TEST_CASE("library panels: the playing song dragged from the display is its tune and subtune (#380)")
{
    Fixture f;
    const LibraryView view = f.view();
    const library::LibraryIndex& index = *view.index;
    const auto commando = index.findPath("/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    REQUIRE(commando);
    auto tune = std::make_shared<TuneInfo>();
    tune->md5 = index.tune(*commando).md5.hex();
    tune->path = "/somewhere/else/Commando.sid";
    tune->title = "Commando";
    tune->startSubtune = 1;
    PlayerSnapshot player;
    player.tune = tune;
    player.subtune = 3;
    const PlaylistEntry inCollection = playingEntry(player, view);
    CHECK(inCollection.md5 == index.tune(*commando).md5);
    CHECK(inCollection.subtune == 3);
    CHECK(inCollection.hvscPath == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");

    // Not in the collection: the file.
    tune->md5 = std::string(32, 'f');
    const PlaylistEntry outside = playingEntry(player, view);
    CHECK(outside.file == "/somewhere/else/Commando.sid");
    CHECK(outside.subtune == 3);
    CHECK(outside.title == "Commando");
}

TEST_CASE("withoutBrackets: the short form of STIL's covers (#376)")
{
    CHECK(withoutBrackets("Overture [from The Barber of Seville]") == "Overture");
    CHECK(withoutBrackets("Ingame [from the arcade game Puzznic] (1:09)") == "Ingame (1:09)");
    CHECK(withoutBrackets("No brackets") == "No brackets");
    CHECK(withoutBrackets("[only brackets]") == "[only brackets]");
}

TEST_CASE("library panels: no row tooltip while a row's context menu and its submenu are open (#456)")
{
    // A Windows tester's screenshot (2026-11-09): a Liked Songs row's "<title> #2" tooltip
    // came up over the row's open menu, under its submenu. The row's tooltip was keyed off
    // the mouse's position alone, which a menu over the row doesn't change.
    Fixture f;
    // Wizball: its STIL title gives the row the "<title> #1 <STIL name>" tooltip.
    const std::uint32_t wizball = test::tuneAt(*f.index, "/MUSICIANS/G/Galway_Martin/Wizball.sid");
    LikedSongs liked;
    LikedSong song;
    song.md5 = f.index->tune(wizball).md5;
    song.subtune = 1;
    song.hvscPath = "/MUSICIANS/G/Galway_Martin/Wizball.sid";
    liked.like(song);
    LibraryView view = f.view();
    view.liked = std::make_shared<const LikedSongs>(liked);
    ImGuiIO& io = ImGui::GetIO();
    ImGuiContext& g = *ImGui::GetCurrentContext();
    const auto frame = [&] { f.imgui.frame(f.window, {}, {}, view); };
    for (int i = 0; i < 3; ++i) {
        frame();
    }
    // Playlists > Liked Songs > the song, so its row is on screen.
    f.press(ImGuiKey_DownArrow, view);
    f.press(ImGuiKey_DownArrow, view);
    f.press(ImGuiKey_RightArrow, view);
    f.press(ImGuiKey_RightArrow, view);
    REQUIRE(f.window.selection().selected().has_value());
    REQUIRE(f.window.selection().selected()->subtune == 1);

    ImGuiWindow* browser = ImGui::FindWindowByName(browserPanelName);
    REQUIRE(browser != nullptr);
    const auto tooltipShown = [] {
        const ImGuiWindow* tip = ImGui::FindWindowByName("##Tooltip_00");
        return tip != nullptr && tip->Active && tip->Size.x > 0.0f;
    };
    const auto rest = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            frame();
        }
    };

    // Right-click each row from the top until a context menu opens, and rest on each of
    // its items until one opens a submenu (a tune's row has several).
    bool submenuOpen = false;
    const float x = browser->InnerRect.Min.x + 60.0f;
    for (float y = browser->InnerRect.Min.y + 2.0f; y < browser->InnerRect.Max.y && !submenuOpen; y += 4.0f) {
        io.AddMousePosEvent(x, y);
        frame();
        if (g.HoveredId == 0 || g.HoveredWindow == nullptr || g.HoveredWindow->RootWindow != browser->RootWindow) {
            continue;
        }
        io.AddMouseButtonEvent(1, true);
        frame();
        io.AddMouseButtonEvent(1, false);
        frame();
        frame(); // the popup's window exists from the frame after it opened, sized the next
        frame();
        if (g.OpenPopupStack.Size == 0 || g.OpenPopupStack[0].Window == nullptr) {
            continue;
        }
        ImGuiWindow* menu = g.OpenPopupStack[0].Window;
        ImGuiID last = 0;
        for (float my = menu->InnerRect.Min.y + 2.0f; my < menu->InnerRect.Max.y && !submenuOpen; my += 3.0f) {
            io.AddMousePosEvent(menu->InnerRect.Min.x + 10.0f, my);
            frame();
            if (g.HoveredId != 0 && g.HoveredId != last) {
                last = g.HoveredId;
                rest(30); // a submenu opens after ImGui's delay
                submenuOpen = g.OpenPopupStack.Size >= 2;
            }
        }
        if (!submenuOpen) {
            io.AddKeyEvent(ImGuiKey_Escape, true);
            frame();
            io.AddKeyEvent(ImGuiKey_Escape, false);
            frame();
        }
    }
    REQUIRE(submenuOpen);
    // Resting on the menu item: no row tooltip.
    rest(90);
    CHECK_FALSE(tooltipShown());
    // Over the submenu's items, resting on each: none either.
    ImGuiWindow* submenu = g.OpenPopupStack[1].Window;
    REQUIRE(submenu != nullptr);
    for (float sy = submenu->InnerRect.Min.y + 2.0f; sy < submenu->InnerRect.Max.y; sy += 6.0f) {
        io.AddMousePosEvent(submenu->InnerRect.Min.x + 10.0f, sy);
        rest(70);
        CHECK_FALSE(tooltipShown());
    }
    // And over the Browser's rows beside the menu (the mouse left the menu but the menu
    // stays open): still none.
    for (float y = browser->InnerRect.Min.y + 2.0f; y < browser->InnerRect.Max.y; y += 12.0f) {
        io.AddMousePosEvent(x, y);
        if (g.OpenPopupStack.Size == 0) {
            break;
        }
        rest(70);
        CHECK_FALSE(tooltipShown());
    }
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
}

} // namespace flipsid::ui
