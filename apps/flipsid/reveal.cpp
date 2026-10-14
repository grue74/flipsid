// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include "reveal.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h> // ShellExecuteW()
#elif defined(__APPLE__)
#include <spawn.h>
#include <sys/wait.h>

#include <cerrno>
#include <cstring>
#include <thread>
#else
#include <SDL3/SDL.h>
#endif

#include <system_error>

#if defined(__APPLE__)
extern char** environ;
#endif

namespace flipsid {

#if defined(_WIN32)

bool revealInFileManager(const std::filesystem::path& path, std::string& error)
{
    // Explorer wants backslashes; the library's paths are built with '/'.
    std::wstring command = L"explorer.exe /select,\"" +
                           std::filesystem::path(path).make_preferred().wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                        &startup, &process)) {
        error = std::system_category().message(static_cast<int>(GetLastError()));
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

bool openInFileManager(const std::filesystem::path& folder, std::string& error)
{
    // "explore" opens the folder in Explorer, whatever is registered for folders.
    const auto result = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"explore", std::filesystem::path(folder).make_preferred().c_str(),
                      nullptr, nullptr, SW_SHOWNORMAL));
    if (result <= 32) { // its documented failure range
        error = std::system_category().message(static_cast<int>(GetLastError()));
        return false;
    }
    return true;
}

#elif defined(__APPLE__)

namespace {

// `open -R path` (select) or `open path` (a folder's contents).
bool runOpen(bool select, const std::filesystem::path& path, std::string& error)
{
    std::string file = path.string();
    char open[] = "open";
    char selectFlag[] = "-R";
    char* withFlag[] = {open, selectFlag, file.data(), nullptr};
    char* plain[] = {open, file.data(), nullptr};
    char** argv = select ? withFlag : plain;
    pid_t pid = 0;
    const int result = posix_spawn(&pid, "/usr/bin/open", nullptr, nullptr, argv, environ);
    if (result != 0) {
        error = std::strerror(result);
        return false;
    }
    // `open` hands the request to Finder and exits at once; reap it so it doesn't linger
    // as a zombie.
    std::thread([pid] {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
    }).detach();
    return true;
}

} // namespace

bool revealInFileManager(const std::filesystem::path& path, std::string& error)
{
    return runOpen(true, path, error);
}

bool openInFileManager(const std::filesystem::path& folder, std::string& error)
{
    return runOpen(false, folder, error);
}

#else

namespace {

// A file: URL for a path: bytes other than unreserved characters and '/' as %XX.
std::string fileUrl(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    std::string url = "file://";
    constexpr const char* hex = "0123456789ABCDEF";
    for (const char8_t c : text) {
        const auto byte = static_cast<unsigned char>(c);
        const bool plain = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
                           (byte >= '0' && byte <= '9') || byte == '-' || byte == '.' ||
                           byte == '_' || byte == '~' || byte == '/';
        if (plain) {
            url += static_cast<char>(byte);
        } else {
            url += '%';
            url += hex[byte >> 4];
            url += hex[byte & 15];
        }
    }
    return url;
}

} // namespace

bool revealInFileManager(const std::filesystem::path& path, std::string& error)
{
    std::error_code ec;
    const std::filesystem::path folder =
        std::filesystem::is_directory(path, ec) ? path : path.parent_path();
    return openInFileManager(folder, error);
}

bool openInFileManager(const std::filesystem::path& folder, std::string& error)
{
    if (!SDL_OpenURL(fileUrl(folder).c_str())) {
        error = SDL_GetError();
        return false;
    }
    return true;
}

#endif

} // namespace flipsid
