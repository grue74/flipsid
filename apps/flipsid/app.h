// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The flipSID app: the SDL window with an OpenGL 3.3 core context, Dear ImGui on top, the
// event-driven main loop (DESIGN §5.1), the player with its audio output, and the library
// (the index and its search, on the LibraryService's threads).
//
// The loop sleeps in SDL_WaitEventTimeout() until input arrives, another thread calls
// wake(), or a frame the UI asked for falls due (ui::FrameScheduler). An idle window
// costs no frames and no wake-ups. While a tune plays, a frame is due when the position
// display reaches its next whole second, and every 100 ms while the player is busy with a
// load, seek or engine switch.
//
// The UI draws the player's snapshot and the library's index and returns what the user
// asked for as ui::Commands; the app carries them out on the Player, the AudioOutput and
// the LibraryService, and writes the key events (loads, errors, device changes) to the
// log, all on the UI thread.

#pragma once

#include "command_line.h"
#include "device_policy.h"
#include "display_link.h"
#include "hvsc_view.h"
#include "sid_out_view.h"

#include <flipsid/hvsc/updater.h>

#include <flipsid/library/library_service.h>
#include <flipsid/library/song_lengths.h>
#include <flipsid/library/tree_filter.h>
#include <flipsid/library/user_song_lengths.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/platform/file_associations.h>
#include <flipsid/platform/power.h>
#include <flipsid/platform/single_instance.h>
#include <flipsid/platform/thread_priority.h>
#include <flipsid/player/player.h>
#include <flipsid/recording/tune_export.h>
#include <flipsid/playlist/liked_songs.h>
#include <flipsid/playlist/playlist.h>
#include <flipsid/playlist/tune_markers.h>
#include <flipsid/playlist/tune_overrides.h>
#include <flipsid/profiles/profile_store.h>
#include <flipsid/profiles/resolve.h>
#include <flipsid/settings/settings.h>
#include <flipsid/sidout/sid_out_service.h>
#include <flipsid/ui/about_window.h>
#include <flipsid/ui/frame_scheduler.h>
#include <flipsid/ui/hardsid_setup_window.h>
#include <flipsid/ui/priority_help_window.h>
#include <flipsid/ui/hvsc_window.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/player_frames.h>
#include <flipsid/ui/settings_window.h>
#include <flipsid/ui/theme_editor.h>
#include <flipsid/ultimate/ultimate_service.h>
#include <flipsid/mixer/mixer_controller.h>

#include <SDL3/SDL.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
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
    // Linux: the window's icon from the PNGs compiled in. macOS and Windows take it from
    // the bundle and the exe.
    void setWindowIcon();
    void startAudio();
    void stopAudio();
    // Opens the device at its own rate, or at the stream's while a rate change would
    // interrupt the tune (RatePolicy). If it doesn't open and SID hardware is ticked, the
    // null device opens in its place (unless nullFallback is off): false all the same.
    bool openOutput(std::string deviceId, bool nullFallback = true);
    // The null device (DESIGN §7.3): this computer stays silent, the player keeps its
    // clock and the SID hardware plays on. reason: why no real device is open, for the UI.
    // chosen: on purpose (local output off, #421), so logged as such, not as a warning.
    bool openNullOutput(std::string reason, bool chosen = false);
    bool nullOutputWanted() const;
    // Once a loop: opens the null device when a HardSID entry gets ticked with no device
    // open, lets go of it when the last one is unticked, and goes back to a real device
    // when the system's list has a new one (NullDevicePolicy).
    void updateNullOutput();
    // After an open or a reroute: whether the stream should move to the device's rate, now
    // (only if mayReopen) or at the next transition.
    void checkDeviceRate(bool mayReopen);
    // Before a load, subtune change, stop or seek: the rate change RatePolicy put off.
    void reopenForTransition();
    void refreshOutputInfo();
    void pollOutputEvents();
    // Once at startup, on Linux: a warning with the short setup when the audio threads would
    // get less than nice -11 (#200; the long one is Help > Playback Priority Help...).
    static void logPriorityHint();
    // The status bar's warning from dropouts_, and the frame that takes it away (#421).
    void updateDropoutWarning();
    void runLoop();
    void handleEvent(const SDL_Event& event);
    // Takes the player's snapshot, logs what changed and schedules the frames that show it.
    void updatePlayer();
    // A scripted run (app_scripted.cpp): the settings it changes for itself, and quitting
    // once the tune has played its time.
    bool applyScriptedRun();
    void updateScriptedRun(const PlayerSnapshot& snapshot);
    // Stops the audio device after a while without playing, and starts it again before
    // anything plays or while a transition needs it (DeviceIdlePolicy).
    void updateDeviceIdle(const PlayerSnapshot& snapshot);
    void wakeDevice();
    // Starts the device on its own thread (#357): Core Audio takes 0.2-0.7 s to power a Mac
    // mini's speakers up, which the main thread shouldn't wait for, and the player loads
    // the tune meanwhile; the audio ring paces it once the device runs. finishDeviceStart()
    // joins it and applies the result; everything that stops, closes or reopens the output
    // calls it first, and the wake event does once the start is over.
    void startDevice();
    void finishDeviceStart();
    bool onBattery();
    void logPlayerChanges(const PlayerSnapshot& snapshot);
    void renderFrame();
    void applyCommands(const ui::Commands& commands, const PlayerSnapshot& snapshot);
    ui::OutputView outputView() const;
    void updateVisibility();
    void updateContentScale();
    // rememberFolder: the file dialogs start in the file's folder next time (not for tunes
    // played from the library).
    void openFile(const std::string& path, std::string_view source, int subtune = 0,
                  bool rememberFolder = true);
    // The folder of a file (UTF-8) that File > Open, Import Playlist or Export Playlist
    // took: where the next of them starts, whichever it is (#319). The Settings window's
    // pickers start where their current choice is, and leave it alone.
    void rememberFolderOf(const std::string& file);

    // The file dialogs: File > Open's, File > Import Playlist's (several files can be
    // picked), Export Playlist's (a save dialog), and the Settings window's pickers
    // (picker: which one). One at a time (FileDialogGate); a request while one shows is
    // logged and dropped. start: where it opens (UTF-8; for a save dialog the file's name
    // too), empty for the system's choice.
    // HvscExisting, HvscDownload and HvscSid: the folder pickers of the first start's
    // question and the HVSC window (app_hvsc.cpp), which fill a field and set nothing.
    enum class DialogUse { Open, ImportPlaylists, ExportPlaylist, ExportTune, HvscExisting, HvscDownload, HvscSid };
    void showOpenDialog();
    void showImportDialog();
    void showFileDialog(std::optional<ui::SettingsPath> picker, bool folder,
                        const SDL_DialogFileFilter* filters, int filterCount,
                        const std::string& start, DialogUse use = DialogUse::Open);
    // A dialog closed, with a file or folder (UTF-8), or without one.
    void onFileDialogClosed(std::optional<ui::SettingsPath> picker, const std::string* path);

    // Logs the error and, in the interactive app, shows it in a message box.
    void fatal(const std::string& message);

    // The settings (app_settings.cpp). Loaded before the window and the audio open, and
    // applied to what they're for; saved on the UI thread a second after the last change,
    // and on quit.
    void loadSettings(const std::string& prefDir);
    // flipSID's own banners into <settings>/banners/, where the banner picker starts, for
    // mixing with any theme: each one that isn't there.
    static void copyBundledBanners(const std::string& prefDir);
    // flipSID's own ROMs beside the app (findBundledRoms()); empty when left out.
    static std::string bundledRomDirectory();
    // The settings' ROM folder, or flipSID's own without one.
    std::string romDirectoryInUse() const
    {
        return settings_.romDirectory.empty() ? bundledRoms_ : settings_.romDirectory;
    }
    std::string bundledRoms_;
    // The window's saved size (when there is one), within the display's usable area.
    void savedWindowSize(int& width, int& height, SDL_DisplayID display) const;
    bool savedWindowMaximized() const;
    // The saved position, if it's still on a display.
    void restoreWindowPosition();
    void applyPlayerSettings(); // to a new player: profiles, volume, mute, ROMs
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
    void onSettingsPicked(ui::SettingsPath which, const std::string& path);
    // What the UI shows before there's a player: the saved settings.
    const PlayerSnapshot& snapshotBeforePlayer();

    // Song lengths and ends (app_song_end.cpp). The library's Songlengths.md5 (a
    // standalone one, or HVSC's own), handed to the player as its length lookup; the
    // song-end settings, for the player.
    void takeSongLengths(const library::LibraryIndex* index); // a new index's, if new
    void installSongLengths(); // gives the player the database (or none)
    // songlengths.user.md5 (user_song_lengths.h, #143): the user's own lengths, in front
    // of the database.
    void loadUserLengths(const std::string& prefDir);
    void saveUserLengths();
    void applyLengthCommands(const ui::Commands& commands);
    // What an override is measured against, since one that changes nothing isn't stored
    // (tune_overrides.h): the tune's header chip (0: none to compare with), and a subtune's
    // length from Songlengths.md5, with the user's own in front when asked.
    std::uint16_t headerChipOf(const library::Md5& md5) const;
    std::optional<std::uint32_t> lengthEverywhere(const library::Md5& md5, std::uint32_t subtune,
                                                  bool withUsers) const;
    // What the playing playlist entry has of its own (DESIGN §4.4 "Overrides"): its
    // length (#320), in front of the database, and its chip or profile (#158), in front
    // of the tune's and the defaults. For that tune's subtune only.
    struct EntryOverrides {
        std::string md5; // 32 lowercase hex digits, as the player asks
        std::uint32_t subtune = 0;
        std::optional<std::uint32_t> lengthMs;
        ProfileChoice choice; // nothing chosen: no profile id, chip Auto
        bool operator==(const EntryOverrides&) const = default;
    };
    // nullopt for an entry with none.
    static std::optional<EntryOverrides> entryOverridesOf(const PlaylistEntry& entry);
    // Hands the player's lookups what's new of them.
    void setEntryOverrides(std::optional<EntryOverrides> overrides);
    SongEndOptions songEndOptions() const;
    // An active mixer in automatic control (OSC, #432): its fader follows the player's
    // fades, when "Fade out" has them, and goes back up for the next song.
    bool mixerFades() const;
    bool fadeHeard() const;     // something ramps the level: flipSID's own audio or a mixer
    // Whether the mixers send their meters: while a row shows them (#443).
    void meterMixers(bool shown);
    void applySongEnd();       // the settings' song ends, to the player and the UI

    // Liked Songs (app_liked.cpp, DESIGN §4.4): liked.json, loaded with the settings and
    // saved with them, and the panels' likes.
    void loadLiked(const std::string& prefDir);
    void saveLiked();
    void applyLike(const ui::LikeRequest& request);
    // Several likes or unlikes at once: the liked ones in their order on top, or at
    // `before` (a row of Liked Songs as shown) when they were dropped there (#372, #381).
    void applyLikes(const std::vector<ui::LikeRequest>& requests, std::optional<std::size_t> before = std::nullopt);
    LikedSong likedSongOf(const ui::LikeRequest& request) const;

    // Playlists (app_playlist.cpp, DESIGN §4.4): playlists/<id>.json, loaded with the
    // settings and saved with them; the panel's edits; playing them. Liked Songs is one
    // too, made from liked_ (its id is ui::likedPlaylistId).
    // A file as it was last read or written: when its size or time differs, it may have
    // been changed outside flipSID (#367).
    struct FileStamp {
        std::uintmax_t size = 0;
        std::filesystem::file_time_type time{};
        bool operator==(const FileStamp&) const = default;
    };
    static std::optional<FileStamp> stampOf(const std::filesystem::path& file); // nullopt: none
    struct PlaylistSlot {
        std::string id;
        std::unique_ptr<PlaylistStore> store; // null without a settings directory
        std::shared_ptr<const Playlist> playlist = std::make_shared<const Playlist>();
        Playlist saved; // what the file has
        std::optional<FileStamp> stamp; // of the file, when it was last read or written
        // Changed outside flipSID while there are changes here too (#367): what the file
        // has now, or `gone` when it was removed. Nothing is written to it until the user
        // picks one of the bar's choices.
        std::optional<Playlist> theirs;
        bool gone = false;
    };
    void loadPlaylists(const std::string& prefDir);
    // The playlists that come with flipSID (assets/playlists/), made the user's own: on
    // the first run, and by Settings' Restore Stock Playlists. One by that name gets the
    // songs it lacks at its end; one that isn't there is made (`made` counts them).
    // Returns how many songs went in.
    std::size_t restoreBundledPlaylists(std::size_t* made = nullptr);
    void restoreBundledPlaylistsByHand(); // and says what it did
    // SID files (#163): offered as an opener once per install at start; the default only
    // from Settings, where the status bar says how it went.
    void registerSidFiles(const char* why);
    void claimSidFiles();
    // The answer to "Open SID files with flipSID?": never asked again; Yes claims them (on
    // Windows, Default apps opens when another program has them).
    void answerSidFiles(bool open);
    bool sidFilesQuestionDue_ = false; // asked once the first start's question is answered
    // A playlist's file, read; what couldn't be used is logged.
    static Playlist readPlaylistFile(PlaylistStore& store);
    // Reload Playlists from Disk (#366): files added to the folder become playlists, ones
    // removed close (what plays from one plays on with nothing after), changed ones are
    // read again, and Liked Songs' file too.
    void reloadPlaylists();
    // Liked Songs' file read again when it changed on disk. Returns whether it had.
    bool reloadLiked();
    // Files changed outside flipSID (#367), looked for when the window gets focus and
    // before a save: one without changes here is read again; one with changes here too
    // gets a bar on its playlist (theirs/gone) and its tab opens. New files are added on
    // focus. Returns whether anything changed.
    bool checkPlaylistFiles(bool newFiles);
    enum class Outside { Same, Read, Asked, Gone };
    Outside checkPlaylistFile(PlaylistSlot& slot);
    bool checkLikedFile();
    void resolveOutsideChange(const ui::Commands::OutsideChange& choice);
    // The name of the playlist's file without ".json" (#363): its id when it was read,
    // until a rename renames the file. What settings keep, for the next start.
    static std::string fileIdOf(const PlaylistSlot& slot);
    // Where listening stopped in a playlist (#371), by its file id: the row, found again.
    std::optional<std::size_t> stoppedAt(const std::string& fileId, const Playlist& playlist) const;
    // Whether a file name (folded, foldPlaylistId()) is another playlist's id or file, a
    // file in the folder, or Liked Songs'.
    bool playlistIdTaken(const std::string& folded, const PlaylistSlot* except);
    // Renames the playlist's file after its name, when it isn't already. Returns whether
    // it did; a failure is logged and the file keeps its name.
    bool renameFile(PlaylistSlot& slot);
    void savePlaylists();
    PlaylistSlot* slotOf(std::string_view id);
    // Null for an id that isn't there.
    std::shared_ptr<const Playlist> playlistOf(std::string_view id);
    std::shared_ptr<const Playlist> likedPlaylist();
    // Liked Songs changed from `was`: what plays from it is followed.
    void likedChanged(const std::shared_ptr<const Playlist>& was);
    // A new playlist with a name made unique; opened in a tab when `open`. Returns its id.
    std::string createPlaylist(std::string name, std::vector<PlaylistEntry> entries, bool open);
    // `oldOf`: each new entry's old number (nullopt: added), so the playing entry and the
    // play order keep their place (PlayOrder::update()).
    void changePlaylist(const std::string& id, Playlist playlist,
                        const std::vector<std::optional<std::size_t>>& oldOf);
    void followPlaying(const std::vector<std::optional<std::size_t>>& oldOf);
    // An empty id: the tab in front, or a new playlist when none is open.
    std::string targetPlaylist(const std::string& id);
    // Returns which of `entries` went in: with settings_.noDuplicates, not those the
    // playlist has already (#402), which the status bar mentions.
    std::vector<bool> addEntries(const std::string& id, std::vector<PlaylistEntry> entries,
                                 std::optional<std::size_t> before, bool play);
    void removeEntries(const std::string& id, const std::vector<std::size_t>& rows);
    void applyPlaylistCommands(const ui::Commands& commands);
    // Colour markers on entries (#368); Liked Songs' are kept with its songs.
    void setMarker(const ui::Commands::SetMarker& marker);
    // Where an entry plays from: the collection's file, else the one it was added from.
    std::string entryFile(const PlaylistEntry& entry) const;
    // byHand: picked by the user, which starts a shuffled order again from it. Not by hand,
    // the playlist is moving `onward` (+1/-1): an entry whose file isn't known is passed
    // over for the next one along the order that has one, so a missing tune doesn't stop
    // the playlist (seen 2026-11-14).
    void playEntry(const std::string& id, std::size_t row, bool byHand = true, int onward = 1);
    void playNextEntry(); // after playingEntry_, by the play order
    // Whole-tune entries (an older version's) into their subtunes, once the index can say
    // how many each has (DESIGN §4.4: playlists hold subtunes only).
    void expandWholeEntries();
    void expandWholeEntries(const std::string& id);
    // Moves on when what the playlist plays has ended.
    void updatePlaylist(const PlayerSnapshot& snapshot);
    // Files and folders dropped on the window, in front of entry `before` (nullopt: at the
    // end); `play`: the first of them plays too. A single tune with several subtunes is
    // asked about, by a menu at `at`. Playlist files (.m3u) among them are imported.
    void addFilesToPlaylist(const std::vector<std::string>& paths, bool play,
                            std::optional<std::size_t> before,
                            std::optional<std::pair<float, float>> at);
    // Files and folders dropped from the file manager (user rule 2026-12-09). On the
    // playlist (`onPlaylist`: its panel, tabs included) they're added, in front of `before`,
    // and nothing starts. Elsewhere one tune plays as a double-click plays it, not added;
    // several, or a folder, which can only play from a list, go to the playlist's end and
    // the first plays.
    void dropFiles(const std::vector<std::string>& paths, bool onPlaylist,
                   std::optional<std::size_t> before, std::optional<std::pair<float, float>> at);
    // .m3u files (UTF-8 paths, #155) as new playlists, each named after its file; the
    // first one opens in a tab. Tunes that aren't found are left out and counted.
    void importPlaylists(const std::vector<std::string>& paths);
    // Export Playlist (#317): asks where to save the playlist `id` (empty: the tab in
    // front) as an .m3u file, then writePlaylistFile() writes the one asked about.
    void askExportPlaylist(const std::string& id, bool fullPaths, bool json = false);
    // The playlist as an .m3u file at `file` (UTF-8). fullPaths: each tune's file as it is
    // on this computer; else its path in the collection, as Phosphor has them, and the
    // whole path only for a tune outside it.
    // json: flipSID's own file instead (#365), the playlist as it's saved (Liked Songs' in
    // its file's form, with when each was liked).
    void writePlaylistFile(const std::string& id, bool fullPaths, const std::string& file, bool json = false);
    std::optional<ui::Commands::ExportPlaylist> exporting_; // while its save dialog shows

    // File > Export Tune as WAV (app_export.cpp, #180).
    bool tuneExportable(const PlayerSnapshot& snapshot) const;
    void askExportTune();
    void startTuneExport(recording::TuneExportJob job, const std::string& file);
    void pollTuneExport(); // every frame: the status bar's progress, then the result
    std::optional<recording::TuneExportJob> exportingTune_; // while its save dialog shows
    recording::TuneExporter tuneExporter_;
    std::string exportTuneTitle_;
    std::chrono::steady_clock::time_point exportStarted_;

    // SID profiles (app_profiles.cpp, DESIGN §4.2): profiles.json, loaded with the
    // settings and saved with them; the player's settings lookup, which resolves each
    // tune's profile and clock; what the Engine panel shows and asks for.
    void loadProfiles(const std::string& prefDir);
    void saveProfiles();
    // overrides.json (tune_overrides.h, #158): what the user chose for tunes everywhere.
    void loadTuneOverrides(const std::string& prefDir);
    void saveTuneOverrides();
    void loadTuneMarkers(const std::string& prefDir);
    void saveTuneMarkers();
    // After a full index: markers of tunes the collection no longer has follow their path
    // or go (#369).
    void reconcileTuneMarkers();
    void setTuneMarkers(const ui::TuneMarkerRequest& c);
    // What a subtune resolves to, the playing entry's and the tune's choices included: the
    // same on the player's worker (installProfiles()) and for the panels.
    static ResolvedProfile resolveFor(const ProfileSet& profiles, const TuneOverrides& tunes,
                                      const std::optional<EntryOverrides>& entry,
                                      const SettingsQuery& query, const PlaybackOptions& playback);
    void installProfiles(); // gives the player a lookup over the current profiles
    void changeProfiles(ProfileSet profiles); // the panel's edits: used at once, saved later
    // What plays now resolves to, for the panel and the log.
    ui::ProfilesView profilesView(const PlayerSnapshot& snapshot);
    void applyProfileCommands(const ui::Commands& commands);
    // The app's playback settings the lookup resolves with (the forced clock, the stereo
    // mix): a profile's before #241.
    PlaybackOptions playbackOptions() const
    {
        return {settings_.clock, settings_.stereo, settings_.dualSid, settings_.dualSidProfile};
    }

    // The library (app_library.cpp): the service that loads, checks and indexes the
    // collection on its own threads, fed from the settings' paths; the browser's filter;
    // and what the library's panels ask for.
    void startLibrary(const std::string& prefDir);
    void applyLibrarySources(); // after the settings' paths change
    // Polls the library's status while it's busy (its progress doesn't wake the loop).
    void updateLibrary();
    ui::LibraryView libraryView();
    void applyLibraryCommands(const ui::Commands& commands);

    // Ultimate devices as outputs (app_ultimate.cpp, DESIGN §7.1): the service with a worker
    // per device, fed from the settings. A new tune or subtune in the snapshot goes to the
    // active devices, and the emulation waits for them; a stop stops them.
    void startUltimate();          // after the audio: the devices' info is checked
    void stopUltimate();           // on quit: resets and timing put back, briefly
    void applyUltimateDevices();   // settings_ to the service
    void applyUltimateCommands(const ui::Commands& commands);
    // Quits, unless a device set to "Ask" may be playing: then it asks first (not when a
    // signal asked, with nobody to answer).
    void requestQuit(bool bySignal);
    // A change of the device list; asks first when it lets go of a device set to "Ask"
    // that may be playing.
    void changeUltimateDevices(std::vector<UltimateDeviceSettings> devices);
    void applyUltimateChange(std::vector<UltimateDeviceSettings> devices);
    void answerUltimate(ui::UltimateAnswer answer, bool remember);
    std::optional<ui::OutputView::UltimateQuestion> ultimateQuestion_;
    std::optional<std::vector<UltimateDeviceSettings>> ultimatePending_; // waits for the answer
    // The answers to "Ask", for the devices being let go of (by id) and for the quit.
    std::map<std::string, UltimateQuit> ultimateDisconnectAnswers_;
    std::optional<UltimateQuit> ultimateQuitAnswer_;
    void holdForUltimate();        // after a command that starts something: wait for them
    void releaseUltimateHold(const char* why);
    void updateUltimate(const PlayerSnapshot& snapshot);
    // Mixers (#432, app_mixer.cpp): the controller made for the settings' mixers, and the
    // fades followed on them.
    void applyMixers();
    void updateMixers(const PlayerSnapshot& snapshot);
    void applyMixerCommands(const ui::Commands& c);
    void fillMixerView(ui::OutputView& view) const;
    bool ultimateActive() const;   // a device is an active output: no pause, no seek
    void fillUltimateView(ui::OutputView& view) const;

    // USB SID hardware as an output (app_sid_out.cpp, DESIGN §7.3): the SID-out service,
    // made when a HardSID entry is first ticked and kept until quit.
    void applySidOutDevices();     // settings_ to the service; after the audio
    void applySidOutCommands(const ui::Commands& commands); // the Output tab's rows and editor
    void changeUsbSidDevices(std::vector<UsbSidDeviceSettings> devices);
    void testSidOut(const std::string& id, sidout::SidOutTestKind kind, std::uint8_t socket,
                    double seconds = 0.0);
    bool ensureSidOut();           // the service, made for the first ticked entry or test
    // The service's status, for the rows; once a loop. Also the failures (DESIGN §7.3,
    // "Failures as built"): the notice and the pause rule for a lost unit, the resume when
    // it is back, and the hold against App Nap while a tune plays on it.
    void updateSidOut(const PlayerSnapshot& snapshot);
    void sidOutSystemSleep();      // the computer is about to sleep: silence, close
    void sidOutSystemWake();
    void noteSidOutPlan();         // a status bar notice when a tune gets the wrong chips
    void fillSidOutView(ui::OutputView& view) const;
    UsbSidRole sidOutRole(const UsbSidDeviceSettings& device) const;
    void stopSidOut();             // on quit: silence and close, before the player goes
    void releaseSidOut();          // after the player: the service owns the stream it wrote
    bool sidOutActive() const;     // an entry is ticked: the null audio device may open

    // HVSC's download and update (app_hvsc.cpp, DESIGN §8.1): the updater with its one
    // worker thread, the HVSC window, the first start's question, and the release check
    // at startup. What they decide without a window is hvsc_view.h's.
    // With the settings: where a download goes, and whether the first start's question is due.
    void loadHvsc(const std::string& prefDir);
    void startHvsc();  // after the first frame: the updater, and the check when it is due
    // On quit: cancels and waits (the window hidden), and puts what a job that ended in
    // the wait found into the settings; before SDL goes and the settings are saved.
    void stopHvsc();
    // Once a loop, window shown or not: a finished job's result is taken (the settings'
    // stamp, the collection's folder, the rescan), and while one runs its progress is
    // polled and the hold against App Nap kept.
    void updateHvsc();
    // After a frame, while HVSC updates or the library scans: the next frame, at the
    // "Display refresh" rate, for their progress.
    void scheduleProgressFrames(ui::FrameScheduler::TimePoint now);
    ui::HvscView hvscView();
    // Help > About flipSID...: the version, the build and where the log is.
    ui::AboutView aboutView() const;
    void applyAboutCommands(const ui::AboutCommands& c);
    void applyHvscCommands(const ui::HvscCommands& commands);
    void openHvscWindow();
    // Reads what is at the settings' HVSC folder on a thread of its own (HvscFacts): a
    // folder on a network drive that has gone away mustn't stall the UI. Asked again while
    // one runs, it runs once more afterwards.
    void probeHvsc();
    void takeHvscFacts(HvscFacts facts);
    // The collection is in `root` now (#416): playlists' and Liked Songs' files under a
    // folder it was in before move there.
    void rebaseCollectionFiles(const std::string& root);
    void takeHvscJob(const hvsc::Updater::Snapshot& job); // a job is through
    void takeHvscDocuments(const hvsc::DocumentsResult& result, const std::string& folder);
    // `folder` empty: over the settings' collection. release 0: the latest.
    void startHvscUpdate(int release, const std::string& folder);
    // HVSC's documents alone into hvscDocumentsFolder_ (hvsc/documents.h); `sidFolder`
    // (may be empty) becomes the collection when they are in.
    void startHvscDocuments(const std::string& sidFolder);
    // Which release the documents in hvscDocumentsFolder_ are, when Settings' song lengths
    // are those (hvscDocumentsRelease_); read on this thread: a small file of the app's own.
    void readHvscDocuments();
    void checkHvscFolder(const ui::HvscFolderPath& folder);
    void showHvscFolderPicker(ui::HvscFolder which);
    void onHvscFolderPicked(ui::HvscFolder which, const std::string& path);
    // The settings' HVSC folder as Settings' own picker sets it, with what follows.
    void setHvscPath(const std::string& path);
    ui::HvscWindow hvscWindow_;
    std::unique_ptr<hvsc::Updater> hvscUpdater_;
    std::uint64_t hvscJobsSeen_ = 0;     // Updater::Snapshot::finished
    std::uint8_t hvscLoggedState_ = 0;   // the state and phase the log last named
    platform::ActivityHold hvscAwake_;   // an update with the window hidden isn't napped
    struct HvscProbe {
        std::thread thread;
        std::atomic<bool> done = false;
        HvscFacts facts; // the thread's until `done`
        // A quit doesn't wait for the thread: under `quiet` it is told so (`abandoned`),
        // and then ends without a word to the app or the log.
        std::mutex quiet;
        bool abandoned = false;
    };
    std::shared_ptr<HvscProbe> hvscProbe_; // the thread holds it too
    bool hvscProbeAgain_ = false;
    HvscFacts hvscFacts_;                // as of the last probe
    std::vector<std::string> hvscFolders_; // every folder the setting had this session (#416)
    std::string hvscRebasedTo_;            // the folder files were last moved to
    bool hvscStartupCheck_ = false;      // the weekly check waits for the first facts
    bool hvscStartupFacts_ = false;      // the first facts aren't in: a missing folder opens the window
    bool hvscUserCheck_ = false;         // the running check was asked for: its failure shows
    std::string hvscPathAtUpdate_;       // the settings' HVSC folder when the update started
    std::string hvscCheckMessage_;       // why that one failed
    std::string hvscDefaultFolder_;      // where a download goes unless told otherwise
    std::string hvscDocumentsFolder_;    // where the documents alone go ("hvsc-documents")
    std::optional<int> hvscDocumentsRelease_; // the release of the ones there, when in use
    std::string hvscSidFolderAtDocuments_; // the folder of SIDs the running documents job was given
    bool hvscAskFirstStart_ = false;     // "Where are your SID files?" is up
    ui::PathStatus hvscFolderCheck_;     // what its fields were told
    ui::PathStatus hvscDownloadCheck_;
    ui::PathStatus hvscSidCheck_;
    std::string hvscDrafts_[ui::hvscFolderCount]; // what is in the fields, by ui::HvscFolder
    std::optional<ui::HvscFolderPath> hvscPicked_; // a picker's answer, for one frame
    // How the settings file was read (nullopt without a settings directory), for
    // firstStartDue().
    std::optional<SettingsStore::Status> settingsLoaded_;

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
    // The null device is what's open: this computer is silent on purpose.
    bool outputSilent_ = false;
    std::string silentReason_; // why no real device is open
    // While no real device is open: a USB sound card that a running HardSID shares its
    // controller with (Windows refuses its open then), read once when the open failed.
    std::string bandwidthRival_;
    bool bandwidthChecked_ = false;
    NullDevicePolicy nullDevice_;
    bool nullWanted_ = false;       // nullOutputWanted() at the last updateNullOutput()
    // Local output off while SID hardware plays (#421): the null device keeps the time, so
    // no sound card is used and one that drops out can't hold the hardware up.
    bool nullByChoice_ = false;
    // While audio keeps dropping out, a reroute is logged once a minute with a count (#421).
    std::optional<std::chrono::steady_clock::time_point> rerouteLoggedAt_;
    std::size_t reroutesUnlogged_ = 0;
    // The nulldevice debug actions: as if a HardSID entry were ticked, and how many opens
    // of a real device "fail" from now on (-1: all of them).
    bool debugSidHardware_ = false;
    int debugFailOpens_ = 0;
    ReopenPolicy reopen_;
    RatePolicy ratePolicy_;
    DropoutWatch dropouts_; // the status bar's dropout warning (#421)
    // Nothing loaded, or stopped at the start of a subtune: the rate can change for free.
    bool rateChangeFree_ = true;
    DeviceIdlePolicy deviceIdle_;
    std::thread deviceStartThread_;
    std::atomic<bool> deviceStartDone_{false};
    bool deviceStartOk_ = false; // written by the thread before deviceStartDone_
    std::chrono::steady_clock::time_point deviceStartBegan_;
    // SDL_GetPowerInfo asks the system (IOKit on macOS); once a minute is plenty for the
    // idle policy's grace.
    std::optional<std::chrono::steady_clock::time_point> powerChecked_;
    bool onBattery_ = false;
    std::string notice_; // for the status bar
    struct PendingOpen {
        std::string path;
        int subtune = 0;
    };
    std::optional<PendingOpen> pendingOpen_; // the command line's tune, until audio starts
    std::optional<ScriptedRun> scripted_;    // --play-seconds: nothing is saved
    std::optional<ui::FrameScheduler::TimePoint> scriptedWakeAt_;
    bool scriptedHeard_ = false;
    bool scriptedDone_ = false;
    int exitCode_ = 0;
    Logged logged_;

    std::string iniPath_;
    std::string lastDirectory_; // UTF-8, where the open, import and export dialogs start

    std::unique_ptr<SettingsStore> settingsStore_; // null without a settings directory
    Settings settings_;      // what the app uses
    Settings savedSettings_; // what the file has
    std::optional<ui::FrameScheduler::TimePoint> settingsSaveAt_;
    ui::SettingsWindow settingsWindow_;
    ui::SettingsStatus pathStatus_; // checkSettingsPaths()
    // Themes (app_theme.cpp, DESIGN §5.8): flipSID's own themes/ beside the app, then the
    // user's in the settings folder.
    std::vector<std::filesystem::path> themeRoots() const;
    static std::vector<std::filesystem::path> bundledThemeRoots(); // the ones beside the app
    void refreshThemes();
    // Loads the theme (the built-in one for "" or one that's gone), its fonts and style,
    // and decides about its banner; `ask` lets it ask (not at startup). Between frames.
    void switchTheme(const std::string& id, bool ask);
    void applyThemeCommands(const ui::Commands& commands);
    void applyThemeEdits(const ui::ThemeEditorCommands& edits);
    // The current theme's entry in themes_ (the built-in one's when it's gone).
    ui::ThemeEntry currentThemeEntry() const;
    ui::ThemeEditor themeEditor_;
    ui::AboutWindow aboutWindow_; // Help > About flipSID...
    ui::HardSidSetupWindow hardsidSetupWindow_; // Help > HardSID USB Help... (#419, #421)
    ui::PriorityHelpWindow priorityHelpWindow_; // Help > Playback Priority Help... (Linux, #200)
    ui::PriorityDistro priorityDistro_ = ui::PriorityDistro::Other; // its tab, read as it opens
    std::vector<ui::ThemeEntry> themes_;
    std::string themeBannerPath_; // the current theme's banner (UTF-8); empty: none
    bool useThemeBanner_ = false; // shown instead of flipSID's own
    bool themeBannerEdgeToEdge_ = false; // ui::Theme::bannerEdgeToEdge
    // The top bar's banner (Settings::bannerPath, else the theme's when useThemeBanner_)
    // as an OpenGL texture; 0 for none.
    void loadBanner();
    unsigned bannerTexture_ = 0;
    ui::PathStatus bannerStatus_;
    std::string prefDir_; // UTF-8, ending in a separator; empty without one
    std::unique_ptr<library::LibraryService> library_;
    std::unique_ptr<ultimate::UltimateService> ultimate_;
    std::unique_ptr<mixer::MixerController> mixers_; // made once there are mixers
    struct SongKey {
        const TuneInfo* tune = nullptr;
        std::uint32_t subtune = 0;
        bool operator==(const SongKey&) const = default;
    };
    struct FadeKey {
        SongKey song;
        std::uint64_t startMs = 0;
        bool change = false;
        bool operator==(const FadeKey&) const = default;
    };
    SongKey mixerSong_;                       // the song last heard starting
    std::uint64_t mixerPositionMs_ = 0;       // where it was heard last, for restarts
    PlayState mixerState_ = PlayState::Empty; // as of the last updateMixers()
    std::optional<FadeKey> mixerFaded_;       // the fade the mixers were told about
    std::map<std::string, mixer::TestResult> mixerTests_; // the last Test per mixer id
    mutable std::vector<ui::OutputView::MixerTest> mixerTestViews_; // for the view
    mutable std::vector<ui::OutputView::MixerState> mixerStateViews_;
    bool mixerMetering_ = false; // the mixers were asked for their meters
    std::vector<ultimate::DeviceStatus> ultimateStatus_; // as of the last updateUltimate()
    std::unique_ptr<sidout::SidOutService> sidOut_;
    bool sidOutActive_ = false;
    bool sidOutAttached_ = false;        // the player writes the service's stream
    std::string sidOutDriven_;           // the entry the service plays through; empty: none
    std::string sidOutDriver_;           // and its name, for the entries that wait
    sidout::SidOutStatus sidOutStatus_;  // as of the last updateSidOut()
    std::string sidOutPlanNoticed_;      // the plan warning the status bar last showed
    std::uint32_t sidOutSkippedEpoch_ = 0;  // the epoch skipForSidOut() last took
    // The unit to drive (#315, part 2): the one the playing tune's SIDs are on, from the
    // scheduler's SocketPlan::elsewhere; empty: the first ticked.
    std::string sidOutWanted_;
    std::optional<ui::FrameScheduler::TimePoint> sidOutAwaySince_; // the driven unit not available since
    // What the scheduler's tune choices (#315) were made from: the library's choices, the
    // playing playlist and its playing entry.
    using SidOutChoicesKey = std::tuple<const TuneOverrides*, const Playlist*, std::optional<std::size_t>>;
    SidOutChoicesKey sidOutChoicesKey_{};
    SidOutChoicesKey sidOutChoicesKey();
    // Hands the service new tune choices when what they come from changed.
    void refreshSidOutChoices();
    // The status bar's Save of a switched SID (#315).
    void saveSidChoice(ui::Commands::SidChoiceScope scope);
    std::size_t sidOutSkips_ = 0;           // in a row
    // When the last test's result came, while the row still says it (usbSidTestNoteTime).
    std::optional<ui::FrameScheduler::TimePoint> sidOutTestAt_;
    double sidOutCalibrateSeconds_ = 0.0; // a debug action's length for the next measurement
    SidOutLossPolicy sidOutLoss_;        // the notice and the pause rule for a lost unit
    // Sleep and wake notices, from the first ticked entry or Test on; and the hold against
    // App Nap and idle sleep while the unit plays (no audio stream may be there to do it).
    std::unique_ptr<platform::SystemPower> systemPower_;
    platform::ActivityHold sidOutAwake_;
    bool debugSidOutAwake_ = false;      // the debug action usbsid:awake holds it too
    // outputView()'s: the rows' texts, and the views that point into them.
    mutable std::vector<UsbSidRowText> sidOutRows_;
    mutable std::vector<ui::OutputView::UsbSidDevice> sidOutViews_;
    // Each entry's status bar item and its "Play on" menu (#333), which the views point into.
    mutable std::vector<UsbSidStatusItem> sidOutItems_;
    mutable std::vector<std::vector<UsbSidPlayOnChoice>> sidOutChoices_;
    mutable std::map<std::string, std::vector<ui::OutputView::SidUse>> sidUses_; // by SID id
    mutable std::vector<ui::OutputView::PluggedUnit> pluggedUnits_;
    std::uint32_t sidOutListAsked_ = 0; // the unit list Add device waits for
    std::uint32_t sidOutUnitListsSeen_ = 0;
    mutable std::vector<std::vector<ui::OutputView::UsbSidDevice::PlayOnChoice>> sidOutChoiceViews_;
    // The values of the entry whose Debug window is open (#342); empty with none.
    mutable std::vector<UsbSidDebugValue> sidOutDebug_;
    mutable std::vector<ui::OutputView::UsbSidDevice::DebugValue> sidOutDebugViews_;
    UsbSidDebugRefresh sidOutDebugRefresh_; // the frames that keep an open one current
    mutable std::vector<ui::OutputView::UltimateDevice> ultimateViews_; // outputView()'s
    // What was sent to the devices, and whether the emulation waits for them.
    struct UltimateSync {
        std::shared_ptr<const TuneInfo> tune;
        std::uint32_t subtune = 0;
        std::uint64_t generation = 0;
        bool holding = false;
        ui::FrameScheduler::TimePoint heldSince{};
        bool failuresShown = false;
    };
    UltimateSync ultimateSent_;
    bool ultimateLoadIssued_ = false; // a load or subtune change is on its way to the snapshot
    bool ultimateDevicesPlaying_ = false; // sent and not stopped since
    // Typing that doesn't arrive (the user's report, 2026-10-08): noticed, logged once,
    // and SDL's text input turned on again.
    void checkTextInput();
    bool keyWithoutText_ = false;
    bool loggedKeyWithoutText_ = false;
    bool loggedTextInputOff_ = false;
    // Tunes skipped in a row because an active device can't play them; a full round of
    // the playlist stops it.
    std::size_t ultimateSkips_ = 0;
    bool ultimateSkipping_ = false; // skipForUltimate() is starting the next entry
    // Send what the snapshot shows even if it was sent: a start again of the same subtune.
    bool ultimateResend_ = false;
    // What holdForUltimate() saw, to tell a load that failed.
    struct UltimateHold {
        std::uint32_t errorCount = 0;
        bool wasPlaying = false;
    };
    UltimateHold ultimateHold_;
    // When updateUltimate() must run again (a hold's deadlines), window shown or not.
    std::optional<ui::FrameScheduler::TimePoint> ultimateWakeAt_;
    void ultimateWakeAt(ui::FrameScheduler::TimePoint when);
    void skipForUltimate(const PlayerSnapshot& s, const ultimate::DeviceStatus& device);
    // A tune the HardSID can't play (a 2SID tune on a UPlay or a Uno, #304) is skipped as
    // an Ultimate's is (user decision 2026-10-26), with the reason in the status bar.
    void skipForSidOut(const PlayerSnapshot& s);
    // "\"Title\" by Author", for a skip's notice.
    static std::string skippedTuneText(const PlayerSnapshot& s);
    // Where a skip goes on to, as Next would; nullopt to stop. `skips` counts the skips in
    // a row, so a playlist with nothing playable stops; `on` names the device for the log.
    std::optional<std::size_t> skipTarget(const PlayerSnapshot& s, std::size_t& skips,
                                          const std::string& on);
    // A status bar message that goes away by itself, unlike notice_ (which a load clears).
    static constexpr auto timedNoticeTime = std::chrono::seconds(30);
    std::string timedNotice_;
    ui::FrameScheduler::TimePoint timedNoticeUntil_{};
    // A hint about what a key or button just did: read at once, so gone sooner.
    static constexpr auto shortNoticeTime = std::chrono::seconds(4);
    void showTimedNotice(std::string text, std::chrono::seconds time = timedNoticeTime, bool warning = false);
    bool timedNoticeWarning_ = false;
    // At the last (first) subtune, why Next (Previous) does nothing (#399).
    void noteStepLimit(int step, const PlayerSnapshot& s);
    std::string subtuneNote_; // the display's word for it, while that subtune plays
    std::uint32_t subtuneNoteSubtune_ = 0;
    ui::FrameScheduler::TimePoint subtuneNoteUntil_{};
    // "Connecting to U64 Elite... 0.4s" while the emulation waits for slow devices; it
    // goes before every other status bar message.
    std::string ultimateConnecting_;
    std::string deviceName(const std::string& id) const;
    static std::string joinNames(const std::vector<std::string>& names);
    std::filesystem::path libraryCache_;
    library::LibraryStatus libraryStatus_; // as of the last updateLibrary()
    std::uint64_t libraryGeneration_ = 0;
    std::unique_ptr<library::TreeFilterWorker> browserFilter_;
    std::string browserFilterText_;
    std::shared_ptr<const library::LibraryIndex> filteredIndex_; // what the filter ran on
    PlayerSnapshot beforePlayer_;

    std::shared_ptr<const library::SongLengths> songLengths_; // the player's lookup's
    std::shared_ptr<const library::UserSongLengths> userLengths_ =
        std::make_shared<const library::UserSongLengths>();
    library::UserSongLengths savedUserLengths_;
    std::filesystem::path userLengthsFile_; // empty: not saved
    std::optional<EntryOverrides> entryOverrides_;     // the playing entry's, in the lookups
    std::optional<EntryOverrides> nextEntryOverrides_; // playEntry()'s, for the openFile() it calls

    std::unique_ptr<LikedSongsStore> likedStore_; // null without a settings directory
    // Immutable once made: the panels hold it through the frame.
    std::shared_ptr<const LikedSongs> liked_ = std::make_shared<const LikedSongs>();
    // The list the last tune was opened from, for the lists' playing marks.
    ui::PlayList playingList_ = ui::PlayList::Library;

    std::vector<PlaylistSlot> playlists_;
    std::filesystem::path playlistsFolder_; // empty without a settings directory
    std::string playingPlaylist_;             // the id of the one playingEntry_ is in
    std::optional<std::size_t> playingEntry_; // when playingList_ is Playlist
    std::uint32_t entrySteps_ = 0;            // Next and Previous in the playlist (LibraryView::entrySteps)
    PlayOrder playOrder_;                     // of the playing playlist
    std::shared_ptr<const Playlist> likedPlaylist_;
    std::shared_ptr<const LikedSongs> likedPlaylistFor_;
    std::shared_ptr<const library::LibraryIndex> likedPlaylistIndex_;
    std::uint32_t endStopsSeen_ = 0; // PlayerSnapshot::endStops
    // A playlist entry that didn't play: how long its error shows before the next one.
    static constexpr auto playlistErrorPause = std::chrono::seconds(5);
    std::uint32_t errorsSeen_ = 0;   // PlayerSnapshot::errorCount
    std::uint32_t failedLoadsSeen_ = 0; // PlayerSnapshot::failedLoads
    bool skipFailedLoad_ = false;    // skipAt_ is for an entry that didn't load
    std::optional<std::chrono::steady_clock::time_point> skipAt_;
    // SongEndOptions::advanceSubtunes: off while a playlist plays one subtune of a tune.
    bool advanceSubtunes_ = true;
    std::vector<std::string> droppedFiles_; // a drop's files, until it's complete
    // A drop the mouse made hovers first (SDL_EVENT_DROP_POSITION); files the system hands
    // over (macOS: Finder, `open`, a second launch) come without. Those are opened and
    // played, as a launch with the file would (#475), not added to the playlist.
    bool dropHovered_ = false;
    // One flipSID per settings directory (#475): later launches reach this one.
    std::unique_ptr<platform::SingleInstance> instance_;
    void handleInstanceMessages();
    // `activationToken`: a later launch's XDG_ACTIVATION_TOKEN (Wayland, #559), or empty.
    void raiseWindow(const std::string& activationToken = {});
    LikedSongs savedLiked_; // what the file has
    std::optional<FileStamp> likedStamp_;       // of its file, as last read or written
    std::optional<LikedSongs> likedTheirs_;     // changed outside with changes here (#367)
    bool quitting_ = false; // the last save: a playlist still asked about is kept as a copy

    std::unique_ptr<ProfileStore> profileStore_; // null without a settings directory
    std::unique_ptr<TuneOverridesStore> tuneOverridesStore_; // likewise
    std::shared_ptr<const TuneOverrides> tuneOverrides_ = std::make_shared<const TuneOverrides>();
    TuneOverrides savedTuneOverrides_;
    // Colour markers in the library (#369): markers.json.
    std::unique_ptr<TuneMarkersStore> tuneMarkersStore_;
    std::shared_ptr<const TuneMarkers> tuneMarkers_ = std::make_shared<const TuneMarkers>();
    TuneMarkers savedTuneMarkers_;
    std::shared_ptr<const library::LibraryIndex> markersReconciledFor_;
    // Whether settings.json had playback.clock and output.stereo: a converted schema-1
    // profiles.json brings its clock and stereo only when it hadn't.
    bool settingsHadClock_ = false;
    bool settingsHadStereo_ = false;
    // Immutable once made, so the player's lookup can hold it on its worker thread.
    std::shared_ptr<const ProfileSet> profiles_ = std::make_shared<const ProfileSet>();
    ProfileSet savedProfiles_; // what the file has
    // "Compare with" (not saved): this profile plays instead of the tunes' own.
    std::optional<std::string> compareProfile_;
    std::string lastCompared_; // the debug action "ab" goes back to it
    ResolvedProfile playingProfile_; // what plays resolves to (profilesView())
    std::string loggedProfile_;      // the last one the log named

    std::uint32_t wakeEvent_ = 0;
    std::atomic<bool> wakePending_ = false;
    std::uint64_t framesRendered_ = 0;
    std::optional<ui::FrameScheduler::TimePoint> started_; // run() only, not the self-test
#ifndef NDEBUG
    // SIGUSR2: the next of FLIPSID_DEBUG_ACTIONS, a comma-separated list gone through in a
    // loop (default "ab"): ab (switch engines), play, pause, stop, next, previous,
    // seek:<ms>, device:default, device:<part of a device name>, open (File > Open),
    // drop:<file path> (as if dropped on the window), playlistselect:<row> (a row of the
    // open playlist, as clicked), import (File > Import Playlist),
    // export:<file path> and exportfull:<file path> (the playlist in front as an .m3u
    // file, with collection or full paths), exportjson:<file path> (as flipSID's .json),
    // importfile:<file path> (as File > Import Playlist with that file), playentry:<row> (the playlist in front,
    // from 0), entrylength:<row>:<ms> (its own length there, 0 for none),
    // entrychip:<row>:<6581|8580|0> and tunechip:<row>:<6581|8580|0> (the chip it's played
    // as there, or its tune's everywhere), tunelength:<row>:<ms> (that row's song everywhere,
    // 0 for none), settings (open the window), about (Help > About), forever
    // (toggle play forever), browserfilter:<text> (the Browser's filter), reveal:<HVSC
    // path> (select a tune in the Browser), play:<HVSC path>, search:<text> (as if typed),
    // filter:<spec> (Search's filters, ui::applyFilterSpec()), sort:<column> or
    // sort:<column>:desc (title, author, ..., relevance), select:<row> (from 0),
    // playselected, filters (open the Filters popup), like (like or unlike what plays, as L),
    // addtoplaylist:<HVSC path>[#<subtune>][@<row>], removeentry:<row> (the tab in front's,
    // from 0), marker:<row>:<colour> (a colour marker on it; no colour: none),
    // tunemarker:<HVSC path>:<colour> (the library's marker on that tune),
    // tuneinfomenu:author / :released / :stil (Tune Info's value menus, #378),
    // browsersubtunes:<HVSC path> (a tune's subtunes open under it in the Browser, #374),
    // searchsubtunes:<row> (Search's result from 0, its subtunes shown or hidden), nextentry / previousentry (the transport's buttons while a playlist plays),
    // resume (Play with nothing loaded: where listening stopped in the tab in front), playentry:<n> (from 1), renameplaylist:<name>
    // (the tab in front, as Rename… would), reloadplaylists (File > Reload Playlists from
    // Disk), checkplaylists (as the window getting focus does), outside:save /
    // outside:file / outside:merge (the tab in front's bar about its file), output (the Output
    // panel to the front), ultimate:on / ultimate:off (every Ultimate device's checkbox),
    // usbsid:on / usbsid:off (every USB SID entry's, which claims or lets go of the unit),
    // usbsid:check (the first entry's Test: a status read), usbsid:test:<n> (a tone on its
    // socket n, 1-4), usbsid:new and usbsid:edit (the HardSID editor, for a new entry or
    // the first one), usbsid:pitch:raw / usbsid:pitch:corrected and usbsid:ppm:<n> (the
    // first entry's pitch option and clock offset), usbsid:playon:<n> (its "Play on": 0
    // automatic, 1-4 a socket) and usbsid:menu (the status bar's menu for that),
    // usbsid:debug (its Debug window, as the row's Debug button), usbsid:measure[:<seconds>] (its clock
    // measurement), usbsid:cancel (ends it), usbsid:use (stores what it offers),
    // usbsid:sleep / usbsid:wake (as the system's sleep and wake notices: the unit is
    // silenced and closed, then opened again), usbsid:awake (toggles the hold against App
    // Nap and idle sleep, to see it in `pmset -g assertions`),
    // answer:stop / answer:keep / answer:cancel (the Ultimate question; :remember after
    // stop or keep ticks "Remember this choice"), quit (File > Quit), playlistfilter (the
    // Playlist's filter box gets the focus), type:<text> (SDL text events, as typed),
    // textoff (SDL's text input turned off, #282), nulldevice:on / nulldevice:off (as if
    // no audio device opened: the null device, with or without a HardSID entry, #297),
    // nulldevice:once (only the next open fails, with no device listed: flipSID finds the
    // devices 2 s later and goes back by itself), status (logs the state, the position
    // and the device against the clock), hvsc (File > HVSC...), hvsc:check (its "Check
    // now"), hvsc:update (its update or download button, into the folder in its field;
    // nothing before the collection's folder was looked at), hvsc:cancel,
    // hvsc:folder:<folder> (as if picked for the Download field, and looked at at once, so
    // hvsc:update takes it with the window closed too), hvsc:documents[:<folder of SIDs>]
    // (the window's "fetch only HVSC's song lengths and tune info"), hvsc:choice:download|hvsc|documents
    // (picks that radio button, in the window and the question alike),
    // hvsc:status (logs the updater's state and what is known of the collection),
    // firststart (the question "Where are your SID files?", as the empty Browser's
    // button), firststart:folder:<folder> (as if picked for "Use a folder I have"),
    // firststart:use:<folder>, firststart:download[:<folder>] (the default folder without
    // one), firststart:documents[:<folder of SIDs>] and firststart:skip (its answers, as
    // Continue and Skip give them, with the tick as the question starts with it).
    void runDebugAction();
    // The hvsc and firststart actions (app_hvsc.cpp); false for another one.
    bool runHvscDebugAction(const std::string& action, ui::Commands& commands);
    int debugActions_ = 0;
    std::string typed_; // the debug action type:'s text, alive while SDL's event is queued
    int screenshotsRequested_ = 0; // SIGUSR1, see app.cpp
    int screenshotsTaken_ = 0;
#endif
};

} // namespace flipsid
