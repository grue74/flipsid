// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Colour markers in the library (DESIGN §4.4 "Colour markers", #369): a tune (or one of its
// subtunes) marked with one of playlist.h's markerColors in the Browser and Search, mostly
// to find where listening stopped going through an author's tunes. Kept by the tune's
// HVSC MD5, with its path as a hint, in markers.json in the settings directory:
//   { "schema": 1,
//     "markers": [ { "md5": "<32 hex digits>", "subtune": 3,   (absent: the whole tune)
//                    "path": "/MUSICIANS/H/Hubbard_Rob/Commando.sid",
//                    "marker": "yellow" } ] }
// Members this version doesn't know are kept with their marker, or at the top.
//
// Thread-safety: none. Loaded and saved on the UI thread.

#pragma once

#include <flipsid/library/md5.h>
#include <flipsid/settings/json_file.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flipsid {

struct TuneMarker {
    std::string marker;   // a markerColors name
    std::string hvscPath; // where the tune was when it was marked; a hint
    // Members this version doesn't know, as compact JSON with sorted keys; empty for none.
    std::string extra;

    bool operator==(const TuneMarker&) const = default;
};

class TuneMarkers {
public:
    using Key = std::pair<library::Md5, std::uint32_t>; // the tune, the subtune (0: whole)

    // The tune's (or subtune's) marker's colour; empty for none.
    std::string find(const library::Md5& md5, std::uint32_t subtune = 0) const;
    // Sets it; an empty colour takes it out. Returns whether anything changed.
    bool set(const library::Md5& md5, std::uint32_t subtune, std::string marker, std::string hvscPath);
    const std::map<Key, TuneMarker>& markers() const { return markers_; }
    bool empty() const { return markers_.empty(); }

    struct Reconciled {
        std::size_t moved = 0;   // to the file now at their path
        std::size_t removed = 0; // the collection has neither the MD5 nor the path
    };
    // After a full index (#369): a marker whose MD5 the collection no longer has moves to
    // the tune now at its path (an HVSC update that fixed the rip, user decision
    // 2026-10-24), or goes. `has` says whether the collection has an MD5, `md5At` which
    // MD5 the tune at an HVSC path has.
    Reconciled reconcile(const std::function<bool(const library::Md5&)>& has,
                         const std::function<std::optional<library::Md5>(const std::string&)>& md5At);

    bool operator==(const TuneMarkers&) const = default;

private:
    friend bool parseTuneMarkers(std::string_view, TuneMarkers&, std::vector<std::string>&);
    std::map<Key, TuneMarker> markers_;
};

inline constexpr int tuneMarkersSchemaVersion = 1;

bool parseTuneMarkers(std::string_view json, TuneMarkers& markers, std::vector<std::string>& notes);
std::string serializeTuneMarkers(const TuneMarkers& markers, std::string_view preserve = {});

class TuneMarkersStore {
public:
    using Status = json::FileStatus;

    explicit TuneMarkersStore(std::filesystem::path file);

    const std::filesystem::path& path() const { return path_; }
    // Never fails: without a usable file, none.
    TuneMarkers load(std::vector<std::string>& notes, Status* status = nullptr);
    // Refused after an Unreadable load. On failure returns false with the reason in error.
    bool save(const TuneMarkers& markers, std::string& error);

private:
    std::filesystem::path path_;
    std::string preserved_;
    bool saveRefused_ = false;
};

} // namespace flipsid
