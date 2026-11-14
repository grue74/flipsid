// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hvsc/documents.h>

#include <flipsid/common/file_io.h>

#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace flipsid::hvsc {

namespace fs = std::filesystem;

namespace {

std::string_view withoutSlash(std::string_view source)
{
    while (!source.empty() && source.back() == '/') {
        source.remove_suffix(1);
    }
    return source;
}

bool cancelled(const http::CancelToken* cancel)
{
    return cancel != nullptr && cancel->cancelled();
}

// Where a document waits until all of them are there.
fs::path newPathFor(const fs::path& folder, std::string_view name)
{
    return folder / (std::string(name) + ".new");
}

} // namespace

std::string documentUrl(std::string_view source, std::string_view name)
{
    return std::string(withoutSlash(source)) + "/C64Music/DOCUMENTS/" + std::string(name);
}

DocumentsResult downloadDocuments(const DocumentsOptions& options, const UpdateProgressFn& progress,
                                  const http::CancelToken* cancel)
{
    DocumentsResult result;
    std::error_code ec;
    fs::create_directories(options.folder, ec);
    if (ec && !fs::is_directory(options.folder)) {
        result.error = DownloadError::Write;
        result.message = "couldn't make " + fileio::utf8FromPath(options.folder) + ": " + ec.message();
        return result;
    }

    // The sizes first, for a bar that means something; a server that doesn't say leaves
    // the total at 0.
    UpdateProgress state;
    std::vector<std::optional<std::uint64_t>> sizes;
    for (std::string_view name : documentNames) {
        if (cancelled(cancel)) {
            result.error = DownloadError::Cancelled;
            result.message = "cancelled";
            return result;
        }
        sizes.push_back(remoteFileSize(documentUrl(options.source, name), cancel, options.timeouts));
    }
    bool allSizes = true;
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        if (sizes[i]) {
            state.total += *sizes[i];
        } else if (documentNames[i] != optionalDocument) {
            allSizes = false;
        }
    }
    if (!allSizes) {
        state.total = 0;
    }
    if (progress) {
        progress(state);
    }

    std::uint64_t before = 0; // the files done so far, in bytes
    std::vector<fs::path> ready;
    for (std::size_t i = 0; i < std::size(documentNames); ++i) {
        const std::string_view name = documentNames[i];
        const fs::path to = newPathFor(options.folder, name);
        const DownloadResult got = downloadFile(
            documentUrl(options.source, name), to,
            [&](const DownloadProgress& p) {
                state.done = before + p.received;
                if (progress) {
                    progress(state);
                }
                return true;
            },
            cancel, options.timeouts);
        if (!got.ok()) {
            if (got.error == DownloadError::Status && name == optionalDocument) {
                continue; // HVSC without a BUGlist: the rest is still worth having
            }
            result.error = got.error;
            result.https = got.error == DownloadError::Https;
            result.message = std::string(name) + ": " + got.message;
            return result;
        }
        if (name == documentNames[0]) {
            std::string text;
            std::string error;
            if (!fileio::readWholeFile(to, text, error, 64 * 1024) || !(result.release = parseHvscRelease(text))) {
                result.error = DownloadError::Status;
                result.message = "the server's hv_sids.txt doesn't name a release";
                return result;
            }
        } else if (name == documentNames[1]) {
            // HVSC's header; an HTML error page in its place would be taken for the file.
            char head[16] = {};
            std::ifstream in(to, std::ios::binary);
            in.read(head, sizeof(head) - 1);
            if (std::string_view(head, static_cast<std::size_t>(in.gcount())).substr(0, 10) != "[Database]") {
                result.error = DownloadError::Status;
                result.message = "the server's Songlengths.md5 isn't HVSC's (no [Database] header)";
                fs::remove(to, ec);
                return result;
            }
        }
        before += got.size;
        result.bytes += got.size;
        ++result.files;
        state.done = before;
        state.files = result.files;
        if (progress) {
            progress(state);
        }
        ready.push_back(to);
    }

    // All there: into their names. A rename on the same folder is the atomic step there is.
    for (const fs::path& from : ready) {
        fs::path to = from;
        to.replace_extension(); // "<name>.new" -> "<name>"
        fs::rename(from, to, ec);
        if (ec) {
            result.error = DownloadError::Write;
            result.message = "couldn't put " + fileio::utf8FromPath(to) + " in place: " + ec.message();
            return result;
        }
    }
    return result;
}

std::optional<int> documentsRelease(const fs::path& folder)
{
    std::error_code ec;
    if (folder.empty() || !fs::is_regular_file(folder / "Songlengths.md5", ec)) {
        return std::nullopt;
    }
    std::string text;
    std::string error;
    if (!fileio::readWholeFile(folder / "hv_sids.txt", text, error, 64 * 1024)) {
        return std::nullopt;
    }
    return parseHvscRelease(text);
}

} // namespace flipsid::hvsc
