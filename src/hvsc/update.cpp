// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hvsc/update.h>

#include <flipsid/common/file_io.h>
#include <flipsid/hvsc/download.h>
#include <flipsid/hvsc/unpack.h>

#include <algorithm>
#include <fstream>
#include <system_error>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace flipsid::hvsc {

namespace {

namespace fs = std::filesystem;

std::string_view withoutSlash(std::string_view source)
{
    while (!source.empty() && source.back() == '/') {
        source.remove_suffix(1);
    }
    return source;
}

UpdateResult failed(UpdateError error, std::string message)
{
    UpdateResult result;
    result.error = error;
    result.message = std::move(message);
    return result;
}

// "C64Music/" as "C64Music": a typed path can end in a separator, and the folders beside
// the collection are named by adding to its name. A root stays what it is.
fs::path withoutTrailingSeparator(fs::path path)
{
    while (!path.empty() && !path.has_filename() && path.has_relative_path()) {
        const fs::path parent = path.parent_path();
        if (parent == path) {
            break;
        }
        path = parent;
    }
    return path;
}

bool isHvsc(const fs::path& folder)
{
    std::error_code ec;
    return installedRelease(folder).has_value() ||
           fs::is_regular_file(folder / "DOCUMENTS" / "Songlengths.md5", ec);
}

// A folder the update may empty and remove: one that isn't there, one with its marker, or
// an empty one (which becomes its own).
bool ownWorkFolder(const fs::path& folder)
{
    std::error_code ec;
    const fs::file_status status = fs::symlink_status(folder, ec);
    if (!fs::exists(status)) {
        return true;
    }
    if (!fs::is_directory(status)) {
        return false;
    }
    if (fs::exists(fs::symlink_status(folder / workFolderMarker, ec))) {
        return true;
    }
    const bool empty = fs::is_empty(folder, ec);
    return empty && !ec;
}

// Makes the folder if need be and puts the marker in. A failure shows at the next step,
// which writes there too.
void claimWorkFolder(const fs::path& folder)
{
    std::error_code ec;
    fs::create_directories(folder, ec);
    const fs::path marker = folder / workFolderMarker;
    if (!ec && !fs::exists(fs::symlink_status(marker, ec))) {
        std::ofstream(marker, std::ios::binary | std::ios::trunc)
            << "flipSID made this folder for an HVSC update, and empties and removes it.\n";
    }
}

// On another volume than its parent: the root of a mounted disk.
bool isMountPoint(const fs::path& folder)
{
#ifdef _WIN32
    (void)folder;
    return false;
#else
    struct stat own {};
    struct stat above {};
    if (!folder.has_parent_path() || ::stat(folder.c_str(), &own) != 0 ||
        ::stat(folder.parent_path().c_str(), &above) != 0) {
        return false;
    }
    return own.st_dev != above.st_dev;
#endif
}

} // namespace

std::string releaseArchiveUrl(std::string_view source, int release)
{
    return std::string(withoutSlash(source)) + "/HVSC_" + std::to_string(release) + "-all-of-them.7z";
}

std::string releaseCheckUrl(std::string_view source)
{
    return std::string(withoutSlash(source)) + "/C64Music/DOCUMENTS/hv_sids.txt";
}

ReleaseCheck latestRelease(std::string_view source, const http::CancelToken* cancel,
                           const http::Timeouts& timeouts)
{
    ReleaseCheck check;
    std::string text;
    const DownloadResult fetched = fetchText(releaseCheckUrl(source), text, 64 * 1024, cancel, timeouts);
    if (!fetched.ok()) {
        check.message = fetched.message;
        return check;
    }
    check.release = parseHvscRelease(text);
    if (!check.release) {
        check.message = "the server's answer doesn't name a release";
    }
    return check;
}

fs::path resolvedCollection(const fs::path& collection)
{
    std::error_code ec;
    fs::path absolute = fs::absolute(collection, ec);
    if (ec) {
        absolute = collection;
    }
    absolute = withoutTrailingSeparator(absolute.lexically_normal());
    fs::path resolved = fs::weakly_canonical(absolute, ec);
    return ec || resolved.empty() ? absolute : withoutTrailingSeparator(resolved);
}

std::string updateObstacle(const fs::path& given)
{
    if (given.empty()) {
        return {};
    }
    const fs::path collection = resolvedCollection(given);
    const std::string name = fileio::utf8FromPath(collection);
    if (!collection.has_filename() || isMountPoint(collection)) {
        return name + " is a disk of its own, and the update works in folders beside the "
                      "collection on the same disk: use a folder on it, as " +
               fileio::utf8FromPath(collection / "C64Music");
    }
    for (const fs::path& work : {downloadFolderFor(collection), unpackFolderFor(collection)}) {
        if (!ownWorkFolder(work)) {
            return fileio::utf8FromPath(work) +
                   " is in the way: the update works in a folder of that name, which it empties "
                   "and removes, and this one isn't flipSID's. Move it away or use another folder";
        }
    }
    if (!isHvsc(collection)) {
        std::string names;
        for (const std::string& entry : hvscTopEntries(collection)) {
            names += (names.empty() ? "" : ", ") + entry;
        }
        if (!names.empty()) {
            return names + " in " + name +
                   " would be replaced by HVSC's of the same name, with everything inside: the "
                   "folder isn't an HVSC. Use another folder, or a new one inside it";
        }
    }
    return {};
}

fs::path downloadFolderFor(const fs::path& collection)
{
    fs::path folder = withoutTrailingSeparator(collection);
    folder += ".download";
    return folder;
}

fs::path unpackFolderFor(const fs::path& collection)
{
    fs::path folder = withoutTrailingSeparator(collection);
    folder += ".new";
    return folder;
}

fs::path archivePathFor(const fs::path& collection, int release)
{
    return downloadFolderFor(collection) / ("HVSC_" + std::to_string(release) + ".7z");
}

UpdateResult updateCollection(const UpdateOptions& options, const UpdateProgressFn& progress,
                              const http::CancelToken* cancel)
{
    if (options.release < 1 || options.collection.empty()) {
        return failed(UpdateError::Download, "no release or no folder to update");
    }
    const auto isCancelled = [cancel] { return cancel != nullptr && cancel->cancelled(); };
    std::error_code ec;
    // Where the path leads: beside a symbolic link the work folders would be on the
    // link's volume, and the last step renames.
    const fs::path collection = resolvedCollection(options.collection);
    // Before anything is fetched or removed.
    if (std::string obstacle = updateObstacle(collection); !obstacle.empty()) {
        return failed(UpdateError::Folder, std::move(obstacle));
    }
    const fs::path downloads = downloadFolderFor(collection);
    const fs::path unpacked = unpackFolderFor(collection);
    const fs::path archive = archivePathFor(collection, options.release);
    // Enough room for the rest of the way, with `have` bytes of the archive on the disk
    // already? Without an answer from the system it goes on.
    const auto spaceFor = [&](std::uint64_t archiveBytes, std::uint64_t have) {
        UpdateResult result;
        const std::uint64_t needed = requiredFreeBytes(archiveBytes) - std::min(have, archiveBytes);
        const auto free = freeBytesAt(collection);
        if (free && *free < needed) {
            result = failed(UpdateError::Space, "not enough free disk space");
            result.needed = needed;
            result.available = *free;
        }
        return result;
    };
    // Both work folders are the update's own from here (updateObstacle() saw to it).
    // An unpacked tree from a run that died is of no use: unpacking can't go on from it.
    fs::remove_all(unpacked, ec);
    claimWorkFolder(downloads);
    // And an archive of another release than this one only takes space.
    for (fs::directory_iterator it(downloads, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path name = it->path();
        if (name != archive && name != partPathFor(archive) && name != partInfoPathFor(archive) &&
            name.filename() != workFolderMarker) {
            std::error_code removeError;
            fs::remove_all(name, removeError);
        }
    }

    UpdateProgress state;
    // 1. The archive. A whole one from an earlier try (unpacking was cancelled) is used.
    if (!fs::is_regular_file(archive, ec)) {
        bool spaceChecked = false;
        UpdateResult noSpace;
        const DownloadResult got = downloadFile(
            releaseArchiveUrl(options.source, options.release), archive,
            [&](const DownloadProgress& p) {
                // The size is only known once the server answers.
                if (!spaceChecked && p.total != 0) {
                    spaceChecked = true;
                    noSpace = spaceFor(p.total, p.received);
                    if (!noSpace.ok()) {
                        return false;
                    }
                }
                if (progress) {
                    state.phase = UpdatePhase::Downloading;
                    state.done = p.received;
                    state.total = p.total;
                    progress(state);
                }
                return true;
            },
            cancel, options.timeouts);
        if (!noSpace.ok()) {
            return noSpace;
        }
        if (!got.ok()) {
            if (got.error == DownloadError::Cancelled || isCancelled()) {
                return failed(UpdateError::Cancelled, "cancelled");
            }
            UpdateResult result = failed(UpdateError::Download, got.message);
            result.https = got.error == DownloadError::Https;
            return result;
        }
    } else {
        // Nothing asks the server this time, but unpacking takes the same room. The archive
        // stays for a try with more of it.
        const std::uintmax_t size = fs::file_size(archive, ec);
        if (!ec) {
            UpdateResult noSpace = spaceFor(size, size);
            if (!noSpace.ok()) {
                return noSpace;
            }
        }
    }
    if (isCancelled()) {
        return failed(UpdateError::Cancelled, "cancelled");
    }

    // 2. Unpacked beside the collection, so the last step is renames on one volume.
    claimWorkFolder(unpacked);
    const UnpackResult out = unpackArchive(archive, unpacked, [&](const UnpackProgress& p) {
        if (progress) {
            state.phase = UpdatePhase::Unpacking;
            state.done = p.archiveRead;
            state.total = p.archiveSize;
            state.files = p.files;
            progress(state);
        }
        return !isCancelled();
    });
    const auto dropUnpacked = [&] {
        std::error_code removeError;
        fs::remove_all(unpacked, removeError);
    };
    if (!out.ok()) {
        dropUnpacked();
        if (out.error == UnpackError::Cancelled) {
            return failed(UpdateError::Cancelled, "cancelled");
        }
        if (out.error == UnpackError::Open || out.error == UnpackError::Format) {
            // A damaged archive would fail the same way next time: fetch it again then.
            fs::remove(archive, ec);
        }
        return failed(UpdateError::Unpack, out.message);
    }

    // 3. Is it what was asked for?
    const fs::path release = unpacked / "C64Music";
    UpdateResult result;
    result.files = out.files;
    const auto says = installedRelease(release);
    if (!says || *says != options.release || out.files < options.minFiles) {
        dropUnpacked();
        fs::remove(archive, ec);
        result.error = UpdateError::Verify;
        result.message = "what was downloaded isn't HVSC #" + std::to_string(options.release) + " (" +
                         std::to_string(out.files) + " files" +
                         (says ? ", it says release " + std::to_string(*says) : ", no release number") + ")";
        return result;
    }
    if (isCancelled()) {
        dropUnpacked();
        return failed(UpdateError::Cancelled, "cancelled");
    }

    // 4. In place. From here on a cancel waits: it is a moment's work.
    if (progress) {
        state.phase = UpdatePhase::Installing;
        progress(state);
    }
    InstallResult installed = installRelease(release, collection);
    result.plan = std::move(installed.plan);
    if (!installed.ok) {
        dropUnpacked();
        result.error = UpdateError::Install;
        result.message = std::move(installed.message);
        return result;
    }
    dropUnpacked();
    fs::remove_all(downloads, ec);
    return result;
}

} // namespace flipsid::hvsc
