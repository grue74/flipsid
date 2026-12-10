// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Who opens a MIME type by freedesktop's lists (platform's xdg_mime.h, #163): made-up
// config and data folders, so it runs on every platform.

#include "fixtures/temp_dir.h"

#include <flipsid/platform/xdg_mime.h>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace flipsid {
namespace {

namespace fs = std::filesystem;
using platform::XdgDirs;
using platform::xdgMimeApps;
using platform::xdgOpensWith;

constexpr const char* sid = "audio/prs.sid";
constexpr const char* flipsid = "com.dahliazone.flipsid.desktop";

void write(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path) << text;
}

// The user's config and data folders and one system data folder, under a temporary one.
struct Folders {
    test::TempDir root{"flipsid-xdg"};
    XdgDirs dirs;

    Folders()
    {
        dirs.configHome = (root / "config").string();
        dirs.configDirs = {(root / "etc-xdg").string()};
        dirs.dataHome = (root / "local-share").string();
        dirs.dataDirs = {(root / "usr-share").string()};
        dirs.desktops = {"kde"};
    }

    void app(const std::string& id, const std::string& mimeTypes, bool system = true, const std::string& extra = "")
    {
        const fs::path dir = fs::path(system ? dirs.dataDirs.front() : dirs.dataHome) / "applications";
        write(dir / id, "[Desktop Entry]\nType=Application\nName=" + id + "\nExec=true %f\nMimeType=" + mimeTypes +
                            "\n" + extra);
    }

    void userList(const std::string& text, const std::string& name = "mimeapps.list")
    {
        write(fs::path(dirs.configHome) / name, text);
    }
};

TEST_CASE("xdg mime: the only program that opens the type counts, with no default set")
{
    Folders f;
    f.app(flipsid, "audio/prs.sid;", false);
    f.app("vlc.desktop", "audio/mpeg;audio/flac;");
    const auto apps = xdgMimeApps(f.dirs, sid);
    CHECK(apps.defaultApp.empty());
    REQUIRE(apps.associated.size() == 1);
    CHECK(apps.associated.front() == flipsid);
    CHECK(xdgOpensWith(apps, flipsid));
}

TEST_CASE("xdg mime: several programs and no default: not sure, so not flipSID's")
{
    Folders f;
    f.app(flipsid, "audio/prs.sid;", false);
    f.app("other-player.desktop", "audio/prs.sid;");
    const auto apps = xdgMimeApps(f.dirs, sid);
    CHECK(apps.associated.size() == 2);
    CHECK_FALSE(xdgOpensWith(apps, flipsid));
}

TEST_CASE("xdg mime: the default decides")
{
    Folders f;
    f.app(flipsid, "audio/prs.sid;", false);
    f.app("other-player.desktop", "audio/prs.sid;");
    SUBCASE("another program's")
    {
        f.userList("[Default Applications]\naudio/prs.sid=other-player.desktop\n");
        const auto apps = xdgMimeApps(f.dirs, sid);
        CHECK(apps.defaultApp == "other-player.desktop");
        CHECK_FALSE(xdgOpensWith(apps, flipsid));
    }
    SUBCASE("flipSID's, as xdg-mime default writes it")
    {
        f.userList("[Added Associations]\naudio/prs.sid=com.dahliazone.flipsid.desktop;\n\n"
                   "[Default Applications]\naudio/prs.sid=com.dahliazone.flipsid.desktop\n");
        CHECK(xdgOpensWith(xdgMimeApps(f.dirs, sid), flipsid));
    }
    SUBCASE("a list of them: the first installed one")
    {
        f.userList("[Default Applications]\naudio/prs.sid=gone.desktop;com.dahliazone.flipsid.desktop;\n");
        CHECK(xdgMimeApps(f.dirs, sid).defaultApp == flipsid);
    }
}

TEST_CASE("xdg mime: the lists' precedence")
{
    Folders f;
    f.app(flipsid, "audio/prs.sid;", false);
    f.app("other-player.desktop", "audio/prs.sid;");
    SUBCASE("the desktop's own list before the plain one")
    {
        f.userList("[Default Applications]\naudio/prs.sid=com.dahliazone.flipsid.desktop\n");
        f.userList("[Default Applications]\naudio/prs.sid=other-player.desktop\n", "kde-mimeapps.list");
        CHECK(xdgMimeApps(f.dirs, sid).defaultApp == "other-player.desktop");
    }
    SUBCASE("the user's config before the system's data folder")
    {
        f.userList("[Default Applications]\naudio/prs.sid=com.dahliazone.flipsid.desktop\n");
        write(fs::path(f.dirs.dataDirs.front()) / "applications" / "mimeapps.list",
              "[Default Applications]\naudio/prs.sid=other-player.desktop\n");
        CHECK(xdgMimeApps(f.dirs, sid).defaultApp == flipsid);
    }
    SUBCASE("a default whose entry isn't installed is passed over")
    {
        f.userList("[Default Applications]\naudio/prs.sid=uninstalled.desktop\n");
        write(fs::path(f.dirs.configDirs.front()) / "mimeapps.list",
              "[Default Applications]\naudio/prs.sid=com.dahliazone.flipsid.desktop\n");
        CHECK(xdgMimeApps(f.dirs, sid).defaultApp == flipsid);
    }
}

TEST_CASE("xdg mime: removed and hidden entries don't open it")
{
    Folders f;
    f.app(flipsid, "audio/prs.sid;", false);
    SUBCASE("removed by the user")
    {
        f.app("other-player.desktop", "audio/prs.sid;");
        f.userList("[Removed Associations]\naudio/prs.sid=other-player.desktop;\n");
        CHECK(xdgOpensWith(xdgMimeApps(f.dirs, sid), flipsid));
    }
    SUBCASE("hidden by the user's own copy of the entry")
    {
        f.app("other-player.desktop", "audio/prs.sid;");
        f.app("other-player.desktop", "audio/prs.sid;", false, "Hidden=true\n");
        CHECK(xdgOpensWith(xdgMimeApps(f.dirs, sid), flipsid));
    }
    SUBCASE("flipSID's entry hidden: nobody")
    {
        f.app(flipsid, "audio/prs.sid;", false, "Hidden=true\n");
        const auto apps = xdgMimeApps(f.dirs, sid);
        CHECK(apps.associated.empty());
        CHECK_FALSE(xdgOpensWith(apps, flipsid));
    }
}

TEST_CASE("xdg mime: an added association and an entry in a subfolder count")
{
    Folders f;
    f.app("kde4/oldplayer.desktop", "audio/x-other;");
    f.userList("[Added Associations]\naudio/prs.sid=kde4-oldplayer.desktop;\n");
    const auto apps = xdgMimeApps(f.dirs, sid);
    REQUIRE(apps.associated.size() == 1);
    CHECK(apps.associated.front() == "kde4-oldplayer.desktop");
    CHECK_FALSE(xdgOpensWith(apps, flipsid));
}

TEST_CASE("xdg mime: no folders at all")
{
    Folders f;
    const auto apps = xdgMimeApps(f.dirs, sid);
    CHECK(apps.defaultApp.empty());
    CHECK(apps.associated.empty());
    CHECK_FALSE(xdgOpensWith(apps, flipsid));
}

} // namespace
} // namespace flipsid
