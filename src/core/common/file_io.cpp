// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/common/file_io.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <exception>
#include <fstream>
#include <system_error>

namespace flipsid::fileio {
namespace {

#ifdef _WIN32
std::string windowsError(DWORD code)
{
    return std::system_category().message(static_cast<int>(code));
}

// Writes and flushes the whole of data into a new file at path.
bool writeAndFlush(const std::filesystem::path& path, std::string_view data, std::string& error)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = "can't create " + utf8FromPath(path) + ": " + windowsError(GetLastError());
        return false;
    }
    bool ok = true;
    std::size_t done = 0;
    while (ok && done < data.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(data.size() - done, 1u << 30));
        DWORD written = 0;
        ok = WriteFile(file, data.data() + done, chunk, &written, nullptr) != 0 && written > 0;
        done += written;
    }
    if (!ok) {
        error = "can't write " + utf8FromPath(path) + ": " + windowsError(GetLastError());
    } else if (!FlushFileBuffers(file)) {
        ok = false;
        error = "can't flush " + utf8FromPath(path) + ": " + windowsError(GetLastError());
    }
    CloseHandle(file);
    return ok;
}

// ReplaceFileW() keeps the target's attributes and security and swaps the files in one
// step on NTFS. It fails when there's no target yet, which MoveFileExW() handles. A virus
// scanner or the indexer opening the target for a moment makes either fail with a
// sharing violation, so they're retried for about half a second.
bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to,
                 std::string& error)
{
    DWORD code = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (attempt > 0) {
            Sleep(static_cast<DWORD>(10 * attempt));
        }
        if (ReplaceFileW(to.c_str(), from.c_str(), nullptr,
                         REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr,
                         nullptr)) {
            return true;
        }
        code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
            if (MoveFileExW(from.c_str(), to.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                return true;
            }
            code = GetLastError();
        }
        const bool transient = code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION ||
                               code == ERROR_ACCESS_DENIED ||
                               code == ERROR_UNABLE_TO_REMOVE_REPLACED;
        if (!transient) {
            break;
        }
    }
    error = "can't replace " + utf8FromPath(to) + ": " + windowsError(code);
    return false;
}

unsigned long processId()
{
    return GetCurrentProcessId();
}
#else
std::string posixError(int code)
{
    return std::strerror(code);
}

bool writeAndFlush(const std::filesystem::path& path, std::string_view data,
                   const std::filesystem::path& target, std::string& error)
{
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        error = "can't create " + utf8FromPath(path) + ": " + posixError(errno);
        return false;
    }
    // Keep a mode the user gave the file (e.g. 0600), which the rename would otherwise
    // replace with the new file's.
    struct stat existing {};
    if (::stat(target.c_str(), &existing) == 0) {
        ::fchmod(fd, existing.st_mode & 07777);
    }
    bool ok = true;
    std::size_t done = 0;
    while (done < data.size()) {
        const ssize_t written = ::write(fd, data.data() + done, data.size() - done);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            ok = false;
            error = "can't write " + utf8FromPath(path) + ": " + posixError(errno);
            break;
        }
        done += static_cast<std::size_t>(written);
    }
    // On macOS fsync() only hands the data to the drive, which may write it later and out
    // of order, so after a power loss the rename could be there without the data.
    // F_BARRIERFSYNC makes the drive write it before anything issued after, the rename
    // included, which is the order that matters here; waiting for the drive to empty its
    // cache (F_FULLFSYNC) made a settings save 12 ms instead of 2 on the UI thread. File
    // systems that support neither (network, FAT) get fsync().
#ifdef __APPLE__
    const bool flushed = ok && (::fcntl(fd, F_BARRIERFSYNC) == 0 || ::fsync(fd) == 0);
#else
    const bool flushed = ok && ::fsync(fd) == 0;
#endif
    if (ok && !flushed) {
        ok = false;
        error = "can't flush " + utf8FromPath(path) + ": " + posixError(errno);
    }
    if (::close(fd) != 0 && ok) {
        ok = false;
        error = "can't write " + utf8FromPath(path) + ": " + posixError(errno);
    }
    return ok;
}

bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to,
                 std::string& error)
{
    if (::rename(from.c_str(), to.c_str()) != 0) {
        error = "can't replace " + utf8FromPath(to) + ": " + posixError(errno);
        return false;
    }
    return true;
}

unsigned long processId()
{
    return static_cast<unsigned long>(::getpid());
}
#endif

} // namespace

std::filesystem::path pathFromUtf8(std::string_view utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string utf8FromPath(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

bool readWholeFile(const std::filesystem::path& path, std::string& data, std::string& error,
                   std::uintmax_t maxSize)
{
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    if (size > maxSize) {
        error = "the file is too large (" + std::to_string(size) + " bytes)";
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "can't open the file";
        return false;
    }
    data.resize(static_cast<std::size_t>(size));
    in.read(data.data(), static_cast<std::streamsize>(size));
    if (in.gcount() != static_cast<std::streamsize>(size)) {
        error = "can't read the file";
        return false;
    }
    return true;
}

std::filesystem::path temporaryPathFor(const std::filesystem::path& path)
{
    std::string suffix = ".";
    suffix += std::to_string(processId());
    suffix += ".tmp";
    std::filesystem::path temp = path;
    temp += suffix;
    return temp;
}

namespace {

// The file a link at path leads to, so that a settings.json linked into a dotfiles folder
// is updated there rather than replaced by a file of its own. path itself when it isn't a
// link.
std::filesystem::path linkTarget(const std::filesystem::path& path)
{
    namespace fs = std::filesystem;
    fs::path target = path;
    // A few links deep at most, which also ends a loop of them.
    for (int depth = 0; depth < 8; ++depth) {
        std::error_code ec;
        if (!fs::is_symlink(target, ec)) {
            break;
        }
        const fs::path next = fs::read_symlink(target, ec);
        if (ec) {
            break;
        }
        target = next.is_absolute() ? next : target.parent_path() / next;
    }
    return target;
}

// Removes "<name>.<pid>.tmp" files that a process left next to path when it died between
// writing one and the rename: each launch has a new pid, so nothing else would. Files
// written to in the last minute may be another instance's write going on now.
void removeStaleTemporaries(const std::filesystem::path& path)
{
    namespace fs = std::filesystem;
    std::string prefix;
    try {
        prefix = utf8FromPath(path.filename()) + ".";
    } catch (const std::exception&) {
        return;
    }
    const fs::path folder = path.has_parent_path() ? path.parent_path() : fs::path(".");
    const auto cutoff = fs::file_time_type::clock::now() - std::chrono::minutes(1);
    std::error_code ec;
    for (auto it = fs::directory_iterator(folder, ec); !ec && it != fs::directory_iterator();
         it.increment(ec)) {
        std::string name;
        try {
            name = utf8FromPath(it->path().filename());
        } catch (const std::exception&) {
            continue;
        }
        constexpr std::string_view suffix = ".tmp";
        if (name.size() <= prefix.size() + suffix.size() ||
            name.compare(0, prefix.size(), prefix) != 0 ||
            name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) {
            continue;
        }
        const std::string_view pid = std::string_view(name).substr(
            prefix.size(), name.size() - prefix.size() - suffix.size());
        if (!std::all_of(pid.begin(), pid.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            continue;
        }
        std::error_code fileError;
        if (!it->is_regular_file(fileError) || it->last_write_time(fileError) > cutoff ||
            fileError) {
            continue;
        }
        fs::remove(it->path(), fileError);
    }
}

} // namespace

bool writeFileAtomically(const std::filesystem::path& linkOrPath, std::string_view data,
                         std::string& error)
{
    const std::filesystem::path path = linkTarget(linkOrPath);
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        // ReplaceFileW() would even move a folder aside (under wine), and would otherwise
        // be retried as if the error were passing.
        error = "can't replace " + utf8FromPath(path) + ": it's a folder";
        return false;
    }
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            error = "can't create " + utf8FromPath(path.parent_path()) + ": " + ec.message();
            return false;
        }
    }
    removeStaleTemporaries(path);
    const std::filesystem::path temp = temporaryPathFor(path);
#ifdef _WIN32
    bool ok = writeAndFlush(temp, data, error);
#else
    bool ok = writeAndFlush(temp, data, path, error);
#endif
    if (ok) {
        ok = replaceFile(temp, path, error);
    }
    if (!ok) {
        // Not a directory that was in the way: that isn't ours to remove.
        if (!std::filesystem::is_directory(temp, ec)) {
            std::filesystem::remove(temp, ec);
        }
    }
    return ok;
}

} // namespace flipsid::fileio
