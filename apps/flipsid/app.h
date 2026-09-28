// SPDX-License-Identifier: GPL-2.0-or-later
//
// The flipSID app: the SDL window with an OpenGL 3.3 core context, Dear ImGui on top, the
// event-driven main loop (DESIGN §5.1), and the player with its audio output.
//
// The loop sleeps in SDL_WaitEventTimeout() until input arrives, another thread calls
// wake(), or a frame the UI asked for falls due (ui::FrameScheduler). An idle window
// costs no frames and no wake-ups. While a tune plays, a frame is due when the position
// display reaches its next whole second, and every 100 ms while the player is busy with a
// load, seek or engine switch.
//
// The UI draws the player's snapshot and returns what the user asked for as
// ui::Commands; the app carries them out on the Player and the AudioOutput, and writes
// the key events (loads, errors, device changes) to the log, all on the UI thread.

#pragma once

#include "command_line.h"
#include "device_policy.h"
#include "display_link.h"

#include <flipsid/library/song_lengths.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/player/player.h>
#include <flipsid/settings/settings.h>
#include <flipsid/ui/frame_scheduler.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/player_frames.h>
#include <flipsid/ui/settings_window.h>

#include <SDL3/SDL.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

class App {
public:
    App();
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
    // What the log has been told about the player, to log changes once.
    struct Logged {
        std::shared_ptr<const TuneInfo> tune;
        PlayState state = PlayState::Empty;
        std::uint32_t subtune = 0;
        std::optional<EngineSettings> engine;
        std::string emulatedAs; // ui::emulatedAs()
        std::uint32_t underrunEvents = 0;
        std::optional<ui::FrameScheduler::TimePoint> lastUnderrunLog;
        // When the last engine change and seek were asked for, to log how long they took.
        std::optional<ui::FrameScheduler::TimePoint> engineRequested;
        std::optional<ui::FrameScheduler::TimePoint> seekRequested;
    };

    bool initVideo(bool visible, const char* iniPath);
    void shutdownVideo();
    void startAudio();
    void stopAudio();
    // Opens the device at its own rate, or at the stream's while a rate change would
    // interrupt the tune (RatePolicy).
    bool openOutput(std::string deviceId);
    // After an open or a reroute: whether the stream should move to the device's rate, now
    // (only if mayReopen) or at the next transition.
    void checkDeviceRate(bool mayReopen);
    // Before a load, subtune change, stop or seek: the rate change RatePolicy put off.
    void reopenForTransition();
    void refreshOutputInfo();
    void pollOutputEvents();
    void runLoop();
    void handleEvent(const SDL_Event& event);
    // Takes the player's snapshot, logs what changed and schedules the frames that show it.
    void updatePlayer();
    // Stops the audio device after a while without playing, and starts it again before
    // anything plays or while a transition needs it (DeviceIdlePolicy).
    void updateDeviceIdle(const PlayerSnapshot& snapshot);
    void wakeDevice();
    void startDevice();
    void logPlayerChanges(const PlayerSnapshot& snapshot);
    void renderFrame();
    // The open dialog closed, with a file (UTF-8) or without one.
    void onOpenDialogClosed(const std::string* path);
    void applyCommands(const ui::Commands& commands, const PlayerSnapshot& snapshot);
    ui::OutputView outputView() const;
    void updateVisibility();
    void updateContentScale();
    void openFile(const std::string& path, std::string_view source, int subtune = 0);
    void showOpenDialog();

    // Logs the error and, in the interactive app, shows it in a message box.
    void fatal(const std::string& message);

    // The settings (app_settings.cpp). Loaded before the window and the audio open, and
    // applied to what they're for; saved on the UI thread a second after the last change,
    // and on quit.
    void loadSettings(const std::string& prefDir);
    // The window's saved size (when there is one), within the display's usable area.
    void savedWindowSize(int& width, int& height, SDL_DisplayID display) const;
    bool savedWindowMaximized() const;
    // The saved position, if it's still on a display.
    void restoreWindowPosition();
    void applyPlayerSettings(); // to a new player: engine, volume, mute, ROMs
    void settingsChanged();     // schedules a save
    // How long until a scheduled save is due, for the loop's wait.
    std::optional<ui::FrameScheduler::Clock::duration> untilSettingsSave(
        ui::FrameScheduler::TimePoint now) const;
    void saveSettingsIfDue(ui::FrameScheduler::TimePoint now);
    void saveSettings();
    void noteWindowPlacement();
    void notePanels();
    ui::SettingsStatus settingsStatus(const PlayerSnapshot& snapshot) const;
    void checkSettingsPaths(); // what's at the paths, for the Settings window
    void applySettingsEdits(const ui::SettingsEdits& edits, const PlayerSnapshot& snapshot);
    void showSettingsPicker(ui::SettingsPath which);
    // An event from a Settings picker: handles it and returns true, or returns false.
    static void setSettingsEventType(std::uint32_t type);
    bool handleSettingsEvent(const SDL_Event& event);
    void discardSettingsEvents();
    // What the UI shows before there's a player: the saved settings.
    const PlayerSnapshot& snapshotBeforePlayer();

    // Song lengths and ends (app_song_end.cpp). Songlengths.md5 from the settings' paths
    // (a standalone one, or HVSC's own), loaded on a thread of its own and handed to the
    // player as its length lookup; the song-end settings, for the player.
    std::filesystem::path songLengthsFile() const;
    void loadSongLengths();    // at startup, and again when the paths change
    void pollSongLengths();    // takes a finished load
    void installSongLengths(); // gives the player the database (or none)
    SongEndOptions songEndOptions() const;
    void applySongEnd();       // the settings' song ends, to the player and the UI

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
    ui::PlayerFrames playerFrames_;
    bool playing_ = false; // the player's last snapshot said Playing

    // The output outlives the player, which plays into it. Both only in run().
    std::unique_ptr<AudioOutput> output_;
    std::unique_ptr<Player> player_;
    AudioOutput::OpenParams outputParams_;
    std::vector<AudioDeviceInfo> devices_;
    AudioOutput::ActiveDevice activeDevice_;
    bool outputOpen_ = false;
    std::string outputError_;
    ReopenPolicy reopen_;
    RatePolicy ratePolicy_;
    // Nothing loaded, or stopped at the start of a subtune: the rate can change for free.
    bool rateChangeFree_ = true;
    DeviceIdlePolicy deviceIdle_;
    std::string notice_; // for the status bar
    struct PendingOpen {
        std::string path;
        int subtune = 0;
    };
    std::optional<PendingOpen> pendingOpen_; // the command line's tune, until audio starts
    Logged logged_;

    std::string iniPath_;
    std::string lastDirectory_; // UTF-8, where the open dialog starts

    std::unique_ptr<SettingsStore> settingsStore_; // null without a settings directory
    Settings settings_;      // what the app uses
    Settings savedSettings_; // what the file has
    std::optional<ui::FrameScheduler::TimePoint> settingsSaveAt_;
    ui::SettingsWindow settingsWindow_;
    ui::SettingsStatus pathStatus_; // checkSettingsPaths()
    PlayerSnapshot beforePlayer_;

    std::unique_ptr<library::SongLengthsLoader> songLengthsLoader_;
    std::shared_ptr<const library::SongLengths> songLengths_;
    std::filesystem::path songLengthsFile_; // loaded or being loaded; empty: none

    std::uint32_t wakeEvent_ = 0;
    std::atomic<bool> wakePending_ = false;
    std::uint64_t framesRendered_ = 0;
    std::optional<ui::FrameScheduler::TimePoint> started_; // run() only, not the self-test
#ifndef NDEBUG
    // SIGUSR2: the next of FLIPSID_DEBUG_ACTIONS, a comma-separated list gone through in a
    // loop (default "ab"): ab (switch engines), play, pause, stop, next, previous,
    // seek:<ms>, device:default, device:<part of a device name>, settings (open the window),
    // forever (toggle play forever).
    void runDebugAction();
    int debugActions_ = 0;
    int screenshotsRequested_ = 0; // SIGUSR1, see app.cpp
    int screenshotsTaken_ = 0;
#endif
};

} // namespace flipsid
