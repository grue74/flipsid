// SPDX-License-Identifier: GPL-2.0-or-later
//
// The flipSID app: the SDL window with an OpenGL 3.3 core context, Dear ImGui on top, and
// the event-driven main loop (DESIGN §5.1).
//
// The loop sleeps in SDL_WaitEventTimeout() until input arrives, another thread calls
// wake(), or a frame the UI asked for falls due (ui::FrameScheduler). An idle window
// costs no frames and no wake-ups.

#pragma once

#include "command_line.h"
#include "display_link.h"

#include <flipsid/ui/frame_scheduler.h>
#include <flipsid/ui/main_window.h>

#include <SDL3/SDL.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid {

class App {
public:
    App() = default;
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // Runs the app until the user quits. Returns the process exit code.
    int run(const CommandLine& commandLine);

    // Opens a hidden window, renders two frames of the real UI and closes it again, to
    // check SDL, OpenGL, ImGui and the embedded fonts on this machine. Returns true on
    // success.
    bool renderSelfTest();

    // Thread-safe: makes the loop render a frame soon (e.g. the player's state changed).
    // Calls before the loop gets to it coalesce into one event. Never call it from the
    // audio callback or the render thread: SDL_PushEvent takes a lock.
    void wake();

private:
    bool initVideo(bool visible, const char* iniPath);
    void shutdownVideo();
    void runLoop();
    void handleEvent(const SDL_Event& event);
    void renderFrame();
    void updateVisibility();
    void updateContentScale();
    void openFile(const std::string& path, std::string_view source, int subtune = 0);
    void showOpenDialog();

    // Logs the error and, in the interactive app, shows it in a message box.
    void fatal(const std::string& message);

    static bool SDLCALL watchEvent(void* userdata, SDL_Event* event);

    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_ = nullptr;
    std::unique_ptr<DisplayLinkControl> displayLink_;
    bool interactive_ = false; // run(), as opposed to the self-test
    bool imguiBackends_ = false;
    bool rendering_ = false;
    bool running_ = false;
    float contentScale_ = 1.0f;

    ui::FrameScheduler scheduler_;
    ui::MainWindow mainWindow_;
    ui::NowPlaying nowPlaying_;

    std::string iniPath_;
    std::string lastDirectory_; // UTF-8, where the open dialog starts
    std::uint32_t wakeEvent_ = 0;
    std::atomic<bool> wakePending_ = false;
    std::uint64_t framesRendered_ = 0;
    std::optional<ui::FrameScheduler::TimePoint> started_; // run() only, not the self-test
};

} // namespace flipsid
