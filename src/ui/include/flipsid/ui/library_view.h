// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The library as the panels show it: what the app's LibraryService (library_service.h)
// and the Browser's filter have at the start of the frame. The panels only read it; they
// ask for searches and filters through their commands.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/library_service.h>
#include <flipsid/library/search.h>
#include <flipsid/library/tree_filter.h>
#include <flipsid/library/user_song_lengths.h>
#include <flipsid/playlist/liked_songs.h>
#include <flipsid/playlist/playlist.h>
#include <flipsid/playlist/tune_markers.h>
#include <flipsid/playlist/tune_overrides.h>
#include <flipsid/profiles/profile_store.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::ui {

// The list a tune was played from, so only that list marks it as playing: a tune from
// Liked Songs (or later a playlist) is in the library too, but the user is playing the
// list. A file opened with File > Open, dropped or given on the command line counts as
// the library.
enum class PlayList : std::uint8_t { Library, LikedSongs, Playlist };

// A tune to play: a file from the library.
struct PlayRequest {
    std::string path;          // UTF-8
    std::uint32_t subtune = 0; // 1-based; 0: its start song
    PlayList list = PlayList::Library;
};

// Like or unlike a song (Liked Songs, DESIGN §4.4). The app adds the HVSC path from the
// index; `file` is where the panel knows it plays from, if anywhere.
struct LikeRequest {
    library::Md5 md5;
    std::uint32_t subtune = 1; // 1-based
    bool liked = true;
    std::string file; // UTF-8
};

// What a tune plays with everywhere (overrides.json, #158): the chip it's played as (6581
// or 8580; 0: the tune's) and the profile (its id; empty: none). nullopt leaves that one
// as it is.
struct TuneSound {
    library::Md5 md5;
    std::string hvscPath; // a hint for the file; empty: as it was
    std::optional<std::uint16_t> chip;
    std::optional<std::string> profile;
};

// The named SIDs a tune plays on everywhere (#315): `subtune` 0 for the whole tune;
// `sids` (ids, in the tune's SID order) empty takes the choice back.
struct TuneSids {
    library::Md5 md5;
    std::string hvscPath; // a hint for the file
    std::uint32_t subtune = 0;
    std::vector<std::string> sids;
    // Takes back every choice of the tune, the whole's and each subtune's (Reset Override).
    bool everySubtune = false;
};

// One named SID of the collection (#315), as the menus list it.
struct NamedSid {
    std::string id;
    std::string name;      // the user's; empty for one not named yet
    std::string label;     // the name, or "6581 (Hardsidi, socket 2)"
    std::uint16_t chip = 0; // 6581 or 8580
    std::string unitId;    // the entry it is fitted in; empty: not fitted
    std::string place;     // "Hardsidi, socket 2", or "Not fitted"
    std::string notes;
};

// A subtune's length everywhere (songlengths.user.md5, #143); nullopt takes it back.
struct TuneLength {
    library::Md5 md5;
    std::string hvscPath; // a hint for the file
    std::uint32_t subtune = 1;
    std::optional<std::uint32_t> ms;
};

// What the tunes' Override Everywhere and Reset Override menus ask for.
struct TuneChanges {
    std::vector<TuneSound> sounds;
    std::vector<TuneSids> sids;
    std::vector<TuneLength> lengths;
    // "Enter…": ask for this subtune's length (the Playlist panel has the question),
    // starting with ms.
    std::optional<TuneLength> askLength;

    void take(TuneChanges&& other)
    {
        for (TuneSound& sound : other.sounds) {
            sounds.push_back(std::move(sound));
        }
        for (TuneSids& choice : other.sids) {
            sids.push_back(std::move(choice));
        }
        for (TuneLength& length : other.lengths) {
            lengths.push_back(std::move(length));
        }
        if (other.askLength) {
            askLength = std::move(other.askLength);
        }
    }
};

// What a tune's Show menu asks for (MainWindow shows them).
struct ShowRequests {
    std::optional<std::uint32_t> inBrowser; // the index's tune, selected in the Browser
    std::optional<std::string> author;      // Search: the author filter
    std::optional<std::string> folder;      // Search: this folder, "/MUSICIANS/H/Hubbard_Rob"
    std::optional<std::string> text;        // Search: these words (Tune Info, #378)
    std::optional<std::uint16_t> year;      // Search: the year filter, that year (#378)

    void take(ShowRequests&& other)
    {
        if (other.inBrowser) {
            inBrowser = other.inBrowser;
        }
        if (other.author) {
            author = std::move(other.author);
        }
        if (other.folder) {
            folder = std::move(other.folder);
        }
        if (other.text) {
            text = std::move(other.text);
        }
        if (other.year) {
            year = other.year;
        }
    }
};

// Liked Songs as a playlist (DESIGN §4.4): its id. It's liked.json, not a file in
// playlists/; adding to it likes, removing unlikes, and its order is newest first.
inline constexpr std::string_view likedPlaylistId = "liked";

// A playlist as the panels see it.
struct PlaylistItem {
    std::string id;
    std::shared_ptr<const Playlist> playlist;
    // Its file changed (or was removed) outside flipSID while it has changes here too
    // (#367): the Playlist panel shows a bar to choose what's kept.
    enum class Outside { None, Changed, Removed };
    Outside outside = Outside::None;
    // Where listening stopped in it (#371): the row of the entry that last started.
    std::optional<std::size_t> stoppedAt{};
    bool liked() const { return id == likedPlaylistId; }
};

// Colour markers in the library (#369): set on these tunes (empty marker: cleared).
struct TuneMarkerRequest {
    struct Tune {
        library::Md5 md5;
        std::uint32_t subtune = 0; // 0: the whole tune
        std::string hvscPath;
    };
    std::vector<Tune> tunes;
    std::string marker;
};

// Entries for a playlist, from the Browser, Search, Liked Songs or files, put in front
// of entry `before` (nullopt: at the end).
struct PlaylistAdd {
    std::vector<PlaylistEntry> entries;
    std::optional<std::size_t> before;
    bool play = false; // and play the first of them (dropped files, "Play dropped files at once")
    std::string playlist{}; // its id; empty: the Playlist panel's open one (a new one if none is)
    bool newPlaylist = false; // into a new playlist instead, opened in a tab
};

// A tune added whole: when it has several subtunes, the playlist asks which of them to add
// (its start one, one picked, or all), as a little menu where it was dropped.
struct WholeTune {
    PlaylistEntry entry; // subtune 0
    std::uint32_t songs = 1;
    std::uint32_t startSong = 1;
    // The subtune its file's name asks for ("Tune.10.sid", #208), within songs: that one
    // is added as it is, never asked about. 0: none.
    std::uint32_t named = 0;
};

// What the Browser's and Search's gear menu picked (#407): Refresh, and whether the
// Browser follows Search and playback; nothing when nothing was.
struct ListOptions {
    bool refresh = false; // check the collection for changes
    bool reread = false;  // read every tune again
    std::optional<bool> browserFollowsSearch;
    std::optional<bool> browserFollowsPlayback;
};

struct LibraryView {
    // Null until the first index is built (a few seconds on the very first scan).
    std::shared_ptr<const library::LibraryIndex> index;
    // Null when there's no library service (the self-test, the unit tests).
    const library::LibraryStatus* status = nullptr;
    // An HVSC folder, a Songlengths.md5 or a STIL.txt is set in the settings.
    bool configured = false;
    // The HVSC folder is set: a click on the Browser's problems opens the HVSC window
    // (else Settings, where the other sources are).
    bool hvscFolderSet = false;
    // The latest finished search, which may be for an older query; null before any.
    std::shared_ptr<const library::SearchResults> searchResults;
    // The browser's filter as far as it's done: the result for Commands::browserFilter's
    // text, or an older one while the newest is still being worked on.
    std::shared_ptr<const library::TreeFilterResult> filter;
    bool filterBusy = false;
    // The list what plays was started from (PlayList).
    PlayList playingList = PlayList::Library;
    // Every playlist: Liked Songs first (when there's a LikedSongs), then the user's by
    // name. Empty in the unit tests that don't show any.
    std::vector<PlaylistItem> playlists;
    // The playlist and entry that plays when playingList is Playlist.
    std::string playingPlaylist;
    // With nothing loaded or the player stopped, Play starts the tab in front where
    // listening stopped (#371); not when that tab is what the stopped tune is from.
    struct Resume {
        std::string playlist;
        std::size_t row = 0;
    };
    std::optional<Resume> resume;
    std::optional<std::size_t> playingEntry;
    // How many times Next or Previous stepped the playlist (the top bar's buttons, their
    // keys): the user asked for the entry that plays, so the playlist shows it however
    // recently its list was used (#467).
    std::uint32_t entrySteps = 0;
    // Whether what plays was started from the playlist `id`, and from its entry `row`.
    // playingEntry is a row of playingPlaylist only: another playlist has a row with that
    // number too, even the same tune in it (a copy, an imported one), and doesn't play.
    bool playsFrom(std::string_view id) const
    {
        return playingList == PlayList::Playlist && playingPlaylist == id;
    }
    bool playsEntry(std::string_view id, std::size_t row) const
    {
        return playsFrom(id) && playingEntry == row;
    }
    const PlaylistItem* findPlaylist(std::string_view id) const
    {
        for (const PlaylistItem& item : playlists) {
            if (item.id == id) {
                return &item;
            }
        }
        return nullptr;
    }
    // The profiles, for the menus that choose one for a tune (#158), and what's chosen for
    // tunes everywhere. Null in the unit tests that don't show any.
    std::shared_ptr<const ProfileSet> profiles;
    std::shared_ptr<const TuneOverrides> tuneOverrides;
    // The SID collection (#315): every named SID, fitted ones first, as "SID ▸" lists them.
    // Empty without HardSID entries: the menus have no SID item then.
    std::vector<NamedSid> namedSids;
    std::shared_ptr<const TuneMarkers> tuneMarkers; // the library's colour markers (#369)
    // The user's own song lengths (#143), in front of the index's; null in the unit tests.
    std::shared_ptr<const library::UserSongLengths> userLengths;
    // A subtune's length everywhere it plays: the user's, else the index's
    // (Songlengths.md5), else nullopt (the default plays).
    std::optional<std::uint32_t> lengthMs(const library::LibraryTune& tune, std::uint32_t subtune) const
    {
        if (userLengths) {
            if (const auto ms = userLengths->lengthMs(tune.md5, subtune)) {
                return ms;
            }
        }
        return index ? index->lengthMs(tune, subtune) : std::nullopt;
    }
    PlayModes playModes; // how it plays (the top bar's mode buttons)
    // Liked Songs; null when there are none to show (the unit tests).
    std::shared_ptr<const LikedSongs> liked;
    // What plays when Songlengths.md5 doesn't know a subtune (Settings).
    std::uint32_t defaultSongLengthMs = 3 * 60 * 1000;
    // Subtunes known to be shorter are sound effects and jingles (Settings); 0: off.
    std::uint32_t skipShorterMs = 0;
    // The cover icon on the rows of covers (#376, Settings).
    bool markCovers = true;
    bool browserFollowsSearch = true;    // #407
    bool browserFollowsPlayback = false;
    bool playlistFollowsPlayback = true; // #467
};

} // namespace flipsid::ui
