// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include "trash.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h> // SHFileOperationW()
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#endif

#include <system_error>

namespace flipsid {

#if defined(_WIN32)

bool moveToTrash(const std::filesystem::path& file, std::string& error)
{
    // Its list of paths ends in two NULs; an absolute path, or FOF_ALLOWUNDO is ignored.
    std::error_code ec;
    std::wstring from = std::filesystem::absolute(file, ec).make_preferred().wstring();
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    const int result = SHFileOperationW(&op);
    if (result != 0 || op.fAnyOperationsAborted) {
        // Its codes are mostly its own (DE_*), not Win32 errors.
        error = "the Recycle Bin refused it (code " + std::to_string(result) + ")";
        return false;
    }
    return true;
}

#else

namespace detail {

std::string trashInfoPath(const std::filesystem::path& file)
{
    std::error_code ec;
    const std::string text = std::filesystem::absolute(file, ec).lexically_normal().string();
    std::string out;
    constexpr const char* hex = "0123456789ABCDEF";
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        const bool plain = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
                           (byte >= '0' && byte <= '9') || byte == '-' || byte == '.' ||
                           byte == '_' || byte == '~' || byte == '/';
        if (plain) {
            out += static_cast<char>(byte);
        } else {
            out += '%';
            out += hex[byte >> 4];
            out += hex[byte & 15];
        }
    }
    return out;
}

bool moveToFreedesktopTrash(const std::filesystem::path& file, const std::filesystem::path& trash,
                            const std::string& now, std::string& error)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path files = trash / "files";
    const fs::path info = trash / "info";
    for (const fs::path& dir : {trash, files, info}) {
        if (!fs::is_directory(dir, ec)) {
            if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) {
                error = "couldn't make " + dir.string() + ": " + std::strerror(errno);
                return false;
            }
        }
    }
    const std::string stem = file.stem().string();
    const std::string extension = file.extension().string();
    const std::string content = "[Trash Info]\nPath=" + trashInfoPath(file) + "\nDeletionDate=" + now + "\n";
    // The .trashinfo is made first, exclusively, so two programs trashing at once can't
    // both take a name (the spec's rule).
    for (int n = 1; n < 10000; ++n) {
        const std::string name = n == 1 ? file.filename().string() : stem + "." + std::to_string(n) + extension;
        const fs::path infoFile = info / (name + ".trashinfo");
        const int fd = ::open(infoFile.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0) {
            if (errno == EEXIST) {
                continue;
            }
            error = "couldn't write " + infoFile.string() + ": " + std::strerror(errno);
            return false;
        }
        const bool written = ::write(fd, content.data(), content.size()) == static_cast<ssize_t>(content.size());
        ::close(fd);
        const fs::path target = files / name;
        if (written && fs::symlink_status(target, ec).type() == fs::file_type::not_found) {
            if (::rename(file.c_str(), target.c_str()) == 0) {
                return true;
            }
            error = std::strerror(errno);
            ::unlink(infoFile.c_str());
            return false;
        }
        ::unlink(infoFile.c_str());
        if (!written) {
            error = "couldn't write " + infoFile.string();
            return false;
        }
    }
    error = "the trash has too many files of that name";
    return false;
}

} // namespace detail

#if !defined(__APPLE__)

namespace {

std::string localTimeNow()
{
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%S", &tm);
    return text;
}

} // namespace

bool moveToTrash(const std::filesystem::path& file, std::string& error)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path path = fs::absolute(file, ec).lexically_normal();
    struct stat fileStat{};
    if (::lstat(path.c_str(), &fileStat) != 0) {
        error = std::strerror(errno);
        return false;
    }
    fs::path dataHome;
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg != nullptr && *xdg == '/') {
        dataHome = xdg;
    } else if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        dataHome = fs::path(home) / ".local" / "share";
    }
    // The home trash when it's on the file's file system.
    struct stat homeStat{};
    if (!dataHome.empty()) {
        fs::create_directories(dataHome, ec);
        if (::stat(dataHome.c_str(), &homeStat) == 0 && homeStat.st_dev == fileStat.st_dev) {
            return detail::moveToFreedesktopTrash(path, dataHome / "Trash", localTimeNow(), error);
        }
    }
    // Else the top of its own: the last folder up from it on the same device.
    fs::path top = path.parent_path();
    for (fs::path up = top.parent_path(); up != top; up = top.parent_path()) {
        struct stat upStat{};
        if (::stat(up.c_str(), &upStat) != 0 || upStat.st_dev != fileStat.st_dev) {
            break;
        }
        top = up;
    }
    return detail::moveToFreedesktopTrash(path, top / (".Trash-" + std::to_string(::getuid())), localTimeNow(),
                                          error);
}

#endif // !__APPLE__

#endif

} // namespace flipsid
