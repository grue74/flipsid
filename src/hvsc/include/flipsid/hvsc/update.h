// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The whole way from "there is a newer HVSC" to the collection being it (DESIGN §8.1):
// download the release's archive (hvsc/download.h, resumable), unpack it beside the
// collection (hvsc/unpack.h), check what came out, and put it in place (hvsc/install.h).
// updateCollection() blocks for minutes: it belongs on a background thread.
//
// What it leaves beside the collection ("C64Music"):
//   C64Music.download/  the archive, or its part after a failure or a cancel, so the next
//                       try goes on with it; removed after a good update
//   C64Music.new/       the release being unpacked; removed whatever happens
// Until the last step the collection isn't touched, and that step is the old collection
// or the new one (install.h).
//
// Both folders are emptied and removed as the update goes, so they have to be its own:
// each gets a file named workFolderMarker when it is made, and a folder of that name that
// has things in it but not the marker is somebody else's. Then nothing is touched and the
// update doesn't start (updateObstacle()). They are beside the collection the path leads
// to: a symbolic link is followed first (resolvedCollection()), or the last step's renames
// would be from one volume to another.

#pragma once

#include <flipsid/hvsc/install.h>
#include <flipsid/ultimate/http.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::hvsc {

// Where releases come from: the folder the archives are in, plain HTTP (user decision).
// The official site's downloads point there.
inline constexpr std::string_view defaultHvscSource = "http://hvsc.brona.dk/HVSC";

// "<source>/HVSC_85-all-of-them.7z", and the 37-byte file that says which release the
// server has ("<source>/C64Music/DOCUMENTS/hv_sids.txt").
std::string releaseArchiveUrl(std::string_view source, int release);
std::string releaseCheckUrl(std::string_view source);

struct ReleaseCheck {
    std::optional<int> release; // the server's; nullopt when it couldn't be read
    std::string message;        // why not; empty when it could
};

// Asks the server which release it has. Blocks for a moment.
ReleaseCheck latestRelease(std::string_view source = defaultHvscSource,
                           const http::CancelToken* cancel = nullptr, const http::Timeouts& timeouts = {});

struct UpdateOptions {
    std::string source{defaultHvscSource};
    int release = 0;                  // which one to fetch (from latestRelease())
    // The "C64Music" folder it becomes; may not exist. A separator at its end is ignored.
    std::filesystem::path collection;
    // A release with fewer files isn't taken for HVSC (#85 has 61,324). The tests lower it.
    std::uint64_t minFiles = 50'000;
    http::Timeouts timeouts{};
};

enum class UpdatePhase : std::uint8_t { Downloading, Unpacking, Installing };

struct UpdateProgress {
    UpdatePhase phase = UpdatePhase::Downloading;
    std::uint64_t done = 0;   // bytes of the archive: downloaded, then read by the unpacker
    std::uint64_t total = 0;  // 0 when it isn't known
    std::uint64_t files = 0;  // unpacked so far
};
using UpdateProgressFn = std::function<void(const UpdateProgress&)>;

enum class UpdateError : std::uint8_t {
    None,
    Space,     // not enough free disk space to go on (known once the archive's size is)
    Download,  // see the message (and `https`)
    Unpack,
    Verify,    // what was unpacked isn't the release asked for
    Install,
    Cancelled,
    Folder,    // the folder can't be updated as things are (updateObstacle()); nothing was done
};

struct UpdateResult {
    UpdateError error = UpdateError::None;
    std::string message;        // what failed; empty when ok
    bool https = false;         // the server sends the download to HTTPS (DownloadError::Https)
    std::uint64_t files = 0;    // unpacked
    std::uint64_t needed = 0;   // Space: free bytes asked for, and what there is
    std::uint64_t available = 0;
    InstallPlan plan;           // what was replaced, added and kept

    bool ok() const { return error == UpdateError::None; }
};

UpdateResult updateCollection(const UpdateOptions& options, const UpdateProgressFn& progress = {},
                              const http::CancelToken* cancel = nullptr);

// The collection's folder as the update takes it: absolute, without a separator at its
// end, and with the symbolic links on the way followed (the folder itself may not exist
// yet). The given path when the system can't say.
std::filesystem::path resolvedCollection(const std::filesystem::path& collection);

// The file that marks a work folder as the update's own (see the top).
inline constexpr std::string_view workFolderMarker = ".flipsid-update";

// Why `collection` can't be updated or downloaded into as things are; empty when it can.
// updateCollection() asks first and ends with UpdateError::Folder and this message; a
// window asks to say it before the click. Reads the disk. The reasons:
// - it is a disk of its own, not a folder on one (a drive's root, or a mount point: not
//   told on Windows, where the install then fails at its first rename with nothing lost),
//   so the work folders beside it would be on another volume;
// - "<collection>.download" or "<collection>.new" is there and isn't the update's own;
// - it isn't an HVSC (no DOCUMENTS/hv_sids.txt that names a release and no
//   DOCUMENTS/Songlengths.md5) but has entries under HVSC's top names
//   (install.h's hvscTopEntries()), which the release would replace.
std::string updateObstacle(const std::filesystem::path& collection);

// The folders it works in, beside the collection ("C64Music/" is "C64Music" here: a
// separator at the end never puts them inside it).
std::filesystem::path downloadFolderFor(const std::filesystem::path& collection); // "<collection>.download"
std::filesystem::path unpackFolderFor(const std::filesystem::path& collection);   // "<collection>.new"
// Where a release's archive is while it is worked on: "<collection>.download/HVSC_85.7z".
// A file there is a whole one that waits to be unpacked; its part is download.h's
// partPathFor() of it.
// All three only add to the path they are given: updateCollection() gives them
// resolvedCollection()'s.
std::filesystem::path archivePathFor(const std::filesystem::path& collection, int release);

} // namespace flipsid::hvsc
