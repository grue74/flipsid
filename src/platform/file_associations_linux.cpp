// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Linux: xdg-mime, with the desktop entry and the MIME definition the package carries
// (assets/dist/linux; README.txt says where they go). Without xdg-mime, or when the
// .desktop file isn't installed, the default can't be set from here.

#include <flipsid/platform/file_associations.h>
#include <flipsid/platform/xdg_mime.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace flipsid::platform {

namespace {

// Named for the app id SDL gives the window (SDL_SetAppMetadata's identifier: the
// Wayland app_id and the X11 WM_CLASS), which is how a desktop matches the window to
// this entry for its icon and name (#558).
constexpr const char* desktopEntry = "com.dahliazone.flipsid.desktop";

// Runs the program with execvp in a child, no shell; its exit status, or -1.
int run(const char* const argv[])
{
    const pid_t pid = ::fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        // Quiet: xdg-mime chats on stdout.
        if (const int null = ::open("/dev/null", O_WRONLY); null >= 0) {
            ::dup2(null, STDOUT_FILENO);
            ::dup2(null, STDERR_FILENO);
        }
        ::execvp(argv[0], const_cast<char* const*>(argv));
        ::_exit(127);
    }
    int status = 0;
    if (::waitpid(pid, &status, 0) < 0) {
        return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

} // namespace

bool registerSidFiles(std::string&)
{
    return true; // the package's desktop entry and flipsid.xml, once installed, are it
}

FileAssociation claimSidFiles()
{
    FileAssociation result;
    // The .desktop file has to be installed for xdg-mime to accept it: it checks.
    const char* const query[] = {"xdg-mime", "query", "default", "audio/prs.sid", nullptr};
    const int probe = run(query);
    if (probe == 127 || probe < 0) {
        result.error = "xdg-mime isn't installed";
        return result;
    }
    const char* const set[] = {"xdg-mime", "default", desktopEntry, "audio/prs.sid", nullptr};
    const int status = run(set);
    if (status != 0) {
        result.error = std::string("xdg-mime default ") + desktopEntry + " audio/prs.sid failed (" +
                       std::to_string(status) + "): is " + desktopEntry +
                       " installed (README.txt)?";
        return result;
    }
    result.claimed = true;
    return result;
}

SidFilesDefault sidFilesDefault()
{
    const XdgMimeApps apps = xdgMimeApps(xdgDirsFromEnvironment(), "audio/prs.sid");
    SidFilesDefault result;
    result.flipsid = xdgOpensWith(apps, desktopEntry);
    if (!apps.defaultApp.empty()) {
        result.holder = apps.defaultApp + " (the default)";
    } else if (apps.associated.empty()) {
        result.holder = "no program";
    } else {
        for (const std::string& id : apps.associated) {
            result.holder += (result.holder.empty() ? "" : ", ") + id;
        }
        result.holder += " (no default set)";
    }
    return result;
}

bool sidFilesRegistered()
{
    return true; // see the header: nothing of ours to check here
}

bool undoUnaskedSidDefault()
{
    return false; // registerSidFiles() never set one here
}

bool openDefaultAppsForSid()
{
    return false;
}

} // namespace flipsid::platform
