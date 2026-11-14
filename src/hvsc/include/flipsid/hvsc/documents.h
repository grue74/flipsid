// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// HVSC's documents on their own (DESIGN §8.1): Songlengths.md5, STIL.txt and BUGlist.txt,
// with hv_sids.txt to say which release they are, fetched from the source's unpacked
// C64Music/DOCUMENTS/ (hvsc.brona.dk serves the whole collection unpacked beside the
// archives) into a folder of the app's. About 9 MB instead of the 85 MB archive, for a
// user who has SID files already and wants their song lengths and tune info; the app points
// its Settings' Songlengths.md5 and STIL.txt at them (settings.h). downloadDocuments()
// blocks: it belongs on the updater's thread.

#pragma once

#include <flipsid/hvsc/download.h>
#include <flipsid/hvsc/update.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::hvsc {

// "<source>/C64Music/DOCUMENTS/<name>".
std::string documentUrl(std::string_view source, std::string_view name);

// The four files, in the order they are fetched: the release first, so a server that has
// nothing is found out with 37 bytes.
inline constexpr std::string_view documentNames[] = {"hv_sids.txt", "Songlengths.md5", "STIL.txt", "BUGlist.txt"};
// The only one that may be missing on the server: it is small and HVSC could drop it.
inline constexpr std::string_view optionalDocument = "BUGlist.txt";
// HVSC #85's total, for the texts while the server hasn't said (Songlengths.md5 5.2 MB,
// STIL.txt 3.75 MB, BUGlist.txt 7.5 KB, hv_sids.txt 37 bytes).
inline constexpr std::uint64_t usualDocumentsBytes = 8'962'918;

struct DocumentsOptions {
    std::string source{defaultHvscSource};
    std::filesystem::path folder; // where they go; made when it isn't there
    http::Timeouts timeouts{};
};

struct DocumentsResult {
    DownloadError error = DownloadError::None;
    std::string message;         // what failed; empty when ok
    bool https = false;          // the server sends the download to HTTPS
    std::optional<int> release;  // what hv_sids.txt said, once it was read
    std::uint64_t bytes = 0;     // of the files put in place
    std::uint64_t files = 0;

    bool ok() const { return error == DownloadError::None; }
};

// Fetches the documents into options.folder. Each is downloaded beside its name first
// ("<name>.new", resumable like download.h's downloads) and only when all of them are
// there do they take their names, so the folder never has a Songlengths.md5 of one
// release beside a STIL.txt of another. A Songlengths.md5 that doesn't start with HVSC's
// "[Database]" header, or an hv_sids.txt without a release, is DownloadError::Status.
// Progress is UpdateProgress in its Downloading phase: bytes over the four files, `total`
// from the sizes the server gave to HEADs first (0 when it gave none), `files` done.
DocumentsResult downloadDocuments(const DocumentsOptions& options, const UpdateProgressFn& progress = {},
                                  const http::CancelToken* cancel = nullptr);

// Which release the documents in `folder` are: hv_sids.txt's number, when Songlengths.md5
// is there beside it; nullopt for no documents (or ones without a release).
std::optional<int> documentsRelease(const std::filesystem::path& folder);

} // namespace flipsid::hvsc
