// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Everything inside the app window: the menu bar, the top bar (the transport, what plays
// and a seek bar), the status bar, and a dockspace with the player's panels (Engine,
// Output; the Engine panel edits SID profiles, DESIGN §4.2) and the library's (Browser,
// Search, Tune Info; library_panels.h, search_panel.h). Pure ImGui: it shows a
// PlayerSnapshot and a LibraryView and hands what the user asked for back as Commands,
// which the app carries out on the Player, the AudioOutput and the library after the
// frame. So the panels need no threads or devices, and the tests draw them with made-up
// snapshots.

#pragma once

#include <flipsid/engines/engine_settings.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/player/player.h>
#include <flipsid/profiles/profile_store.h>
#include <flipsid/profiles/resolve.h>
#include <flipsid/settings/settings.h>
#include <flipsid/ui/filter_curves_panel.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/hardsid_setup_window.h>
#include <flipsid/ui/hvsc_window.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/library_view.h>
#include <flipsid/ui/playlist_panel.h>
#include <flipsid/ui/search_panel.h>
#include <flipsid/ui/selection.h>
#include <flipsid/ui/settings_window.h>
#include <flipsid/ui/theme_file.h>

#include <imgui.h> // ImTextureID

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::ui {

// The audio output as the Output panel shows it.
struct OutputView {
    std::span<const AudioDeviceInfo> devices; // the last list (Commands::listDevices)
    std::string_view selectedDevice;          // OpenParams::deviceId; empty = system default
    bool open = false;                        // a device is open and started
    std::string_view deviceName;              // what's open
    std::string_view backend;                 // "Core Audio", "WASAPI", ...
    std::uint32_t sampleRate = 0;             // what the player renders at
    std::uint32_t deviceSampleRate = 0;       // what the device runs at (miniaudio converts)
    bool rateChangePending = false;           // moving to deviceSampleRate at the next transition
    std::uint32_t channels = 0;
    std::uint32_t deviceChannels = 0;         // the device's own; ours go to its first ones
    std::uint32_t latencyMs = 0;              // the device's own buffering
    std::uint32_t bufferMs = 0;               // the ring the player renders into
    std::string_view error;                   // why no real device is open
    // The null device stands in (DESIGN §7.3): open, but this computer is silent and SID
    // hardware plays the tune. error says why.
    bool silent = false;
    bool silentByChoice = false; // silent because local output is off while SID hardware plays (#421)
    // No real device opened, and a USB sound card shares its controller with a HardSID that
    // runs (Windows): its name ("Razer USB Sound Card"), or empty.
    std::string_view bandwidthRival;
    bool stereo = true;                       // multi-SID tunes mixed in stereo (Settings)
    bool dualSid = false;                     // 1-SID tunes on two chips at once
    float dualSidSeparation = 1.0f;           // 0: both in the middle, 1: hard left and right
    // The second chip's profile (empty: automatic), and what plays, for its picker.
    const ProfileSet* profiles = nullptr;
    std::string_view dualSidProfile;
    std::string_view playingProfileId;
    std::string_view playingProfileName;      // the left chip
    std::string_view dualSidAutoName;         // the other model's default profile
    bool localOutput = true;                  // false: muted to the OS, for Ultimate output
    bool fadeOut = true;                      // the fades on flipSID's own audio (Settings' times)
    bool fadeHeard = true;                    // something fades: local output or a fading mixer (#482)
    std::uint32_t fadeOutMs = 0;              // at a tune's end, for the tooltip
    std::uint32_t changeFadeMs = 0;           // before a change, for the tooltip

    // Ultimate devices (DESIGN §7.1): the settings and what each is doing.
    struct UltimateDevice {
        const UltimateDeviceSettings* settings = nullptr;
        std::string_view state;               // "Playing", "Failed", ... (DeviceState)
        std::string_view message;             // the error or skip reason
        std::span<const std::string> warnings;
        bool problem = false;                 // failed or skipped: shown in the error colour
    };
    std::span<const UltimateDevice> ultimateDevices;
    // USB SID devices (DESIGN §7.3), in the same list after the Ultimates: the settings
    // and what the SID-out service says of each.
    struct UsbSidDevice {
        const UsbSidDeviceSettings* settings = nullptr;
        std::string_view state;               // "Ready", "Playing", "Waiting", ...
        bool problem = false;                 // failed or in use: the error colour
        std::string_view facts;               // "HardSID 4U, USB 0-1.2, sockets 6581 6581 - -"
        std::string_view message;             // why it failed or is in use
        std::span<const std::string> warnings;
        std::string_view plan;                // the tune's chips and their sockets
        std::string_view test;                // the last test, or the one running
        // The same after the row's state, for a while after the result came: "Test: the
        // unit answers". Empty for a clock measurement, which keeps its line.
        std::string_view testNote;
        bool testFailed = false;
        bool testRunning = false;
        // The system refused to open the unit (the failure or the test's): the message
        // leads to the setup help (#419).
        bool setupHelp = false;
        bool bandwidthHelp = false;           // with setupHelp: the help's Dropouts page
        bool playing = false;                 // the unit plays a tune: no socket test
        // The clock measurement of this entry's unit (the editor's Measure): what it says
        // now, how far a running one is (0-1), and the offset a finished one offers.
        std::string_view calibration;
        bool calibrationFailed = false;
        bool calibrating = false;
        float calibrationProgress = 0.0f;
        std::optional<std::int32_t> calibrationOffer; // ppm, when good enough to store
        // Its item on the status bar while it is ticked (DESIGN §5): "6581 on 4U socket
        // 1", or its state; empty for none. A click opens the "Play on" menu.
        std::string_view statusText;
        // The tune plays on its unit. While a tune plays, only such an entry has its
        // item; with nothing playing every ticked entry has one, with its state.
        bool statusPlays = false;
        std::string_view statusTooltip;
        bool statusWarning = false;           // a SID on the other model, or not played
        bool statusProblem = false;           // failed, in use
        // That menu's rows, and the buttons of the row's "Play on" (#334): Automatic, then
        // each fitted socket.
        struct PlayOnChoice {
            std::uint8_t playOn = 0;          // UsbSidDeviceSettings::playOn
            std::string_view label;           // the menu's: "Socket 1: 6581, R4AR 3789"
            std::string_view button;          // "Auto", "6581 (Socket 1)"
            std::string_view tooltip;         // the button's
            bool current = false;
        };
        std::span<const PlayOnChoice> playOnChoices;
        // The lines of its Debug window (#342), one value each: the state, the clock, the
        // queue, the counters. Only filled for the entry MainWindow::usbSidDebugDevice()
        // names, so a closed window costs nothing.
        struct DebugValue {
            std::string_view name;            // "Queue"
            std::string_view value;           // "98 ms"
        };
        std::span<const DebugValue> debug;
    };
    std::span<const UsbSidDevice> usbSidDevices;
    // Mixers (#432): their settings, and each one's last Test ("Channel 3 is at -5.0 dB",
    // or why it couldn't be read), by id.
    std::span<const MixerSettings> mixers;
    struct MixerTest {
        std::string id;
        bool ok = false;
        std::string text;
    };
    std::span<const MixerTest> mixerTests;
    // Where each mixer's channel is (mixer::MixerState), read every 0.5 s.
    struct MixerState {
        std::string id;
        bool reachable = false;
        std::optional<float> faderDb;
        std::optional<bool> muted;
        bool fading = false;
        bool userFadedOut = false; // the row's Fade out, under way or done
        std::optional<float> inDb;  // the channel's meters (#443), while metering
        std::optional<float> outDb;
    };
    std::span<const MixerState> mixerStates;
    // The SID collection (#315): the SIDs that aren't fitted; the fitted ones are in the
    // entries' sockets.
    std::span<const UsbSidSpare> usbSidSpares;
    // Where each named SID is chosen, by its id: the SID chips window's Songs. Only filled
    // while that window is open.
    struct SidUse {
        std::string label;                  // "Commando #3", "Wizball (Galway favourites)"
        std::optional<std::uint32_t> tune;  // the index's tune, shown in the Browser
        std::string playlist;               // else the playlist entry's
        std::size_t row = 0;
    };
    const std::map<std::string, std::vector<SidUse>>* sidUses = nullptr;
    // The collection's defaults per kind of tune (#315).
    const std::array<UsbSidDefault, usbSidDefaultCases>* usbSidDefaults = nullptr;
    // The HardSID units plugged in that have no entry (#315, part 2), as the last list
    // found them: Add device offers them. `listing`: a list was asked for and hasn't come.
    struct PluggedUnit {
        std::string description; // "HardSID UPlay, USB 0-1.2"
        std::string location;    // "0-1.2"
        UsbSidKind kind = UsbSidKind::HardSid4U;
    };
    std::span<const PluggedUnit> pluggedUnits;
    bool listingUnits = false;
    // A device is an active output and pause and seek are off: an Ultimate can do neither,
    // and a HardSID not before its transport task (#310).
    bool ultimateActive = false;
    // The app asks what happens to the tune on devices set to "Ask": at quit, or when it
    // lets go of them (turned off, another address, removed).
    struct UltimateQuestion {
        bool quit = false;
        std::string names; // e.g. "U64 Elite" or "U64 Elite and Party C64"
        std::vector<std::string> ids; // theirs, for the app
    };
    const UltimateQuestion* ultimateQuestion = nullptr;
};

enum class UltimateAnswer : std::uint8_t { Stop, KeepPlaying, Cancel };

// The SID profiles as the Engine panel shows them.
struct ProfilesView {
    const ProfileSet* profiles = nullptr; // null: none to edit (the panel says so)
    // The profile what plays was resolved to (no id when nothing plays), why, and the
    // profile it's compared with, for the panel and the status bar.
    PlayingProfile playing;
    // The clock forced on every tune (settings.json), for the Defaults' Clock row.
    ClockMode forcedClock = ClockMode::Auto;
    // Dual SID (the Output panel's switch): on, the second chip's profile (empty:
    // automatic) and the profile Automatic stands for, for the Defaults' Second chip row.
    bool dualSid = false;
    std::string_view dualSidProfile;
    std::string_view dualSidAutoName;
};

// A default profile picked for one chip's tunes.
struct DefaultProfile {
    ChipModel model = ChipModel::Mos6581; // Mos6581 or Mos8580
    std::string id;
};

// Requests from the UI that the app carries out after the frame.
struct Commands;
// Asks for a frame within `seconds`, keeping an earlier request.
void redrawWithin(Commands& commands, double seconds);
// A fade of a second or more being heard now (the snapshot's fadeStartMs and fadeMs): the
// display and the status bar say so (user request 2026-10-28); a shorter one passes
// unremarked.
bool fadingNow(const PlayerSnapshot& player);

struct Commands {
    bool openFile = false; // show the open-file dialog
    bool importPlaylist = false; // show the dialog for playlist files (.m3u) to import
    bool reloadPlaylists = false; // read the playlists folder again (#366)
    // Write a playlist as an .m3u file, after asking where (DESIGN §4.4, #317).
    struct ExportPlaylist {
        std::string playlist;   // its id; empty: the Playlist panel's open one
        bool fullPaths = false; // each tune's whole path, not its path in the collection
        bool json = false;      // flipSID's own playlist file instead (#365): everything kept
    };
    std::optional<ExportPlaylist> exportPlaylist;
    bool exportTune = false;       // File > Export Tune as WAV: ask where, then render
    bool cancelTuneExport = false; // File > Cancel Tune Export
    bool openSettings = false; // show the Settings window
    std::optional<SettingsPath> openSettingsAt; // show it at that field (#417)
    bool openHvsc = false; // show the HVSC window (File > HVSC..., the status bar's item)
    bool openAbout = false; // Help > About flipSID...
    // Help > HardSID USB Help..., a refused open's Fix... (#419) and the status bar's
    // dropout warning (#421), each at its page.
    std::optional<HardSidHelpTopic> openHardsidHelp;
    bool openPriorityHelp = false; // Help > Playback Priority Help... (Linux, #200)
    bool openUserFolder = false; // Help > Open User Files Folder (the settings folder)
    bool openPlaylistsFolder = false; // Help > Open Playlists Folder
    bool openHvscFolder = false; // Help > Open HVSC Folder (Settings' HVSC folder)
    bool openLogFolder = false; // Help > Open Log Folder
    // Ask "Where are your SID files?" again (the empty Browser's button; hvsc_window.h).
    bool openFirstStart = false;
    bool quit = false;

    bool playPause = false; // play when paused or stopped, pause when playing
    bool stop = false;
    bool previousSubtune = false;
    bool nextSubtune = false;
    std::optional<std::uint32_t> subtune; // 1-based
    std::optional<std::uint64_t> seekMs;  // from the start of the subtune
    std::optional<bool> playForever;      // turn play forever on or off
    std::optional<bool> markCovers;       // View ▸ Mark Covers: the lists' cover icons on or off
    std::optional<bool> browserFollowsSearch;   // the lists' gear menus (#407)
    std::optional<bool> browserFollowsPlayback;

    // The Engine panel: SID profiles (DESIGN §4.2). Every change to a profile is its draft
    // (by its id), which plays at once; Save, Save as new and Revert decide what's kept.
    std::optional<Profile> profileDraft;
    std::optional<std::string> saveProfile;       // Save: the draft over its profile
    struct SaveAs {
        std::string id;   // the profile (its draft, if it has one) to save as a new one
        std::string name;
        bool takeDefaults = false; // the defaults that named it name the new one
    };
    std::optional<SaveAs> saveProfileAs;
    std::optional<std::string> revertProfile;     // drop the draft
    std::optional<std::string> removeProfile;     // after the confirmation
    std::optional<bool> restoreProfiles;          // the missing ready-made ones; true: replace clashes
    std::optional<DefaultProfile> defaultProfile;
    std::optional<ChipModel> unknownChipDefault;  // whose default unknown chips get
    std::optional<ClockMode> preferredClock;      // for tunes whose header doesn't say
    std::optional<ClockMode> forcedClock;         // on every tune; Auto: the header's
    // "Compare with" (not saved, DESIGN §4.2): this profile plays instead of the tunes'
    // own, or theirs again.
    std::optional<std::string> compareProfile;
    bool endCompare = false;

    bool listDevices = false;          // the device list is about to be shown: refresh it
    std::optional<std::string> device; // open this device (empty id = system default)
    bool reopenOutput = false;         // try the selected device again
    std::optional<float> volume;       // linear gain
    std::optional<bool> muted;
    std::optional<bool> stereo;        // multi-SID tunes mixed in stereo
    std::optional<bool> dualSid;       // the Output panel's "Dual SID"
    std::optional<std::string> dualSidProfile; // its second chip's profile; empty: automatic
    std::optional<float> dualSidSeparation; // 0..1, heard at once
    std::optional<bool> localOutput;   // flipSID's audio to the OS on or off
    std::optional<bool> fadeOut;       // the Output panel's "Fade out"
    bool openFadeSettings = false;     // Settings > Playback, where the fade times are
    // The Ultimate devices after an edit (added, changed, removed, (de)activated): the
    // whole list, in order.
    std::optional<std::vector<UltimateDeviceSettings>> ultimateDevices;
    std::optional<std::string> checkUltimate; // GET /v1/info on this device (by id)
    std::optional<std::vector<MixerSettings>> mixers; // the new list (#432); a new one has no id
    std::optional<std::string> testMixer;             // read this mixer's fader level (by id)
    struct MixerFader {
        std::string id;
        float db = 0.0f;
    };
    std::optional<MixerFader> mixerFader; // a manual mixer's fader, moved on its row
    struct MixerMuted {
        std::string id;
        bool muted = false;
    };
    std::optional<MixerMuted> mixerMuted; // its Mute button (the user's only)
    struct MixerUserFade {
        std::string id;
        bool out = false; // Fade out, or Fade in
    };
    std::optional<MixerUserFade> mixerUserFade; // its Fade out / Fade in button
    bool mixerMetersShown = false; // an active mixer's row was drawn: its meters are wanted
    // The USB SID devices after an edit, likewise; a new one has no id yet.
    std::optional<std::vector<UsbSidDeviceSettings>> usbSidDevices;
    std::optional<std::string> checkUsbSid;   // a status read of this entry's unit (by id)
    struct SocketTest {
        std::string id;        // the entry's
        std::uint8_t socket = 0; // 0-3
    };
    std::optional<SocketTest> testUsbSidSocket; // a tone on one socket of its unit
    // The row's "Play on" buttons and the status bar's menu: the socket this entry's tunes play on from now on
    // (0: the automatic choice), at once and for this session (#315: not saved).
    struct UsbSidPlayOn {
        std::string id;          // the entry's
        std::uint8_t playOn = 0; // 0, or a socket 1-4
    };
    std::optional<UsbSidPlayOn> usbSidPlayOn;
    // The status bar's Save of the switched SID (#315): the SIDs the playing tune is on now,
    // kept for it everywhere (whole or this subtune) or for its playlist entry.
    enum class SidChoiceScope : std::uint8_t { Tune, Subtune, Entry };
    std::optional<SidChoiceScope> saveSidChoice;
    // The SID chips window's changes (#315): the entries and the spares as they are now,
    // and the SIDs removed from the collection (a new spare has no id yet).
    struct UsbSidCollection {
        std::vector<UsbSidDeviceSettings> devices;
        std::vector<UsbSidSpare> spares;
        std::vector<std::string> removed;
    };
    std::optional<UsbSidCollection> usbSidCollection;
    // Add device opened: list the HardSID units plugged in (#315, part 2).
    bool listUsbSidUnits = false;
    // The collection's defaults per kind of tune (#315), as the SID chips window set them.
    std::optional<std::array<UsbSidDefault, usbSidDefaultCases>> usbSidDefaults;
    std::optional<std::string> calibrateUsbSid; // measure this entry's unit's clock (by id)
    bool cancelUsbSidCalibration = false;       // end the measurement that runs
    std::optional<UltimateAnswer> ultimateAnswer; // to OutputView::ultimateQuestion
    bool ultimateRemember = false; // and save it as the devices' choice (not Cancel)

    // The library's panels (library_panels.h, search_panel.h).
    std::optional<PlayRequest> playFile;        // open this tune from the library
    std::optional<LikeRequest> like;            // Liked Songs: like or unlike a song
    std::vector<LikeRequest> likes;             // several at once (the playlist's menu)
    // Playlists (DESIGN §4.4), each command naming its playlist by id.
    std::optional<PlaylistAdd> addToPlaylist;
    struct PlaylistRows {
        std::string playlist;
        std::vector<std::size_t> rows;
    };
    std::optional<PlaylistRows> removeFromPlaylist;
    // Colour markers (#368): set on these rows (empty marker: cleared).
    struct SetMarker {
        std::string playlist;
        std::vector<std::size_t> rows;
        std::string marker;
    };
    std::optional<SetMarker> setMarker;
    std::optional<TuneMarkerRequest> setTuneMarker; // the library's colour markers (#369)
    struct PlaylistMove {
        std::string playlist;
        std::vector<std::size_t> rows;
        std::size_t before = 0; // moveEntries()
    };
    std::optional<PlaylistMove> moveInPlaylist;
    struct EntryRef {
        std::string playlist;
        std::size_t row = 0;
    };
    std::optional<EntryRef> playEntry;
    // A playlist entry to show (#315): its playlist in front, the entry selected.
    std::optional<EntryRef> showEntry;
    std::optional<std::string> clearPlaylist;
    struct SubtuneChange {
        std::string playlist;
        std::size_t row = 0;
        std::uint32_t subtune = 1;
    };
    std::optional<SubtuneChange> changeEntrySubtune;
    // Entries' own length in their playlist (DESIGN §4.4 "Overrides", #320); nullopt: back
    // to the tune's own.
    struct EntryLength {
        std::string playlist;
        std::vector<std::size_t> rows;
        std::optional<std::uint32_t> ms;
    };
    std::optional<EntryLength> setEntryLength;
    // What entries play with in their playlist (#158): the chip they're played as (6581
    // or 8580; 0: the tune's) and the profile (its id; empty: none). nullopt leaves that
    // one as it is.
    struct EntrySound {
        std::string playlist;
        std::vector<std::size_t> rows;
        std::optional<std::uint16_t> chip;
        std::optional<std::string> profile;
        // The named SIDs it plays on in this playlist (#315); empty: the library's choice.
        std::optional<std::vector<std::string>> sids{};
    };
    std::optional<EntrySound> setEntrySound;
    // "Enter…" for an entry's length from outside its tab (the Browser's playlist rows):
    // the Playlist panel asks, starting with ms.
    std::optional<EntryLength> askEntryLength;
    // The same for tunes everywhere they play (overrides.json), and their lengths
    // everywhere (songlengths.user.md5).
    TuneChanges tunes;
    ShowRequests show; // the tunes' Show menus (MainWindow answers them itself)
    // A new playlist (a unique name made from `name`), with these entries, opened in a tab.
    struct NewPlaylist {
        std::string name;
        std::vector<PlaylistEntry> entries;
    };
    std::optional<NewPlaylist> newPlaylist;
    // The bar on a playlist whose file changed outside flipSID while it has changes here
    // too (#367): which of its buttons.
    struct OutsideChange {
        enum class Choice { SaveAnyway, UseFile, Merge };
        std::string playlist;
        Choice choice = Choice::SaveAnyway;
    };
    std::optional<OutsideChange> outsideChange;
    struct RenamePlaylist {
        std::string playlist;
        std::string name;
    };
    std::optional<RenamePlaylist> renamePlaylist;
    std::optional<std::string> deletePlaylist;
    // Rows of one playlist copied to the end of another, or moved there (taken out of the
    // first).
    struct PlaylistTransfer {
        std::string from;
        std::vector<std::size_t> rows;
        std::string to;
        bool move = false;
    };
    std::optional<PlaylistTransfer> transferEntries;
    // For the Playlist panel, from the Browser (MainWindow passes them on): a tab for the
    // playlist, and its rename and delete questions.
    std::optional<std::string> openPlaylist;
    std::optional<std::string> askRenamePlaylist;
    std::optional<std::string> askDeletePlaylist;
    // New Playlist from a menu: the Playlist panel asks for its name, then makes it with
    // these entries (newPlaylist).
    std::optional<std::vector<PlaylistEntry>> askNewPlaylist;
    std::optional<PlayModes> playModes; // new modes
    // The transport's previous and next while the playlist plays: its entries, not the
    // tune's subtunes (Left and Right stay the subtunes').
    bool previousEntry = false;
    bool nextEntry = false;
    std::optional<std::string> reveal;          // show this file or folder (UTF-8) in the file manager
    // Custom tunes' files (outside HVSC's own folders) to move to the Trash, from the
    // Browser's, Search's and the playlist's menus: askTrash is asked about first
    // (MainWindow), then comes back as trashFiles; a Shift-click gives trashFiles at once.
    std::vector<TrashFile> askTrash;
    std::vector<std::string> trashFiles;
    bool refreshLibrary = false;                // check the collection for changes
    bool rereadLibrary = false;                 // read every tune in it again
    std::optional<std::string> browserFilter;   // the browser's filter text changed; "" is none
    std::optional<library::SearchQuery> search; // LibraryService::search()
    std::optional<double> redrawIn;             // seconds: draw again then, without input
    std::optional<SearchCommands::Shown> searchShown; // new results on screen, for the log

    // Themes (DESIGN §5.8): View > Theme.
    bool listThemes = false;              // its menu is about to be shown: look for themes again
    std::optional<std::string> theme;     // switch to this one (ThemeEntry::id)
    bool editTheme = false;               // open the theme editor
    bool openThemesFolder = false;        // the user's themes/ in the file manager
    std::optional<bool> useThemeBanner;   // the answer to askThemeBanner()
    bool themeBannerRemember = false;     // and save it as Always or Never
    std::optional<bool> openSidFiles;     // the answer to askSidFiles()
};

class MainWindow {
public:
    // The display's subtune list, as a click on the subtune number opens it (a debug action).
    // Cmd/Ctrl+B (#407): the selected tune in the Browser, brought to the front; from the
    // Browser, back to where the keys were before it (#411): the playlist, at the entry it
    // had, or Search, at the same tune when its results have it.
    void toggleBrowserSearch(const LibraryView& library);
    void openSubtuneList() { subtuneListRequested_ = true; }
    // A word under the display's subtune number while that subtune plays (#399): "last"
    // after Next on the last one; empty for none.
    // The status bar's notice in the warning colour, to stand out (#401).
    void setNoticeWarning(bool warning) { noticeWarning_ = warning; }
    // The status bar's warning that the user's banner image can't be read (#417): a click
    // opens Settings at the banner. Empty text: none.
    void setBannerWarning(std::string text, std::string tooltip)
    {
        bannerWarning_ = std::move(text);
        bannerWarningTooltip_ = std::move(tooltip);
    }
    // The status bar's warning that audio keeps dropping out, or a HardSID keeps running
    // dry (#421): a click opens the help's Dropouts page. Empty text: none.
    void setDropoutWarning(std::string text, std::string tooltip)
    {
        dropoutWarning_ = std::move(text);
        dropoutWarningTooltip_ = std::move(tooltip);
    }
    // File > Export Tune as WAV: whether a tune is heard to export, and whether one is
    // being exported (the item is Cancel Tune Export then).
    void setTuneExport(bool available, bool running)
    {
        tuneExportAvailable_ = available;
        tuneExportRunning_ = running;
    }
    void setSubtuneNote(std::string note, std::uint32_t subtune)
    {
        subtuneNote_ = std::move(note);
        subtuneNoteFor_ = subtune;
    }
    // notice: a message from the app for the status bar (e.g. "folders can't be opened
    // yet"); empty for none. hvsc: what the HVSC window shows too, for the status bar's
    // item ("HVSC #86 is available", an update's progress).
    Commands draw(const PlayerSnapshot& player, const OutputView& output,
                  std::string_view notice = {}, const LibraryView& library = {},
                  const ProfilesView& profiles = {}, const HvscView& hvsc = {});

    // Shows this profile in the Engine panel (one just made by Save as new).
    void editProfile(std::string id);
    // The Engine panel's questions, as its buttons ask them (debug actions): the name for
    // Save as new, Delete's confirmation and Restore default profiles' name clashes.
    void askSaveProfileAs() { askSaveAs_ = true; }
    void askDeleteProfile() { askDelete_ = true; }
    void askRestoreProfiles() { askRestore_ = true; }
    // Debug actions too: the Engine panel in front with Profiles, Advanced and (reSIDfp, reSID)
    // Experimental open, and its profile list.
    void openAdvanced() { openAdvanced_ = true; }
    void openProfilePicker() { openPicker_ = true; }
    void openFilterCurves() { showFilterCurves_ = true; }
    void openSidChips() { showSidChips_ = true; }
    // The app fills OutputView::sidUses only while it is open.
    bool sidChipsOpen() const { return showSidChips_; }
    // Brings the Output panel to the front of its tabs (a debug action).
    void showOutputPanel() { showOutput_ = true; focusOutput_ = true; }
    // The default layout on the next frame, as View > Reset Layout asks for it.
    void resetLayout() { resetLayout_ = true; }
    // The View menu opened on the next frame (a debug action), and the submenu of the
    // group the tab `group` (a window name) is in; empty: just the menu.
    void openViewMenu(std::string group) { openViewMenu_ = true; openViewGroup_ = std::move(group); }
    // The HardSID editor, as "Add device..." and a row's Edit open it (debug actions).
    // `port` empty: the first unit of that model found, else the unit at that USB location.
    void addUsbSidDevice(UsbSidKind kind = UsbSidKind::HardSid4U, std::string port = {});
    void editUsbSidDevice(const UsbSidDeviceSettings& device);
    // The status bar's "Play on" menu of this HardSID entry (by id), as a click on its
    // item opens it (a debug action).
    void openUsbSidPlayOnMenu(std::string id) { playOnMenuAsked_ = std::move(id); }
    // The Debug window of this HardSID entry (by id), as its row's Debug button opens it
    // and brings it in front, as a window or as its node's tab (a debug action), and the entry whose values the open window shows; empty: closed.
    void openUsbSidDebug(std::string id);
    const std::string& usbSidDebugDevice() const { return usbSidDebug_; }
    // The selected row of the Output panel's device list, by id; empty when none.
    const std::string& selectedOutputDevice() const { return deviceSelected_; }

    // The library selection the panels share (selection.h).
    SelectionModel& selection() { return selection_; }
    // The Playlist panel: where files dropped from the file manager go, and its question
    // which subtunes of a dropped tune to add.
    PlaylistPanel& playlistPanel() { return playlist_; }
    const SelectionModel& selection() const { return selection_; }
    // Opens the Browser at a tune of the current index: its folders open, selected and
    // scrolled to.
    void showInBrowser(std::uint32_t tune);
    // Types a filter into the Browser's box; the app runs it (Commands::browserFilter).
    void setBrowserFilter(std::string_view text);
    BrowserPanel& browserPanel() { return browser_; }

    // Which panels are open, by panel name, for the settings file; and opening or closing
    // them from it (names it doesn't know are ignored, panels it doesn't list keep their
    // state).
    std::map<std::string, bool> panelVisibility() const;
    void setPanelVisibility(const std::map<std::string, bool>& panels);

    // The layout's tab groups (#471), as the View menu lists them: the dock nodes the
    // panels (a HardSID Debug window, Filter curves and SID Chips too) are in, left to
    // right and top to bottom, then the floating nodes; last, each a group of its own
    // with node 0, the windows without a place (never opened, or closed while floating:
    // they'd open floating). A group hidden whole is still listed, by the node its tabs
    // remember, so it can be shown again.
    struct TabGroup {
        ImGuiID node = 0;
        bool floating = false;
        std::vector<std::string> tabs;   // the windows' names, in tab order
        std::vector<std::string> labels; // as the menu shows them
        std::vector<bool> shown;
        bool allShown() const;
        bool anyShown() const;
    };
    std::vector<TabGroup> tabGroups() const;
    // One tab (a window name as TabGroup::tabs has it) shown or hidden; unknown names
    // are ignored.
    void showTab(std::string_view name, bool show);
    // A whole group: hidden, it remembers which tabs were shown, and shown again it brings
    // those back (all of them when none was, or after a restart).
    void showGroup(ImGuiID node, bool show);

    // The banner the top bar shows after the volume (Settings::bannerPath): a texture of
    // width x height pixels; ImTextureID_Invalid for none. Edge to edge, it fills the
    // bar's height and reaches its right edge, without the margins.
    void setBanner(ImTextureID texture, int width, int height, bool edgeToEdge = false)
    {
        banner_ = texture;
        bannerWidth_ = width;
        bannerHeight_ = height;
        bannerEdgeToEdge_ = edgeToEdge;
    }

    // The themes View > Theme lists, and the one in use.
    void setThemes(std::vector<ThemeEntry> themes, std::string current)
    {
        themes_ = std::move(themes);
        currentTheme_ = std::move(current);
    }
    // While the theme editor has unsaved changes, View > Theme doesn't switch.
    void setThemesLocked(bool locked) { themesLocked_ = locked; }
    // Asks whether the theme just switched to may replace flipSID's banner with its own
    // (Commands::useThemeBanner).
    void askThemeBanner(std::string themeName) { themeBannerQuestion_ = std::move(themeName); }
    // "Move these to the Trash?" (Commands::askTrash), answered with Commands::trashFiles.
    void askTrash(std::vector<TrashFile> files) { trashQuestion_ = std::move(files); }
    // "Open SID files with flipSID?", asked once (#163), answered with Commands::openSidFiles.
    void askSidFiles() { sidFilesQuestion_ = true; }

    // Tune Info's Follow playback toggle, for the settings file.
    bool tuneInfoFollowsPlayback() const { return tuneInfo_.followPlayback(); }
    void setTuneInfoFollowsPlayback(bool follow) { tuneInfo_.setFollowPlayback(follow); }

    // The Search panel, for what the user would otherwise type or click (debug actions).
    SearchPanel& searchPanel() { return search_; }
    TuneInfoPanel& tuneInfoPanel() { return tuneInfo_; }

private:
    void drawMenuBar(const LibraryView& library, const HvscView& hvsc, Commands& commands);
    // The Show menus' and Tune Info's requests: the Browser at a tune, or Search with a
    // filter or words.
    void applyShow(const ShowRequests& show);
    void closeFrontPlaylist();
    void handleShortcuts(const PlayerSnapshot& player, const LibraryView& library,
                         Commands& commands);
    void drawStatusBar(const PlayerSnapshot& player, const OutputView& output,
                       std::string_view notice, const ProfilesView& profiles,
                       const HvscView& hvsc, Commands& commands);
    // The top bar, at `pos`, `size` big; its height is topBarHeight().
    float topBarHeight() const;
    void drawTopBar(const PlayerSnapshot& player, const LibraryView& library, const ImVec2& pos,
                    const ImVec2& size, Commands& commands);
    // The top bar's display of what plays, in [min, max].
    void drawDisplay(const PlayerSnapshot& player, const LibraryView& library,
                     const ImVec2& min, const ImVec2& max, Commands& commands);

    void drawEngine(const PlayerSnapshot& player, const ProfilesView& profiles,
                    Commands& commands);
    void drawProfileDefaults(const ProfileSet& profiles, const ProfilesView& view,
                             Commands& commands);
    // The Engine panel's popups: Save as new's name, Delete's and Restore's questions.
    void drawProfilePopups(const ProfileSet& set, const Profile& profile, Commands& commands);
    // A combo of every profile, 6581s first (profilePickerRows()), with a filter and the full
    // set of list keys. Returns the id picked. `preview` replaces the current profile's
    // name in the closed combo when not empty.
    std::optional<std::string> profilePicker(const char* id, const ProfileSet& set,
                                             std::string_view currentId,
                                             std::string_view playingId,
                                             std::string_view preview = {});
    void drawOutput(const PlayerSnapshot& player, const OutputView& output, Commands& commands);
    // Dual SID's two table rows, the same in the Output and Engine panels: Left chip, the
    // profile heard (leftName; empty: nothing plays yet), and Right chip, a profile picker
    // with Automatic. `chosen` empty, or a profile that's gone: Automatic (autoName's).
    void dualSidRows(const char* id, const ProfileSet& set, std::string_view chosen,
                     std::string_view leftId, std::string_view leftName,
                     std::string_view autoName, Commands& commands);
    void seekBy(const PlayerSnapshot& player, std::int64_t deltaMs, Commands& commands);
    // Tab and Shift+Tab: the next or previous of the Browser's filter and list and the
    // Playlist's filter and list, skipping what isn't shown.
    void cycleFocus(int step);
    void drawThemeMenu(Commands& commands);
    void drawThemeBannerQuestion(Commands& commands);
    void drawTrashQuestion(Commands& commands);
    void drawSidFilesQuestion(Commands& commands);

    bool showEngine_ = true;
    bool showOutput_ = true;
    bool showBrowser_ = true;
    bool showTuneInfo_ = true;
    bool showSearch_ = true;
    bool showPlaylists_ = true; // #471
    bool playingFromPlaylist_ = false; // this frame's: the tune plays from a playlist entry
    // The panel Cmd/Ctrl+B goes back to from the Browser (#411): the last of the two that
    // had the keys.
    bool backToPlaylist_ = false;
    // Opened from the View menu or the Engine panel's Advanced section; not part of the
    // default layout, so it floats until docked.
    bool showFilterCurves_ = false;
    bool showSidChips_ = false;
    // The SID chips window's editor: the SID being edited (an empty id: a new one).
    struct SidChipEdit {
        std::string id;
        std::array<char, 64> name{};
        std::array<char, 256> notes{};
        int chip = 1; // UsbSidChip: 1 6581, 2 8580
        bool open = false;
    };
    SidChipEdit sidChipEdit_;
    std::string sidChipRemove_; // the id whose Remove asks first
    bool sidChipDefaultsOpen_ = false;
    bool resetLayout_ = false;
    bool openViewMenu_ = false;
    std::string openViewGroup_;
    // Which tabs of a group were shown when it was hidden, to bring back the same ones.
    std::map<ImGuiID, std::vector<std::string>> hiddenGroups_;
    // The CentralNode flag moved to a node that has windows when the central one empties
    // (#471), so no empty hole stays; a frame is asked for after a move.
    bool fillCentralNode(ImGuiID dockspace);
    // Whether this frame draws the window (a panel's show flag; the Debug window's entry).
    bool willDraw(const char* window) const;
    // The dockspace's size last frame, to keep the panels' proportions when it changes.
    float dockWidth_ = 0.0f;
    float dockHeight_ = 0.0f;

    // A seek sent but not heard yet, so repeated -10 s/+10 s presses add up, and the seek
    // bar shows where it's going.
    std::optional<std::uint64_t> pendingSeekMs_;
    std::array<char, 32> goToText_{};
    ImTextureID banner_ = ImTextureID_Invalid;
    int bannerWidth_ = 0;
    int bannerHeight_ = 0;
    bool bannerEdgeToEdge_ = false;
    std::vector<ThemeEntry> themes_;
    std::string currentTheme_;
    bool themesLocked_ = false;
    std::optional<std::string> themeBannerQuestion_;
    std::vector<TrashFile> trashQuestion_; // askTrash, while it's asked
    bool sidFilesQuestion_ = false;        // askSidFiles, while it's asked
    bool themeBannerRemember_ = false;
    // The display's title line while it scrolls, and when it started (ImGui's time).
    std::string scrollingTitle_;
    // A short in-between state (a load, a playlist going on to its next entry, a quick
    // seek) keeps the last text on the display and the status bar for up to 0.4 s, so
    // "of 3:00" and "Playing" don't flicker at every song change (user, 2026-10-28).
    struct SteadyText {
        std::string shown;
        double transientSince = -1.0; // ImGui time; -1: not in one
    };
    SteadyText steadyUnder_;
    SteadyText steadyState_;
    std::string steadyText(SteadyText& steady, std::string now, const PlayerSnapshot& player, Commands& commands);
    bool subtuneListRequested_ = false; // openSubtuneList()
    bool noticeWarning_ = false;        // setNoticeWarning()
    std::string bannerWarning_;         // setBannerWarning()
    std::string bannerWarningTooltip_;
    std::string dropoutWarning_;        // setDropoutWarning()
    std::string dropoutWarningTooltip_;
    std::string subtuneNote_;           // setSubtuneNote()
    bool tuneExportAvailable_ = false;  // setTuneExport()
    bool tuneExportRunning_ = false;
    std::uint32_t subtuneNoteFor_ = 0;
    double scrollStart_ = 0.0;
    bool goToInvalid_ = false;

    // The profile the Engine panel edits: the playing one, until another is picked; and
    // the playing one it last followed.
    std::string editedProfile_;
    std::string followedProfile_;
    // The edited profile while a slider is being dragged: sliders apply when released,
    // since every change makes the player bring up a new engine to the current position.
    std::optional<Profile> dragged_;
    std::array<char, 128> profileName_{};
    std::string profileNameOf_; // whose name profileName_ holds
    bool profileNameActive_ = false; // being typed in
    int lankilaEditingFrame_ = -10; // the last frame a Lankila value field was active
    // Each profile picker's filter text and keyboard cursor, by its ImGui id.
    struct PickerState {
        std::array<char, 64> filter{};
        std::size_t cursor = SIZE_MAX; // a row of profilePickerRows(); none yet
        bool scrollToCursor = false;
        int engine = -1; // the engine buttons: an index into allEngines, or -1 for All
    };
    std::map<std::string, PickerState> pickers_;
    bool askSaveAs_ = false;
    bool askDelete_ = false;
    bool openAdvanced_ = false;
    bool openPicker_ = false;
    bool askRestore_ = false;
    std::array<char, 128> saveAsName_{};
    bool saveAsTakeDefaults_ = false;
    // The profiles the open Save as new… and Delete popups are for.
    std::string saveAsSourceId_;
    std::string deleteProfileId_;

    bool deviceListOpen_ = false;
    // The Output panel's device list: Ultimates, then USB SID devices. One row is
    // selected (by id, which both kinds share); the list's keys move it.
    void drawOutputDevices(const OutputView& output, Commands& commands);
    void drawUltimateRow(const OutputView& output, std::size_t index, Commands& commands);
    void drawUsbSidRow(const OutputView& output, std::size_t index, Commands& commands);
    bool drawRemovePopup(const char* name);
    void drawUsbSidEditor(const OutputView& output, Commands& commands);
    // The SID chips window (#315): every named SID, where it is fitted, and its songs.
    void drawSidChips(const OutputView& output, Commands& commands);
    void drawSidChipDefaults(const OutputView& output, Commands& commands);
    void drawUsbSidDebug(const OutputView& output);
    std::string deviceSelected_;
    bool deviceScroll_ = false;        // bring the selected row into view
    std::size_t devicePageRows_ = 1;   // rows a page key moves by, from the last draw
    bool deviceEditAsked_ = false;     // Enter on the selected row
    bool deviceRemoveAsked_ = false;   // Delete on it
    std::optional<std::uint8_t> devicePlayOnAsked_; // 0-4: the selected HardSID row's "Play on" key
    // A row was added: it is selected once the list has it (the app gives it its id).
    struct DeviceAdded {
        bool usbSid = false;
        bool mixer = false;
        std::size_t count = 0; // rows of that kind before
    };
    std::optional<DeviceAdded> deviceAdded_;
    std::optional<UsbSidDeviceSettings> usbSidEdit_;
    bool usbSidEditIsNew_ = false;
    bool usbSidEditOpen_ = false; // open the popup on the next frame
    // The entry the Debug window shows (#342), by id; empty: no window. One window, which
    // follows the row whose Debug was clicked: one unit plays at a time. Not kept across
    // restarts, and not one of the layout's panels: a tab after Output the first time,
    // and where the user put it after that.
    std::string usbSidDebug_;
    bool usbSidDebugFocus_ = false; // bring it to the front (or select its tab) once
    // The entry whose window was hidden from the View menu (its tab, or its whole
    // group), to bring it back from there.
    std::string usbSidDebugHidden_;
    std::array<char, 128> usbSidName_{};
    std::array<std::array<char, 64>, usbSidSockets> usbSidSocketNames_{}; // each SID's own
    // The Ultimate device editor: the device being added or edited.
    void drawUltimateEditor(const OutputView& output, Commands& commands);
    void drawMixerRow(const OutputView& output, std::size_t index, Commands& commands);
    void drawMixerEditor(const OutputView& output, Commands& commands);
    std::optional<MixerSettings> mixerEdit_;
    bool mixerEditIsNew_ = false;
    bool mixerEditOpen_ = false;
    std::array<char, 128> mixerName_{};
    std::array<char, 256> mixerHost_{};
    bool mixerLevelFixed_ = false; // the editor's "Back to": a fixed level, not the mixer's own
    void drawUltimateQuestion(const OutputView& output, Commands& commands);
    bool ultimateRemember_ = false; // the question's "Remember this choice"
    std::optional<UltimateDeviceSettings> ultimateEdit_;
    bool ultimateEditIsNew_ = false;
    bool ultimateEditOpen_ = false; // open the popup on the next frame
    std::array<char, 128> ultimateName_{};
    std::array<char, 256> ultimateHost_{};
    std::array<char, 128> ultimatePassword_{};
    // A device is an active output (OutputView::ultimateActive), from the last draw: pause
    // and seek are off.
    bool externalPlayback_ = false;
    bool focusOutput_ = false;
    // The status bar's items for the outputs, and the HardSID's "Play on" menu.
    void drawStatusOutputs(const PlayerSnapshot& player, const OutputView& output,
                           const ProfilesView& profiles, Commands& commands);
    std::string playOnMenuAsked_; // open the menu of this entry on the next frame
    // The error the user dismissed from the status bar (PlayerSnapshot::errorCount).
    std::uint32_t dismissedError_ = 0;
    // Kept alive so a new tune can't be mistaken for the old one at the same address.
    std::shared_ptr<const TuneInfo> lastTune_;

    SelectionModel selection_;
    BrowserPanel browser_;
    TuneInfoPanel tuneInfo_;
    SearchPanel search_;
    PlaylistPanel playlist_;
    FilterCurvesPanel filterCurves_;
};

// Liking or unliking the subtune that's heard; nullopt when nothing is (or there are no
// Liked Songs).
std::optional<LikeRequest> toggledLike(const PlayerSnapshot& player, const LikedSongs* liked);

// The panel names, which also key their docking state in the ini file.
inline constexpr const char* enginePanelName = "Engine";
inline constexpr const char* outputPanelName = "Output";
// The HardSID Debug window's id, after its title ("<name> (debug)"): the same for every
// entry and name, so it keeps its place in the ini file. Not "###usbSidDebug": the first
// build of #342 (2026-10-12, never released) saved the window's floating place under that
// id, and a saved place keeps the window from its default tab after Output.
inline constexpr const char* usbSidDebugWindowId = "###usbSidDebugTab";
inline constexpr const char* sidChipsWindowName = "SID Chips"; // #315
// The top bar's window, which isn't a panel: it's always there.
inline constexpr const char* topBarName = "##TopBar";

} // namespace flipsid::ui
