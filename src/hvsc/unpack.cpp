// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hvsc/unpack.h>

#include <flipsid/common/file_io.h>

#include <archive.h>
#include <archive_entry.h>

#include <array>
#include <fstream>
#include <memory>
#include <system_error>

namespace flipsid::hvsc {

namespace {

struct ArchiveFree {
    void operator()(archive* a) const { archive_read_free(a); }
};

std::string archiveMessage(archive* a)
{
    const char* text = archive_error_string(a);
    return text ? text : "unknown error";
}

} // namespace

std::optional<std::filesystem::path> safeEntryPath(std::string_view name)
{
    if (name.empty() || name.front() == '/' || name.front() == '\\') {
        return std::nullopt;
    }
    std::string clean;
    clean.reserve(name.size());
    std::size_t at = 0;
    while (at <= name.size()) {
        std::size_t end = name.find_first_of("/\\", at);
        if (end == std::string_view::npos) {
            end = name.size();
        }
        const std::string_view part = name.substr(at, end - at);
        at = end + 1;
        if (part.empty() || part == ".") {
            continue;
        }
        if (part == "..") {
            return std::nullopt;
        }
        for (const char c : part) {
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f || c == ':') {
                return std::nullopt;
            }
        }
        if (!clean.empty()) {
            clean += '/';
        }
        clean += part;
    }
    if (clean.empty()) {
        return std::nullopt;
    }
    try {
        return fileio::pathFromUtf8(clean);
    } catch (const std::system_error&) {
        return std::nullopt; // not UTF-8 (Windows)
    }
}

UnpackResult unpackArchive(const std::filesystem::path& archivePath, const std::filesystem::path& into,
                           const UnpackProgressFn& progress)
{
    UnpackResult result;
    const auto fail = [&result](UnpackError error, std::string message) {
        result.error = error;
        result.message = std::move(message);
        return result;
    };

    std::error_code ec;
    UnpackProgress state;
    if (const auto size = std::filesystem::file_size(archivePath, ec); !ec) {
        state.archiveSize = size;
    }

    const std::unique_ptr<archive, ArchiveFree> reader(archive_read_new());
    if (!reader) {
        return fail(UnpackError::Open, "out of memory");
    }
    archive* a = reader.get();
    // The 7z reader and nothing else: what isn't enabled isn't linked.
    archive_read_support_format_7zip(a);
    constexpr std::size_t blockSize = 256 * 1024;
#ifdef _WIN32
    const int opened = archive_read_open_filename_w(a, archivePath.c_str(), blockSize);
#else
    const int opened = archive_read_open_filename(a, archivePath.c_str(), blockSize);
#endif
    if (opened != ARCHIVE_OK) {
        return fail(UnpackError::Open, archiveMessage(a));
    }

    std::filesystem::create_directories(into, ec);
    if (ec) {
        return fail(UnpackError::Write, fileio::utf8FromPath(into) + ": " + ec.message());
    }

    std::filesystem::path lastFolder; // made already: 61,000 files share 2,000 folders
    std::array<char, 64 * 1024> buffer{};
    for (;;) {
        archive_entry* entry = nullptr;
        const int next = archive_read_next_header(a, &entry);
        if (next == ARCHIVE_EOF) {
            break;
        }
        if (next != ARCHIVE_OK && next != ARCHIVE_WARN) {
            return fail(UnpackError::Format, archiveMessage(a));
        }
        const char* name = archive_entry_pathname_utf8(entry);
        const std::string shown = name ? name : "(a name that isn't text)";
        const auto relative = name ? safeEntryPath(name) : std::nullopt;
        if (!relative) {
            return fail(UnpackError::Path, "the archive has an entry it must not have: " + shown);
        }
        const std::filesystem::path target = into / *relative;
        const auto type = archive_entry_filetype(entry);
        if (type == AE_IFDIR) {
            std::filesystem::create_directories(target, ec);
            if (ec) {
                return fail(UnpackError::Write, shown + ": " + ec.message());
            }
            lastFolder = target;
            continue;
        }
        if (type != AE_IFREG) {
            ++result.skipped; // a link or a device: nothing HVSC has
            continue;
        }
        if (const auto folder = target.parent_path(); folder != lastFolder) {
            std::filesystem::create_directories(folder, ec);
            if (ec) {
                return fail(UnpackError::Write, shown + ": " + ec.message());
            }
            lastFolder = folder;
        }
        std::ofstream file(target, std::ios::binary | std::ios::trunc);
        if (!file) {
            return fail(UnpackError::Write, shown + ": the file can't be made");
        }
        for (;;) {
            const la_ssize_t got = archive_read_data(a, buffer.data(), buffer.size());
            if (got == 0) {
                break;
            }
            if (got < 0) {
                return fail(UnpackError::Format, shown + ": " + archiveMessage(a));
            }
            file.write(buffer.data(), got);
            result.bytes += static_cast<std::uint64_t>(got);
        }
        file.close();
        if (!file) {
            return fail(UnpackError::Write, shown + ": the file can't be written (is the disk full?)");
        }
        ++result.files;
        if (progress) {
            state.files = result.files;
            state.bytes = result.bytes;
            const la_int64_t read = archive_filter_bytes(a, -1);
            state.archiveRead = read > 0 ? static_cast<std::uint64_t>(read) : 0;
            if (!progress(state)) {
                return fail(UnpackError::Cancelled, "cancelled");
            }
        }
    }
    return result;
}

} // namespace flipsid::hvsc
