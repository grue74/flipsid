// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The HVSC window (File > High Voltage SID Collection...) and the first-start question
// "Where are your SID files?" (DESIGN §8.1, decisions 5, 8 and 9): which release is
// installed, the check for a new one, what an update replaces and keeps, the space it
// needs, its progress and its result; and without a collection, the three ways to one
// (the same block in the question and the window): download HVSC into a folder, use an
// HVSC the user has, or download only HVSC's song lengths and tune info (the documents) for
// SID files the user has.
//
// Like the panels it's pure ImGui: the app fills an HvscView every frame, with plain
// texts and numbers (the module doesn't know the updater's types), and carries out the
// HvscCommands that come back: the network, the disk and the folder pickers are its.

#pragma once

#include <flipsid/ui/settings_window.h> // PathStatus

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::ui {

// The folder fields: an HVSC the user has, the one HVSC is downloaded into, and the
// optional folder of SIDs beside the documents. The question and the window share what
// is typed in them.
enum class HvscFolder : std::uint8_t { Existing, Download, Sid };
inline constexpr std::size_t hvscFolderCount = 3;
// The three ways to a collection, as the radio buttons have them; Download is the one
// recommended (the first).
enum class HvscChoice : std::uint8_t { Download, Existing, Documents };

struct HvscFolderPath {
    HvscFolder which = HvscFolder::Existing;
    std::string path; // UTF-8

    bool operator==(const HvscFolderPath&) const = default;
};

struct HvscView {
    // The collection (Settings' HVSC folder), UTF-8; empty when none is set.
    std::string collection;
    std::optional<int> installed; // the release it says it is ("DOCUMENTS/hv_sids.txt")
    // It has HVSC's documents, whatever release: updated in place. Otherwise the window
    // offers a download into a folder (none set, an empty one, a plain folder of SIDs).
    bool isHvsc = false;
    // The collection's folder isn't there (moved or deleted): said so, with Change Folder…
    // and the download into where it was.
    bool collectionMissing = false;
    // The app hasn't looked at the collection's folder yet (it reads it on a thread of its
    // own, and a drive that sleeps takes its time): `installed` and `isHvsc` say nothing,
    // and the window offers neither an update nor a download until they do.
    bool factsPending = false;

    // HVSC's documents on their own (DESIGN §8.1): the folder they are downloaded into
    // (the settings directory's "hvsc-documents"), and which release the ones there are,
    // when Settings' song lengths are those; nullopt otherwise.
    std::string documentsFolder;
    std::optional<int> documentsRelease;
    // The job that runs fetches the documents, not a release: its texts differ.
    bool documentsJob = false;
    // The oldest release flipSID takes and the one it was tested with (hvsc/install.h),
    // for the age texts; 0 when unknown (no texts).
    int minRelease = 0;
    int testedRelease = 0;

    // The release check.
    std::optional<int> latest; // what the source had when it last answered
    std::string checkMessage;  // why the last check failed; empty when it didn't
    std::string lastCheckText; // "Last checked 2026-10-12 14:03"; empty for nothing to say
    bool checkReleases = false; // the setting: look at startup, about weekly

    // What an update takes, for the collection's volume. Unknown sizes are said as HVSC
    // #85's ("about 85 MB").
    std::optional<std::uint64_t> archiveBytes; // the download
    std::optional<std::uint64_t> neededBytes;  // free space it needs
    std::optional<std::uint64_t> freeBytes;    // free space there is
    bool spaceShort = false;                   // not enough: no update
    // Why the collection can't be updated as things are (a folder in the update's way, a
    // collection that is a disk of its own): said in place of the button. Empty when it can.
    std::string updateProblem;
    // The collection's top entries that aren't HVSC's: the user's own, which stay. Folders
    // with a trailing '/'.
    std::vector<std::string> ownEntries;

    // The job that runs.
    // Checking is a release check, which the window shows in its check line; Starting is
    // an update that wasn't told the release and asks the source first: an update already,
    // with its progress and Cancel.
    enum class State : std::uint8_t { Idle, Checking, Starting, Downloading, Unpacking, Installing, Cancelling };
    State state = State::Idle;
    std::uint64_t done = 0;  // bytes: downloaded, or read of the archive while unpacking
    std::uint64_t total = 0; // of as many; 0 while it isn't known
    std::uint64_t files = 0; // unpacked
    int jobRelease = 0;      // the release it installs; 0 while it isn't known

    // The last update's end, until the next one starts.
    std::optional<bool> resultOk;
    bool resultCancelled = false; // the user stopped it: not ok, but no error either
    std::string resultText; // "HVSC #86 is installed", or what failed
    std::vector<std::string> added;    // what it did at the collection's top
    std::vector<std::string> replaced;
    std::vector<std::string> kept;
    bool httpsNote = false; // it failed because the server sends the download to HTTPS
    std::string noteText;   // "Song lengths still come from <path>"

    // The Download field: what it starts with, and what the app found at what is typed
    // there (the free space, or why it can't be used: a problem keeps the button off).
    std::string defaultDownloadFolder;
    PathStatus downloadFolderCheck;

    // The first start: the question is shown while this is set (the app clears it on an
    // answer), and what the app found at the folder typed into "Use a folder I have". A
    // folder without HVSC's documents is a warning, and can be used; a problem can't.
    bool askFirstStart = false;
    PathStatus folderCheck;
    PathStatus sidFolderCheck; // the documents' optional folder of SIDs
    // The question was answered or skipped before (the empty Browser asks it again): its
    // tick then starts as `checkReleases` is, not on, so Continue doesn't turn back on
    // what the user turned off.
    bool asked = false;

    // A folder picker's answer for one of the fields, for one frame.
    std::optional<HvscFolderPath> pickedFolder;
};

struct HvscCommands {
    bool check = false; // look for a new release now
    // Download and install a release: into `folder`, or over the collection when empty.
    struct Update {
        int release = 0; // 0: the latest, whichever that is
        std::string folder;
    };
    std::optional<Update> update;
    // Download HVSC's documents into HvscView::documentsFolder, and take `sidFolder` (may
    // be empty) as the collection.
    struct Documents {
        std::string sidFolder;
    };
    std::optional<Documents> documents;
    bool cancel = false;                  // stop the job that runs
    std::optional<bool> setCheckReleases; // the setting
    std::optional<HvscFolder> browse;     // show the folder picker for this field
    // What was typed or picked into a field: look at it (HvscView::folderCheck,
    // downloadFolderCheck).
    std::vector<HvscFolderPath> checkFolders;
    std::optional<std::string> openFolder; // open this folder (UTF-8) in the file manager
    bool chooseCollection = false;         // pick another folder as the collection (Settings')

    // The first start's answers. Continue gives one of useFolder, download and documents,
    // and the tick as setCheckReleases.
    std::optional<std::string> useFolder; // this folder is the collection
    std::optional<std::string> download;  // download HVSC into this one
    bool skipFirstStart = false;          // none: Skip, or Escape
};

class HvscWindow {
public:
    void open();
    // A finished download closes it (user decision 2026-11-14): the result goes to the
    // status bar instead, and the Browser has the tunes.
    void close() { open_ = false; }
    bool isOpen() const { return open_; }
    // Picks a way, as a click on its radio button does (the debug actions and tests).
    void choose(HvscChoice choice);

    // The window when open, and the first start's question when the view asks it.
    HvscCommands draw(const HvscView& view);

private:
    void drawWindow(const HvscView& view, HvscCommands& commands);
    void drawFirstStart(const HvscView& view, HvscCommands& commands);
    // The choices, `width` wide: Download HVSC, or "I have SID files already" with an
    // HVSC folder or the documents under it; only the chosen branch shows its fields. The
    // folder the chosen one works with and its check come back, for the button that follows.
    struct Chosen {
        const std::string* folder = nullptr;
        const PathStatus* check = nullptr;
        bool ready = false; // the button may be pressed
    };
    Chosen drawChoices(const HvscView& view, HvscCommands& commands, float width);
    // What the chosen way does, into the commands. The window's download names the
    // release it knows (HvscCommands::update); the question's leaves it to the app
    // (download), as before.
    void chooseCommand(HvscCommands& commands, const std::string& folder, std::optional<int> release) const;
    // A folder field with its Browse button; true when what's in it changed.
    bool folderField(const char* id, const char* browseId, HvscFolder which, const char* hint,
                     HvscCommands& commands);
    std::string& draft(HvscFolder which) { return drafts_[static_cast<std::size_t>(which)]; }

    bool open_ = false;
    bool focus_ = false;
    // What is in the fields, by HvscFolder.
    std::string drafts_[hvscFolderCount];
    // The collection the Download field was last set for (draw()); none yet at first.
    std::optional<std::string> downloadFor_;
    // A field's content was set from outside (the default, a picker): have it looked at.
    bool recheck_[hvscFolderCount] = {};
    // The way chosen, in the question and the window alike; and under "I have SID files
    // already", the one last chosen there, for when that branch is opened again.
    HvscChoice choice_ = HvscChoice::Download;
    HvscChoice haveChoice_ = HvscChoice::Existing;
    bool firstStartCheck_ = true;
};

// The full name for a new user; the id stays "HVSC" (its saved place).
inline constexpr const char* hvscWindowName = "High Voltage SID Collection (HVSC)###HVSC";
inline constexpr const char* firstStartName = "Where are your SID files?";

// What a folder of SIDs without HVSC's documents is told, in the first start's question
// and under Settings' HVSC folder alike: a warning (PathStatus::warning), not a problem.
inline constexpr const char* plainSidFolderWarning =
    "No DOCUMENTS/Songlengths.md5 here, so this isn't an HVSC: its tunes play, but song "
    "lengths, STIL texts and HVSC paths will be missing. It can be used anyway.";

// The texts, apart from their drawing.

// "84.8 MB", "542 MB", "12.3 GB", "870 bytes": decimal units, as HVSC's site gives them.
std::string byteText(std::uint64_t bytes);

// The one sentence that says what HVSC is and why here, at the top of the window and the
// question: the latest release is recommended (user decision, 2026-11-13).
inline constexpr const char* hvscIntroText =
    "flipSID works best with the latest High Voltage SID Collection (HVSC): the free "
    "archive of C64 music, 60,000+ tunes with their song lengths and tune info. Let flipSID "
    "download it: it unpacks the collection, keeps it up to date and lists every tune in the "
    "Browser and Search.";

// "HVSC #85 installed", "HVSC, release unknown", "Not an HVSC collection", "Not installed
// yet", "HVSC #85's song lengths and tune info, no collection"; "Looking at the folder..."
// while the facts are pending.
std::string hvscInstalledText(const HvscView& view);
// A release that is too old to use (before minRelease): the problem the window, Settings
// and the question say; and one older than the tested release: the warning.
std::string hvscTooOldText(int release, int minRelease);
std::string hvscOldText(int release, int testedRelease);
// The installed release's age, for the line under hvscInstalledText(): hvscTooOldText()
// as a problem, hvscOldText() as a warning, or nothing.
PathStatus hvscAgeText(const HvscView& view);
// The check's line: "HVSC #86 is available", "Up to date (#85)", "HVSC #86 is the latest
// release", the failure, "Checking..."; empty before any check.
struct HvscCheckText {
    std::string text;
    bool problem = false;
};
HvscCheckText hvscCheckText(const HvscView& view);
// The download and the space it needs: "Download: 84.8 MB. Free space needed: 542 MB
// (12.3 GB available)."
std::string hvscSpaceText(const HvscView& view);
// The update button: "Update to #86", "Install #85 again", "Install the latest release";
// without an HVSC "Download HVSC #85 (84.8 MB)".
std::string hvscUpdateLabel(const HvscView& view);
// The documents' button: "Download the song lengths and tune info (about 9 MB)", "Update the
// song lengths and tune info to #86", "Download the song lengths and tune info again".
std::string hvscDocumentsLabel(const HvscView& view);
// The running job: its line, the bar's text ("31.2 of 84.8 MB", "12,340 files unpacked")
// and how full the bar is (0-1); "Looking for the latest release..." while an update
// asks which one that is. Empty texts when idle or only checking.
struct HvscProgress {
    std::string phase;
    std::string bar;
    float fraction = 0.0f;
};
HvscProgress hvscProgress(const HvscView& view);
// The status bar's item: "HVSC #86 is available", or while a job runs "HVSC #86: 42 %",
// "HVSC #86: unpacking", "HVSC: starting". Empty text for none.
struct HvscStatusItem {
    std::string text;
    std::string tooltip;
};
HvscStatusItem hvscStatusItem(const HvscView& view);

} // namespace flipsid::ui
