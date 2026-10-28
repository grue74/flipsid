// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The freedesktop trash (apps/flipsid/trash.cpp), Linux's way of deleting a tune: run on
// any POSIX system into a scratch folder. macOS's and Windows' go through the system.

#include "../apps/flipsid/trash.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#if !defined(_WIN32)

namespace flipsid {
namespace {

namespace fs = std::filesystem;

std::string readAll(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void writeFile(const fs::path& file, const std::string& text)
{
    std::ofstream(file, std::ios::binary) << text;
}

TEST_CASE("a file moved to a freedesktop trash")
{
    const fs::path root = fs::temp_directory_path() / "flipsid_trash_test";
    fs::remove_all(root);
    fs::create_directories(root / "custom dir");
    const fs::path trash = root / "Trash";
    const fs::path tune = root / "custom dir" / "Mine.sid";
    writeFile(tune, "one");

    std::string error;
    REQUIRE(detail::moveToFreedesktopTrash(tune, trash, "2026-10-28T16:30:00", error));
    CHECK(!fs::exists(tune));
    CHECK(readAll(trash / "files" / "Mine.sid") == "one");
    // The path percent-encoded, the space too.
    CHECK(readAll(trash / "info" / "Mine.sid.trashinfo") ==
          "[Trash Info]\nPath=" + detail::trashInfoPath(tune) + "\nDeletionDate=2026-10-28T16:30:00\n");
    CHECK(detail::trashInfoPath(tune).find("custom%20dir/Mine.sid") != std::string::npos);

    // Another of the same name doesn't replace the first.
    writeFile(tune, "two");
    REQUIRE(detail::moveToFreedesktopTrash(tune, trash, "2026-10-28T16:31:00", error));
    CHECK(readAll(trash / "files" / "Mine.sid") == "one");
    CHECK(readAll(trash / "files" / "Mine.2.sid") == "two");
    CHECK(fs::exists(trash / "info" / "Mine.2.sid.trashinfo"));

    // A file that isn't there: an error, and no .trashinfo left behind.
    CHECK(!detail::moveToFreedesktopTrash(tune, trash, "2026-10-28T16:32:00", error));
    CHECK(!error.empty());
    CHECK(!fs::exists(trash / "info" / "Mine.3.sid.trashinfo"));
    fs::remove_all(root);
}

} // namespace
} // namespace flipsid

#endif
