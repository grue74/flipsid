// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// flipSID's settings (DESIGN §4.5): a typed struct, and the settings.json file in the
// settings directory that holds it. The app passes the directory in (it comes from
// SDL_GetPrefPath); nothing here knows about SDL or the UI.
//
// The file is versioned ("schema": 1, and "app": the flipSID that last wrote it, "0.4.0"
// on; a file without "app" is 0.3.0's or older, which never wrote one) and read
// forgivingly, so that files from other versions of flipSID keep working in both directions:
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

// How text is rasterized (DESIGN §5.5). Sharp: FreeType's light hinting, which snaps
// glyphs to the pixel grid vertically only, so spacing stays as designed; the default,
// and what makes 15 px text readable on a 1× display. Smooth: no hinting, the shapes as
// drawn, softer at 1× and much the same at 2×.
enum class TextRendering : std::uint8_t { Sharp, Smooth };

// Whether a theme's banner replaces flipSID's own (DESIGN §5.8). The user's own banner
// always wins.
enum class ThemeBanner : std::uint8_t { Ask, Always, Never };

// An Ultimate device the user added (DESIGN §7.1).
struct UltimateDeviceSettings {
    std::string id;       // stable, assigned when added (e.g. 8 hex chars); files merge by it
    std::string name{};
    std::string host{};     // IP or DNS name, optional ":port"
    std::string password{}; // plain text (user decision 2026-10-08); never logged
    bool active = false;  // an output: the tune is sent to it
    std::uint32_t startDelayMs = 0;
    UltimateQuit onQuit = UltimateQuit::Ask;
    UltimateQuit onDisconnect = UltimateQuit::Ask;
    // From the last connect, refreshed on every connect: the box behind a host can change.
    std::string product{};
    std::string firmware{};

    bool operator==(const UltimateDeviceSettings&) const = default;
};

// A digital mixer whose input channel fader fades with the player's fades (#432, DESIGN
// §7.4), so real SID chips fade too.
struct MixerSettings {
    std::string id;           // stable, assigned when added; files merge by it
    std::string name{};
    std::string kind = "xair"; // "xair" (mixer::kindName()): the one kind so far
    bool active = true;
    std::string host{};       // IP or DNS name
    std::uint16_t port = 0;   // 0: the kind's default
    std::uint32_t channel = 1; // input channel, 1-based as on the mixer
    // The level the fader goes back to at the next song; nullopt: the one it had before
    // the fade, read from the mixer.
    std::optional<float> levelDb{};
    // The user moves the fader (the row's, or the mixer's own): flipSID doesn't fade it.
    bool manual = false;

    bool operator==(const MixerSettings&) const = default;
};

// A USB SID device the user added (DESIGN §7.3): hardware that flipSID feeds with the
// tune's register writes. The HardSID USB family; the UPlay and the Uno since #304.
enum class UsbSidKind : std::uint8_t { HardSid4U, HardSidUPlay, HardSidUno };
inline constexpr std::size_t usbSidKinds = 3;
// What the user says a socket holds; nothing can detect it.
enum class UsbSidChip : std::uint8_t { None, Mos6581, Mos8580 };
// Corrected: the frequency registers are scaled for the unit's 1 MHz clock. Raw: the
// tune's own values, 26 cents sharp for a PAL tune.
enum class UsbSidPitch : std::uint8_t { Corrected, Raw };

inline constexpr std::size_t usbSidSockets = 4;

// The sockets a kind has: 4, 2 (a UPlay: one sounds at a time) or 1. An entry's arrays
// keep all four, the ones past these "none".
constexpr std::size_t usbSidSocketCount(UsbSidKind kind) noexcept
{
    return kind == UsbSidKind::HardSid4U ? 4 : kind == UsbSidKind::HardSidUPlay ? 2 : 1;
}
// The sockets that sound at the same time: a UPlay's relay connects one of its two, so
// it and the Uno play only 1SID tunes.
constexpr std::size_t usbSidLiveSockets(UsbSidKind kind) noexcept
{
    return kind == UsbSidKind::HardSid4U ? 4 : 1;
}
// The kind's name in the file ("hardsid4u"), which the HardSID provider also goes by, and
// what the UI calls it ("HardSID 4U").
std::string_view usbSidKindKey(UsbSidKind kind) noexcept;
std::string_view usbSidKindLabel(UsbSidKind kind) noexcept;

// The SID installed in a socket, as the user knows it (user decision, 2026-10-11): a name
// such as "R4AR 3789", and an id that stays the chip's own through renames and a move to
// another socket of the entry, so that a tune's "always play this on that SID" can point
// at it (DESIGN §7.3). Names needn't be unique; ids are, across every entry.
struct UsbSidInstalled {
    // Given once, when the socket first gets a chip; empty before that.
    std::string id;
    std::string name{}; // empty: shown as "Socket 2 (6581)"
    // What the user notes of it (#315): "warm filter", "a bit noisy". Shown in the menus'
    // tooltips.
    std::string notes{};
    bool operator==(const UsbSidInstalled&) const = default;
};

// A named SID that isn't fitted in any socket (#315, DESIGN §7.3 "Named SIDs, per-tune
// choices and several units"): taken out, or not put in yet. With the fitted ones it makes
// the SID collection; choices of it are kept, and fall back while it is out.
struct UsbSidSpare {
    UsbSidInstalled sid;
    UsbSidChip chip = UsbSidChip::Mos6581;
    bool operator==(const UsbSidSpare&) const = default;
};

// The kinds of tune an entry has a default for (#334, DESIGN §7.3 "Play on in the row and
// the defaults as built"): every SID of the tune is that model, and there are that many.
enum class UsbSidDefaultCase : std::uint8_t {
    Sid6581, Dual6581, Triple6581, Sid8580, Dual8580, Triple8580
};
inline constexpr std::size_t usbSidDefaultCases = 6;
inline constexpr std::size_t usbSidDefaultSids = 3;
// How many SIDs a tune of that kind has, and their model.
constexpr std::size_t usbSidDefaultCount(UsbSidDefaultCase which) noexcept
{
    return static_cast<std::size_t>(which) % 3 + 1;
}
constexpr UsbSidChip usbSidDefaultChip(UsbSidDefaultCase which) noexcept
{
    return static_cast<std::size_t>(which) < 3 ? UsbSidChip::Mos6581 : UsbSidChip::Mos8580;
}
// The SIDs a kind of tune plays on, in the tune's SID order, each by its installed SID's
// id; empty: no choice. Only the first usbSidDefaultCount() are used. Until a SID has an
// id (a socket fitted in the editor and not saved yet, or a file written by hand), "#2"
// stands for the SID in socket 2; the app puts the id there at the next change.
using UsbSidDefault = std::array<std::string, usbSidDefaultSids>;

struct UsbSidDeviceSettings {
    std::string id;       // stable, like an Ultimate's, and unique across both lists
    UsbSidKind kind = UsbSidKind::HardSid4U;
    std::string name{};
    bool active = false;  // an output: the unit is claimed and plays the tune
    // The USB port location ("0-1.2", as hardsid_probe list prints it); empty takes the
    // first unit found.
    std::string port{};
    // All None in a new entry, which can't play until they are set.
    std::array<UsbSidChip, usbSidSockets> sockets{};
    // "Play on" (#333): 0 for the automatic plan, 1-4 for the socket a tune's first SID
    // plays on whatever its model. The status bar's menu and the row set it mid-tune. Not
    // saved since #315 (user decision 2026-10-26): it holds until changed or flipSID quits.
    std::uint8_t playOn = 0;
    UsbSidPitch pitch = UsbSidPitch::Corrected;
    // The unit's clock against 1 MHz, in parts per million, as the probe measures it.
    std::int32_t clockPpm = 0;
    // Who sits in each socket, beside `sockets`' chip model. A chip that moves to another
    // socket takes its element along.
    std::array<UsbSidInstalled, usbSidSockets> sids{};
    // The user's SIDs per kind of tune, by UsbSidDefaultCase: what plays while "Play on"
    // is automatic. A default counts only when checkUsbSidDefault() says it applies. Since
    // #315 they are the collection's (Settings::usbSidDefaults), copied into every entry
    // when the settings are read and whenever they change (syncUsbSidDefaults()); not
    // saved per entry.
    std::array<UsbSidDefault, usbSidDefaultCases> defaults{};

    bool operator==(const UsbSidDeviceSettings&) const = default;
};

// Copies the collection's defaults into every entry (UsbSidDeviceSettings::defaults).
void syncUsbSidDefaults(std::vector<UsbSidDeviceSettings>& devices,
                        const std::array<UsbSidDefault, usbSidDefaultCases>& defaults);
// Clears the defaults' choices of SIDs that are in no entry's socket and aren't spares
// (#420): removed from the collection, so they can't come back, and the SID Chips window
// would say "Not fitted" for good. A spare's stays: it gets its place back when fitted.
// "#n" (a socket of a file from before #315) is left to finishUsbSidDevices(). Returns
// how many it cleared.
std::size_t pruneUsbSidDefaults(std::array<UsbSidDefault, usbSidDefaultCases>& defaults,
                                const std::vector<UsbSidDeviceSettings>& devices,
                                const std::vector<UsbSidSpare>& spares);

// The member's name in the file ("2sid6581"), and what the UI calls the kind ("2SID 6581
// tunes").
std::string_view usbSidDefaultKey(UsbSidDefaultCase which) noexcept;
std::string_view usbSidDefaultLabel(UsbSidDefaultCase which) noexcept;

// The socket (0-3) of the SID a default names, by its id or as "#<socket>": only one that
// has a chip. None for no choice and for a SID that isn't fitted (removed, or its socket
// set to "not used").
std::optional<std::size_t> usbSidDefaultSocket(const UsbSidDeviceSettings& device,
                                               std::string_view sid);

// What an entry's default for one kind of tune comes to.
struct UsbSidDefaultCheck {
    bool set = false;        // a SID is chosen for at least one of the tune's SIDs
    bool applies = false;    // the plan uses it: every SID has its own fitted socket
    bool incomplete = false; // a SID of the tune has no choice
    bool notFitted = false;  // a chosen SID isn't fitted any more
    bool repeated = false;   // one SID chosen for two of the tune's SIDs
    bool otherModel = false; // a chosen SID is the other chip model: allowed, and said
    // Each of the tune's SIDs' socket (0-3), where its choice is fitted.
    std::array<std::optional<std::size_t>, usbSidDefaultSids> sockets{};
    // What the editor says of it, as a sentence; empty when there is nothing to say.
    // `problem`: the default isn't used (the row says it too).
    std::string note;
    bool problem = false;
    bool operator==(const UsbSidDefaultCheck&) const = default;
};
UsbSidDefaultCheck checkUsbSidDefault(const UsbSidDeviceSettings& device, UsbSidDefaultCase which);

// Settings::skipShorterSeconds' default: over most effects and jingles, under most tunes.
inline constexpr std::uint32_t defaultSkipShorterSeconds = 15;
inline constexpr std::uint32_t defaultFadeOutMs = 3000;
inline constexpr std::uint32_t defaultChangeFadeMs = 500;

// HVSC download and update (DESIGN §8.1, #181).
struct HvscSettings {
    // Where releases come from, an http:// address of the folder the archives are in.
    // Empty = the updater's own (hvsc::defaultHvscSource). No widget: the file only.
    std::string source{};
    // Ask the source about weekly, at startup, whether there is a newer release. Off until
    // the user says so: the first-start dialog's tick writes it.
    bool checkReleases = false;
    std::int64_t lastCheck = 0; // when the source last answered, Unix seconds; 0 = never
    int latestSeen = 0;         // the release it had then; 0 = none
    bool asked = false;         // the first-start dialog was answered or skipped

    bool operator==(const HvscSettings&) const = default;
};

struct Settings {
    static constexpr int schemaVersion = 1;

    // Where things are (DESIGN §1 goal 6, §4.6). UTF-8; empty = not set.
    std::string hvscPath;        // the HVSC root, the folder with DOCUMENTS/ in it
    // Song lengths and STIL without the whole collection. When set, they're used instead of
    // the HVSC folder's own DOCUMENTS/Songlengths.md5 and STIL.txt.
    std::string songlengthsPath; // a Songlengths.md5
    std::string stilPath;        // a STIL.txt
    std::string romDirectory;    // C64 KERNAL, BASIC and character ROMs (VICE's layout)
    HvscSettings hvsc;

    // Output (the Output panel).
    std::string outputDevice; // AudioDeviceInfo::id; empty = the system default
    float volume = 1.0f;      // linear gain, 0..1 (the UI has no boost)
    bool muted = false;
    // Multi-SID tunes with SID 1 leaning left and the last SID right (SID 2 of three in the
    // middle), or all in the middle (DESIGN §4.2: a profile's before #241).
    bool stereo = true;
    // Dual SID (DESIGN §2.4): 1-SID tunes play on two chips at once, as on a SIDFX that
    // mirrors $D400: the playing profile's chip left, dualSidProfile's right (empty: the
    // other model's default profile), this far apart (0: both in the middle, 1: hard left
    // and right).
    bool dualSid = false;
    std::string dualSidProfile;
    float dualSidSeparation = 1.0f;
    // Off: flipSID's own audio stays off the speakers while the emulation keeps running,
    // for when Ultimate devices play the tune.
    bool localOutput = true;
    // The fades (fadeOutMs at a song's end, changeFadeMs before a change the user asks
    // for) on flipSID's own audio: the Output panel's "Fade out" (user request 2026-10-28).
    bool fadeOut = true;

    // Song ends (DESIGN §4.3).
    std::uint32_t defaultSongLengthMs = 3 * 60 * 1000; // for tunes without a known length
    std::uint32_t silenceSeconds = 3;                  // this much silence ends such a tune; 0: off
    // A fade-out over a tune's last ms (at most a quarter of it), while fadeOut is on; 0:
    // none. 3 s: SID tunes are often short, so less than the 5-10 s of other players.
    std::uint32_t fadeOutMs = defaultFadeOutMs;
    // Before another tune, subtune or Stop asked for while one plays, so it isn't cut off;
    // 0: at once (a 5 ms ramp).
    std::uint32_t changeFadeMs = defaultChangeFadeMs;
    bool playForever = false;                          // neither of them ends a tune
    // Subtunes known to be shorter than this are sound effects and jingles: passed over
    // when a tune plays through its subtunes, and left out of the default "add" (DESIGN
    // §4.3, "Short subtunes"). 0: off.
    std::uint32_t skipShorterSeconds = defaultSkipShorterSeconds;
    PlayModes playModes;                               // the playlist's (DESIGN §5.2)
    // PAL or NTSC forced on every tune; Auto follows the header, with profiles.json's
    // preferred clock when it doesn't say (DESIGN §4.2: a profile's before #241).
    ClockMode clock = ClockMode::Auto;
    // Off: one flipSID per settings folder; a second launch hands its file to the running
    // one (#475). On: every launch is a player of its own, all sharing this folder's
    // settings, playlists and layout (the last save wins). --new-instance does it once.
    bool multipleInstances = false;
    // The flipSID (its base path) that last registered as an opener of .sid files (#163):
    // done at the first start, and again when flipSID runs from somewhere else (a new
    // install, a build in another folder). The default stays the user's: Settings >
    // System makes flipSID the default on request.
    std::string sidFilesRegisteredBy;
    // "Open SID files with flipSID?" was answered (#163, user rule 2026-12-09): asked once,
    // at a start after the first start's HVSC question; never again, whatever the answer.
    bool sidFilesAsked = false;
    // A playlist takes no song (tune and subtune) twice: adding one that's there does
    // nothing for it, and says so (#402).
    bool noDuplicates = true;

    // UI.
    std::string lastDirectory; // where the open dialog starts, UTF-8
    // Frames a second while a tune plays: the seek bar, the time and a long title scrolling
    // on the display (DESIGN §5.1). Input draws more, as it always does.
    std::uint32_t playingFps = 15;
    TextRendering textRendering = TextRendering::Sharp;
    bool tuneInfoFollowsPlayback = false; // Tune Info shows each tune that starts playing
    bool searchDuplicates = false; // Search shows every copy of a tune, not one per MD5 (#370)
    // The playlists open in tabs, by id (their file's name), in tab order (empty is none
    // open), and the one in front. Unset before a version with tabs: the first playlist
    // opens. A JSON array since ids can hold commas (#363); a comma-separated string before.
    std::optional<std::vector<std::string>> openPlaylists;
    std::string activePlaylist;
    // Where listening stopped in each playlist (#371): the entry that last started, by its
    // tune and subtune, its row only a hint. By playlist id (its file's name; "liked").
    // Kept here, not in the playlist's file, so a shared file doesn't carry its place.
    struct PlaylistPlace {
        std::string md5; // 32 hex digits
        std::uint32_t subtune = 0;
        std::uint32_t row = 0;
        bool operator==(const PlaylistPlace&) const = default;
    };
    std::map<std::string, PlaylistPlace> playlistPlaces;
    bool showBanner = true;  // the top bar's banner
    bool markCovers = true;  // the cover icon on the lists' rows of covers (#376)
    // The Browser opens the folder of what's selected in Search, or of each tune that
    // starts playing, without coming to the front (#407).
    bool browserFollowsSearch = true;
    bool browserFollowsPlayback = false;
    // The playing playlist scrolls to each entry that starts playing (#467).
    bool playlistFollowsPlayback = true;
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
    // Mixers, in the order the user added them (#432).
    std::vector<MixerSettings> mixers;
    // The named SIDs that aren't fitted (#315), in the order they were taken out.
    std::vector<UsbSidSpare> usbSidSpares;
    // The SIDs each kind of tune plays on by default (#334), for the whole collection since
    // #315: by SID id, whichever unit the SID is fitted in.
    std::array<UsbSidDefault, usbSidDefaultCases> usbSidDefaults{};

    bool operator==(const Settings&) const = default;
};

inline constexpr std::uint32_t minSongLengthMs = 1000;
inline constexpr std::uint32_t maxSongLengthMs = 24 * 60 * 60 * 1000;
inline constexpr std::uint32_t maxSilenceSeconds = 600;
inline constexpr std::uint32_t maxSkipShorterSeconds = 600;
inline constexpr std::uint32_t maxFadeOutMs = 30 * 1000;
inline constexpr std::uint32_t maxChangeFadeMs = 5 * 1000;
inline constexpr std::uint32_t minPlayingFps = 1;
inline constexpr std::uint32_t maxPlayingFps = 60;
inline constexpr std::uint32_t maxUltimateStartDelayMs = 5000;
inline constexpr std::uint32_t minUltimateConnectTimeoutMs = 500;
inline constexpr std::uint32_t maxUltimateConnectTimeoutMs = 30 * 1000;
inline constexpr std::uint32_t minUltimateRequestTimeoutMs = 1000;
inline constexpr std::uint32_t maxUltimateRequestTimeoutMs = 60 * 1000;
inline constexpr std::int32_t maxUsbSidClockPpm = 2000;
inline constexpr int maxHvscRelease = 9999; // HvscSettings::latestSeen; what hv_sids.txt can say

// What parseSettings() and SettingsStore::load() found.
struct SettingsRead {
    Settings settings;
    int schema = 0; // the file's; 0 when there's none
    // The flipSID that wrote the file ("app"), for an upgrade path when a format changes:
    // appBeforeVersions ("0.3.0") when the file has none, as every file before 0.4.0 has.
    std::string app;
    // Every member that couldn't be used ("output.volume: expected a number ..."), and other
    // things worth logging (a newer schema). Empty for a clean file.
    std::vector<std::string> notes;
    // Whether the file has playback.clock and output.stereo: a converted schema-1
    // profiles.json brings them only when it hasn't (ProfilesRead).
    bool hasClock = false;
    bool hasStereo = false;
};

// What a settings.json without "app" was written by: 0.3.0 was the last release without
// the member (user decision, 2026-11-13).
inline constexpr const char* appBeforeVersions = "0.3.0";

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
