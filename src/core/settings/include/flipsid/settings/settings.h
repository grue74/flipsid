// SPDX-License-Identifier: GPL-2.0-or-later
//
// flipSID's settings (DESIGN §4.5): a typed struct, and the settings.json file in the
// settings directory that holds it. The app passes the directory in (it comes from
// SDL_GetPrefPath); nothing here knows about SDL or the UI.
//
// The file is versioned ("schema": 1) and read forgivingly, so that files from other
// versions of flipSID keep working in both directions:
//  - a missing member keeps its default, and one of the wrong type or out of range too
//    (the load's notes say which);
//  - members this version doesn't know are kept and written back unchanged, and so are
//    values it can't use (a newer version's name for something, a range it doesn't allow) until
//    the setting is changed here, so running an older version doesn't lose what a newer
//    one saved;
//  - a save writes only what this process changed: the rest stays as the file has it
//    then, so two flipSIDs running at once, or a hand edit while one runs, don't undo each
//    other's changes (the last save wins for a setting both changed);
//  - a file that isn't JSON at all is copied to settings.json.bad, and the defaults are
//    used (and written at the next save).
// The schema number goes up only when a member changes its meaning, which a new name
// does just as well, so it should rarely have to.
//
// Thread-safety: none. The app loads and saves on the UI thread, debounced (never from the
// audio or render thread); a save writes a few KB.

#pragma once

#include <flipsid/engines/engine_settings.h>
#include <flipsid/settings/json_file.h>
#include <flipsid/settings/play_modes.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

// The main window's size and place, in SDL's window coordinates (points on macOS, pixels
// on Windows and X11), when it isn't maximized.
struct WindowPlacement {
    int width = 0; // 0: not saved yet (the app's default size)
    int height = 0;
    bool hasPosition = false;
    int x = 0;
    int y = 0;
    bool maximized = false;

    bool operator==(const WindowPlacement&) const = default;
};

// What flipSID does to the tune on an Ultimate device's C64 when it quits, or lets go of
// the device (turned off, another address, removed) (DESIGN §7.1). Reset stops it.
enum class UltimateQuit : std::uint8_t { Reset, KeepPlaying, Ask };

// Whether a theme's banner replaces flipSID's own (DESIGN §5.8). The user's own banner
// always wins.
enum class ThemeBanner : std::uint8_t { Ask, Always, Never };

// An Ultimate device the user added (DESIGN §7.1).
struct UltimateDeviceSettings {
    std::string id;       // stable, assigned when added (e.g. 8 hex chars); files merge by it
    std::string name;
    std::string host;     // IP or DNS name, optional ":port"
    std::string password; // plain text (user decision 2026-10-08); never logged
    bool active = false;  // an output: the tune is sent to it
    std::uint32_t startDelayMs = 0;
    UltimateQuit onQuit = UltimateQuit::Ask;
    UltimateQuit onDisconnect = UltimateQuit::Ask;
    // From the last connect, refreshed on every connect: the box behind a host can change.
    std::string product;
    std::string firmware;

    bool operator==(const UltimateDeviceSettings&) const = default;
};

// A USB SID device the user added (DESIGN §7.3): hardware that flipSID feeds with the
// tune's register writes. Only the HardSID 4U for now.
enum class UsbSidKind : std::uint8_t { HardSid4U };
// What the user says a socket holds; nothing can detect it.
enum class UsbSidChip : std::uint8_t { None, Mos6581, Mos8580 };
// Corrected: the frequency registers are scaled for the unit's 1 MHz clock. Raw: the
// tune's own values, 26 cents sharp for a PAL tune.
enum class UsbSidPitch : std::uint8_t { Corrected, Raw };

inline constexpr std::size_t usbSidSockets = 4;

// The SID installed in a socket, as the user knows it (user decision, 2026-10-11): a name
// such as "R4AR 3789", and an id that stays the chip's own through renames and a move to
// another socket of the entry, so that a tune's "always play this on that SID" can point
// at it (DESIGN §7.3). Names needn't be unique; ids are, across every entry.
struct UsbSidInstalled {
    // Given once, when the socket first gets a chip; empty before that.
    std::string id;
    std::string name;  // empty: shown as "Socket 2 (6581)"
    bool operator==(const UsbSidInstalled&) const = default;
};

struct UsbSidDeviceSettings {
    std::string id;       // stable, like an Ultimate's, and unique across both lists
    UsbSidKind kind = UsbSidKind::HardSid4U;
    std::string name;
    bool active = false;  // an output: the unit is claimed and plays the tune
    // The USB port location ("0-1.2", as hardsid_probe list prints it); empty takes the
    // first unit found.
    std::string port;
    // All None in a new entry, which can't play until they are set.
    std::array<UsbSidChip, usbSidSockets> sockets{};
    // "Play on" (#333): 0 for the automatic plan, 1-4 for the socket a tune's first SID
    // plays on whatever its model. The status bar's menu sets it mid-tune.
    std::uint8_t playOn = 0;
    UsbSidPitch pitch = UsbSidPitch::Corrected;
    // The unit's clock against 1 MHz, in parts per million, as the probe measures it.
    std::int32_t clockPpm = 0;
    // Who sits in each socket, beside `sockets`' chip model. A chip that moves to another
    // socket takes its element along.
    std::array<UsbSidInstalled, usbSidSockets> sids{};

    bool operator==(const UsbSidDeviceSettings&) const = default;
};

// Settings::skipShorterSeconds' default: over most effects and jingles, under most tunes.
inline constexpr std::uint32_t defaultSkipShorterSeconds = 15;

struct Settings {
    static constexpr int schemaVersion = 1;

    // Where things are (DESIGN §1 goal 6, §4.6). UTF-8; empty = not set.
    std::string hvscPath;        // the HVSC root, the folder with DOCUMENTS/ in it
    // Song lengths and STIL without the whole collection. When set, they're used instead of
    // the HVSC folder's own DOCUMENTS/Songlengths.md5 and STIL.txt.
    std::string songlengthsPath; // a Songlengths.md5
    std::string stilPath;        // a STIL.txt
    std::string romDirectory;    // C64 KERNAL, BASIC and character ROMs (VICE's layout)

    // Output (the Output panel).
    std::string outputDevice; // AudioDeviceInfo::id; empty = the system default
    float volume = 1.0f;      // linear gain, 0..1 (the UI has no boost)
    bool muted = false;
    // Multi-SID tunes with SID 1 leaning left and the last SID right (SID 2 of three in the
    // middle), or all in the middle (DESIGN §4.2: a profile's before #241).
    bool stereo = true;
    // Off: flipSID's own audio stays off the speakers while the emulation keeps running,
    // for when Ultimate devices play the tune.
    bool localOutput = true;

    // Song ends (DESIGN §4.3).
    std::uint32_t defaultSongLengthMs = 3 * 60 * 1000; // for tunes without a known length
    std::uint32_t silenceSeconds = 3;                  // this much silence ends such a tune; 0: off
    std::uint32_t fadeOutMs = 0;                       // a fade-out over a tune's last ms; 0: none
    bool playForever = false;                          // neither of them ends a tune
    // Subtunes known to be shorter than this are sound effects and jingles: passed over
    // when a tune plays through its subtunes, and left out of the default "add" (DESIGN
    // §4.3, "Short subtunes"). 0: off.
    std::uint32_t skipShorterSeconds = defaultSkipShorterSeconds;
    PlayModes playModes;                               // the playlist's (DESIGN §5.2)
    // PAL or NTSC forced on every tune; Auto follows the header, with profiles.json's
    // preferred clock when it doesn't say (DESIGN §4.2: a profile's before #241).
    ClockMode clock = ClockMode::Auto;
    // Files dropped on the window go to the end of the playlist; this plays the first.
    bool playDropped = true;

    // UI.
    std::string lastDirectory; // where the open dialog starts, UTF-8
    // Frames a second while a tune plays: the seek bar, the time and a long title scrolling
    // on the display (DESIGN §5.1). Input draws more, as it always does.
    std::uint32_t playingFps = 15;
    bool tuneInfoFollowsPlayback = false; // Tune Info shows each tune that starts playing
    // The playlists open in tabs, by id, comma-separated in tab order ("" is none open),
    // and the one in front. Unset before a version with tabs: the first playlist opens.
    std::optional<std::string> openPlaylists;
    std::string activePlaylist;
    bool showBanner = true;  // the top bar's banner
    std::string bannerPath;  // the user's PNG or BMP for it, UTF-8; empty: flipSID's own
    // The user's banner fills the bar's whole height and reaches its right edge, without
    // the bar's margins. flipSID's own keeps them.
    bool bannerEdgeToEdge = false;
    // The theme (DESIGN §5.8): its folder's name in themes/; empty for the built-in one.
    std::string theme;
    ThemeBanner themeBanner = ThemeBanner::Ask;
    // The theme whose banner the user said yes to without "remember": used while that
    // theme is the one, asked again for another.
    std::string themeBannerAccepted;
    // Which panels are open, by panel name. A panel that isn't listed is open.
    std::map<std::string, bool> panels;
    WindowPlacement window;

    // Ultimate devices, in the order the user added them.
    std::vector<UltimateDeviceSettings> ultimateDevices;
    // For every device: how long flipSID tries to reach one before it gives up on that
    // request, and how long a request may then go without progress.
    std::uint32_t ultimateConnectTimeoutMs = 3000;
    std::uint32_t ultimateRequestTimeoutMs = 15000;
    // USB SID devices, in the order the user added them. Empty: no USB code runs at all.
    std::vector<UsbSidDeviceSettings> usbSidDevices;

    bool operator==(const Settings&) const = default;
};

inline constexpr std::uint32_t minSongLengthMs = 1000;
inline constexpr std::uint32_t maxSongLengthMs = 24 * 60 * 60 * 1000;
inline constexpr std::uint32_t maxSilenceSeconds = 600;
inline constexpr std::uint32_t maxSkipShorterSeconds = 600;
inline constexpr std::uint32_t maxFadeOutMs = 30 * 1000;
inline constexpr std::uint32_t minPlayingFps = 1;
inline constexpr std::uint32_t maxPlayingFps = 60;
inline constexpr std::uint32_t maxUltimateStartDelayMs = 5000;
inline constexpr std::uint32_t minUltimateConnectTimeoutMs = 500;
inline constexpr std::uint32_t maxUltimateConnectTimeoutMs = 30 * 1000;
inline constexpr std::uint32_t minUltimateRequestTimeoutMs = 1000;
inline constexpr std::uint32_t maxUltimateRequestTimeoutMs = 60 * 1000;
inline constexpr std::int32_t maxUsbSidClockPpm = 2000;

// What parseSettings() and SettingsStore::load() found.
struct SettingsRead {
    Settings settings;
    int schema = 0; // the file's; 0 when there's none
    // Every member that couldn't be used ("output.volume: expected a number ..."), and other
    // things worth logging (a newer schema). Empty for a clean file.
    std::vector<std::string> notes;
    // Whether the file has playback.clock and output.stereo: a converted schema-1
    // profiles.json brings them only when it hasn't (ProfilesRead).
    bool hasClock = false;
    bool hasStereo = false;
};

// Reads a settings document. Returns false, with the defaults, when the text isn't a JSON
// object at all (read.notes then says why). Anything less is only noted.
bool parseSettings(std::string_view json, SettingsRead& read);

// The settings as a JSON document. With `preserve` (the document as the file has it),
// members this version doesn't know are carried over from it, as is its schema number when
// that's newer than ours. With `base` too (the settings as last read from or written to
// the file), every setting that is the same in `settings` as in `base` (not changed since)
// keeps the document's value. Empty only if yyjson runs out of memory.
std::string serializeSettings(const Settings& settings, std::string_view preserve = {},
                              const Settings* base = nullptr);

// The settings file: loads it once, then saves the settings when they change.
class SettingsStore {
public:
    using Status = json::FileStatus;

    explicit SettingsStore(std::filesystem::path file);

    const std::filesystem::path& path() const { return path_; }

    // Reads the file. Never fails: without a usable file, the settings are the defaults.
    SettingsRead load(Status* status = nullptr);

    // Writes the settings atomically (fileio::writeFileAtomically()): what changed since
    // the last load or save goes in, and the rest stays as the file has it now (read
    // again first), members this version doesn't know included. Refused after an
    // Unreadable load, so a file that was there doesn't get replaced with the defaults. On
    // failure returns false with the reason in error. With an Ultimate password in what's
    // written, the file is made readable by its owner only (POSIX; a failure there is only
    // logged).
    bool save(const Settings& settings, std::string& error);

    // Where a corrupt file's copy goes: "<name>.bad" next to it.
    std::filesystem::path badCopyPath() const;

private:
    std::filesystem::path path_;
    std::string preserved_; // the document as last read or written
    Settings base_;         // the settings as last read or written
    bool saveRefused_ = false;
};

} // namespace flipsid
