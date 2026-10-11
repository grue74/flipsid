// SPDX-License-Identifier: GPL-2.0-or-later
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
    std::filesystem::path collection; // the "C64Music" folder it becomes; may not exist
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
    Space,     // not enough free disk space to start
    Download,  // see the message (and `https`)
    Unpack,
    Verify,    // what was unpacked isn't the release asked for
    Install,
    Cancelled,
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

// The folders it works in, beside the collection.
std::filesystem::path downloadFolderFor(const std::filesystem::path& collection); // "<collection>.download"
std::filesystem::path unpackFolderFor(const std::filesystem::path& collection);   // "<collection>.new"

} // namespace flipsid::hvsc
