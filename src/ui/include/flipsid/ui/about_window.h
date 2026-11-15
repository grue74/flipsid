// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Help > About flipSID...: the version and build, what it's built with, and where the log
// and the settings are, with a way to open them and to copy the version for a report
// (DESIGN §5, "About"). Pure ImGui like the other windows: the app fills an AboutView and
// carries out the AboutCommands (the file manager is its).

#pragma once

#include <optional>
#include <string>

namespace flipsid::ui {

struct AboutView {
    std::string version;        // "0.1.0"
    std::string build;          // "release" or "debug"
    std::string libraries;      // "SDL 3.4.16, Dear ImGui 1.92.9b"
    std::string platform;       // "macOS"
    std::string logFile;        // UTF-8; empty without a settings folder
    std::string settingsFolder; // UTF-8; empty without one
    // The package's COPYING.txt and licenses/ (UTF-8), empty when they aren't beside the app.
    std::string copyingFile;
    std::string licensesFolder;
};

// The one line a report needs: "flipSID 0.1.0 (release build), SDL 3.4.16, ..., macOS".
// The log's first line says the same.
std::string versionLine(const AboutView& view);

struct AboutCommands {
    std::optional<std::string> openFolder; // open this folder (UTF-8) in the file manager
    std::optional<std::string> reveal;     // show this file (UTF-8) in its folder
};

class AboutWindow {
public:
    void open();
    bool isOpen() const { return open_; }
    AboutCommands draw(const AboutView& view);

private:
    bool open_ = false;
    bool focus_ = false;
};

inline constexpr const char* aboutWindowName = "About flipSID";
// Where bugs and ideas go, as the READMEs say: About and Help link to it.
inline constexpr const char* issuesUrl = "https://gitlab.com/dahliazone/c64/flipsid/-/work_items";
// The corresponding source: the repository, tagged per release, with the pinned libraries.
inline constexpr const char* sourceUrl = "https://gitlab.com/dahliazone/c64/flipsid";
// flipSID's own copyright, as README.md, README.txt and the macOS Info.plist say it.
inline constexpr const char* copyrightNotice = "Copyright (C) 2026 Max A. Vilkki a.k.a. codise";

} // namespace flipsid::ui
