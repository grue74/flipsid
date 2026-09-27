// SPDX-License-Identifier: GPL-2.0-or-later
//
// Everything inside the app window: the menu bar, a dockspace over the rest of the window
// and the panels docked into it. Pure ImGui; the app owns the SDL window, the event loop
// and the file dialog, and carries out the Commands this returns.

#pragma once

#include <string>

namespace flipsid::ui {

// What the Now Playing panel shows until the player core lands (#135).
struct NowPlaying {
    std::string path; // UTF-8; empty until a file is opened
    int subtune = 0;  // 0 = the tune's start song
};

// Requests from the UI that the app carries out after the frame.
struct Commands {
    bool openFile = false; // show the open-file dialog
    bool quit = false;
};

class MainWindow {
public:
    Commands draw(const NowPlaying& nowPlaying);

private:
    void drawMenuBar(Commands& commands);
    void drawNowPlaying(const NowPlaying& nowPlaying);

    bool showNowPlaying_ = true;
};

// The panel names, which also key their docking state in the ini file.
inline constexpr const char* nowPlayingPanelName = "Now Playing";

} // namespace flipsid::ui
