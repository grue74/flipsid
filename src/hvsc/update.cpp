// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/hvsc/update.h>

#include <flipsid/common/file_io.h>
#include <flipsid/hvsc/download.h>
#include <flipsid/hvsc/unpack.h>

#include <system_error>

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

fs::path downloadFolderFor(const fs::path& collection)
{
    fs::path folder = collection;
    folder += ".download";
    return folder;
}

fs::path unpackFolderFor(const fs::path& collection)
{
    fs::path folder = collection;
    folder += ".new";
    return folder;
}

UpdateResult updateCollection(const UpdateOptions& options, const UpdateProgressFn& progress,
                              const http::CancelToken* cancel)
{
    if (options.release < 1 || options.collection.empty()) {
        return failed(UpdateError::Download, "no release or no folder to update");
    }
    const auto isCancelled = [cancel] { return cancel != nullptr && cancel->cancelled(); };
    std::error_code ec;
    const fs::path downloads = downloadFolderFor(options.collection);
    const fs::path unpacked = unpackFolderFor(options.collection);
    const fs::path archive = downloads / ("HVSC_" + std::to_string(options.release) + ".7z");
    // An unpacked tree from a run that died is of no use: unpacking can't go on from it.
    fs::remove_all(unpacked, ec);
    // And an archive of another release than this one only takes space.
    for (fs::directory_iterator it(downloads, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path name = it->path();
        if (name != archive && name != partPathFor(archive) && name != partInfoPathFor(archive)) {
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
                    const std::uint64_t needed = requiredFreeBytes(p.total) - p.received;
                    const auto free = freeBytesAt(options.collection);
                    if (free && *free < needed) {
                        noSpace = failed(UpdateError::Space, "not enough free disk space");
                        noSpace.needed = needed;
                        noSpace.available = *free;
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
    }
    if (isCancelled()) {
        return failed(UpdateError::Cancelled, "cancelled");
    }

    // 2. Unpacked beside the collection, so the last step is renames on one volume.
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
    InstallResult installed = installRelease(release, options.collection);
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
