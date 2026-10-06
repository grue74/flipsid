// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Settings window (File > Settings..., Cmd/Ctrl+,): where HVSC is, or a Songlengths.md5
// and STIL.txt on their own (DESIGN §1 goal 6), the C64 ROM folder (§4.6), and the song-end
// defaults (§4.3): default length, silence and fade-out. The engine and output settings
// stay in their panels; play forever is a top bar button.
//
// Like the panels it's pure ImGui: it draws the settings and returns what the user changed.
// The app shows the file and folder pickers (SDL), checks what's at the paths, applies the
// changes and saves them.

#pragma once

#include <flipsid/player/c64_roms.h>
#include <flipsid/settings/settings.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::ui {

enum class SettingsPath : std::uint8_t { Hvsc, Songlengths, Stil, Roms, Banner };

// What the app found at a path, shown under it.
struct PathStatus {
    std::string text; // empty: nothing to say
    bool problem = false;
};

struct SettingsStatus {
    PathStatus hvsc;
    PathStatus songlengths;
    PathStatus stil;
    // The ROMs the player read (PlayerSnapshot::roms); null while it hasn't yet.
    const C64Roms* roms = nullptr;
    std::string bundledRoms; // flipSID's own ROMs' folder; empty when left out
    PathStatus banner;
};

struct SettingsEdits {
    std::optional<Settings> settings;    // the settings as changed: apply and save them
    std::optional<SettingsPath> browse;  // show the picker for this path
};

class SettingsWindow {
public:
    void open();
    bool isOpen() const { return open_; }

    SettingsEdits draw(const Settings& settings, const SettingsStatus& status);

private:
    bool pathRow(const char* label, SettingsPath which, const std::string& value,
                 std::string_view placeholder, const PathStatus& status, std::string& result,
                 SettingsEdits& edits);

    bool open_ = false;
    bool focus_ = false;
    // What's typed into each field while it's being edited; the settings otherwise.
    std::array<std::string, 5> pathDrafts_;
    std::array<char, 32> lengthText_{};
    bool lengthEditing_ = false;
    bool lengthInvalid_ = false;
};

inline constexpr const char* settingsWindowName = "Settings";

// The ROMs as the Settings window describes them: each one found with libsidplayfp's name
// for it, and what's wrong with the rest; or why there are none.
// Without a directory, flipSID's own ROMs in `bundled` (empty: left out of this
// installation) are what's used.
std::string romStatusText(const C64Roms* roms, std::string_view directory,
                          std::string_view bundled = {});

// A path typed or pasted into a field: without the spaces around it, or the quotes that
// Windows' "Copy as path" adds.
std::string pastedPath(std::string text);

} // namespace flipsid::ui
