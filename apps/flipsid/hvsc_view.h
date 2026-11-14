// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What the app decides about HVSC's download and update (DESIGN §8.1) without a window:
// when the first start's question is due, what is at a collection's folder, what the
// folders typed into the question are told, and the ui::HvscView made from the settings
// and the updater's snapshot. No SDL is here, so the tests read it all without a window.

#pragma once

#include <flipsid/hvsc/documents.h>
#include <flipsid/hvsc/install.h>
#include <flipsid/hvsc/updater.h>
#include <flipsid/settings/settings.h>
#include <flipsid/ui/hvsc_window.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

// HVSC #85's archive: what an update is taken to need while the server hasn't said how
// big the latest one is (the window says "about 540 MB" then).
inline constexpr std::uint64_t usualHvscArchiveBytes = 84'827'547;

// Whether "Where are your SID files?" is asked by itself at startup: once (`asked`), only
// with nothing set up (`configured`: an HVSC folder, a Songlengths.md5 or a STIL.txt), in
// the app proper (`interactive`, not the self-test), and only when the settings file was
// read or isn't there yet. `loaded` is nullopt without a settings directory. A file that
// is damaged or can't be read says nothing about whether the user was asked before, and
// the answer couldn't be kept either.
bool firstStartDue(bool asked, bool configured, bool interactive,
                   std::optional<SettingsStore::Status> loaded);

// A typed or picked folder (UTF-8) as the engine and the settings take it: without a
// separator at its end (library::normalCollectionRoot()), so the folders the update works
// in land beside it and not inside. It has to be a whole path: "C64Music" would be
// wherever the app was started from ("/" from the Finder), so a path that isn't absolute
// gives an empty one, as an empty one does. A "~" at its start is the home folder ($HOME;
// not on Windows, where it is a name like any other).
std::filesystem::path hvscCollectionPath(const std::string& folder);
std::string hvscCollectionText(const std::string& folder); // the same, UTF-8
// The settings' HVSC folder, which the library takes as it is, a path that isn't whole
// from where the app runs: the same folder the Browser shows.
std::filesystem::path hvscSettingsFolder(const std::string& hvscPath);

// Where a download goes unless the user picks a folder: "C64Music" in the settings
// directory (`prefDir`, UTF-8, ending in a separator). On Windows that directory roams
// with the profile and 376 MB shouldn't, so `localData` (%LOCALAPPDATA%\flipSID, as the
// index cache has it) goes first when it is given. Empty without either.
std::string defaultHvscFolder(const std::string& prefDir, const std::string& localData = {});
// Where HVSC's documents alone go: "hvsc-documents" in the settings directory (user
// decision, 2026-11-13; 9 MB may roam). Empty without one.
std::string hvscDocumentsFolder(const std::string& prefDir);
// The paths Settings gets when the documents are in `folder`: its Songlengths.md5 and
// STIL.txt.
std::string hvscDocumentsSonglengths(const std::string& folder);
std::string hvscDocumentsStil(const std::string& folder);
// Whether Settings' song lengths are the documents in `folder` (then their release is
// the one the window shows, and the weekly check compares against).
bool usesHvscDocuments(const Settings& settings, const std::string& folder);

// What is at the collection's folder. hvscFactsAt() reads the disk (a folder on a network
// drive that has gone away takes seconds to say so): the app runs it on a thread of its
// own and keeps the answer.
struct HvscFacts {
    std::string collection; // the settings' HVSC folder it was asked about, as it is there
    bool missing = false;   // no folder there: moved, deleted, or on a drive that is gone
    bool isHvsc = false;    // it has HVSC's documents: updated in place
    std::optional<int> installed;        // hvsc::installedRelease()
    std::vector<std::string> ownEntries; // hvsc::ownTopEntries(), for an HVSC
    std::optional<std::uint64_t> freeBytes;
    // hvsc::updateObstacle(), for an HVSC: why it can't be updated as things are.
    std::string obstacle;

    bool operator==(const HvscFacts&) const = default;
};
HvscFacts hvscFactsAt(const std::string& collection);

// What the "Use an HVSC I have" field is told about its folder: nothing for an HVSC, a
// warning for a folder without HVSC's documents (ui::plainSidFolderWarning: it can be
// used), a problem for what isn't a folder or isn't a whole path (wholePathProblem), and
// for an HVSC before hvsc::minSupportedRelease (ui::hvscTooOldText(): refused, DESIGN
// §8.1). A path that started with "~" is told where that is. Reads the disk.
ui::PathStatus existingFolderStatus(const std::string& folder);
// And the documents' optional folder of SIDs: nothing for an empty one or a folder, a
// problem for what isn't one or isn't a whole path. An HVSC there is noted: the downloaded
// documents are read over its own (DESIGN §4.5).
ui::PathStatus sidFolderStatus(const std::string& folder);
// The same test for Settings' HVSC folder (ui::SettingsStatus::hvsc and hvscRelease),
// which also says what an HVSC has: "HVSC #85", "HVSC, release unknown", "Not an HVSC
// collection"; an empty release for no folder, where Settings offers the download.
struct SettingsHvscCheck {
    ui::PathStatus status;
    std::string release;
};
SettingsHvscCheck settingsHvscCheck(const std::string& folder);
// And the Download field: the free space where the folder is or will be, a problem when
// that isn't enough for `archiveBytes` (nullopt: HVSC #85's), when the path can't be a
// folder or isn't whole, or when the update couldn't work there (hvsc::updateObstacle():
// things of the user's under HVSC's names, a folder in the way, a disk of its own), and a
// note for a folder with things in it. Reads the disk. `freeBytesAt` is where the free
// space comes from: the tests give their own, so they don't hang on the machine's disk.
using FreeBytesProbe = std::optional<std::uint64_t> (*)(const std::filesystem::path&);
ui::PathStatus downloadFolderStatus(const std::string& folder, std::optional<std::uint64_t> archiveBytes,
                                    FreeBytesProbe freeBytesAt = hvsc::freeBytesAt);

// "Last checked 2026-10-12 14:03" in local time; empty for 0 (never).
std::string hvscLastCheckText(std::int64_t when);

// How an update ended, for the window: "HVSC #85 is installed: 61,324 files." or what
// failed.
std::string hvscResultText(const hvsc::UpdateResult& result, int release);
// And a documents download: "HVSC #85's song lengths and tune info are installed (9.0 MB)."
std::string hvscDocumentsResultText(const hvsc::DocumentsResult& result);

// What a job that is through leaves in the settings; the app does the rest (the library,
// the notices), and at a quit only this.
//
// The source's answer: when it was (`now`, Unix seconds) and which release it has. False
// when the job got none: after a failure the next start asks again.
bool stampHvscCheck(Settings& settings, const hvsc::Updater::Snapshot& job, std::int64_t now);
// The folder (UTF-8) a finished update makes the settings' HVSC folder: the one it went
// into, when it went well, isn't the settings' already, and the settings' folder is still
// what it was when the update started (`pathAtStart`). A folder the user chose meanwhile
// stays. Empty for no change.
std::string hvscFolderToAdopt(const Settings& settings, const hvsc::Updater::Snapshot& job,
                              const std::string& pathAtStart);

// Everything hvscView() is made from. The app's own state comes as it is; the view's
// folder checks, the picked folder and the first start's flag are the app's to fill in.
struct HvscViewInput {
    const Settings* settings = nullptr;
    HvscFacts facts;                 // used when they are about settings->hvscPath
    hvsc::Updater::Snapshot updater; // default: no updater yet
    std::string checkMessage;        // why the last check the user asked for failed
    std::string defaultDownloadFolder;
    std::string documentsFolder;             // hvscDocumentsFolder()
    std::optional<int> documentsRelease;     // of the documents there, when Settings uses them
};
// What is told for a folder that isn't a whole path.
inline constexpr const char* wholePathProblem = "Give the whole path, from the disk's root";

ui::HvscView hvscView(const HvscViewInput& input);

} // namespace flipsid
