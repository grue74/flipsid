// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What the app decides about HVSC's download and update without a window
// (apps/flipsid/hvsc_view.h): when the first start's question is due, what is found at a
// collection's folder, what the question's folders are told, and the HVSC window's view
// from the settings and an updater's snapshot made by hand. Small folders of the tests'
// own; no HVSC, no network.

#include "hvsc_view.h"

#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace flipsid {
namespace {

namespace fs = std::filesystem;
using Status = SettingsStore::Status;
using ui::HvscView;

// A disk of the tests' own: what the machine's has free must not decide a test.
std::optional<std::uint64_t> roomyDisk(const fs::path&)
{
    return 10'000'000'000;
}

std::optional<std::uint64_t> tightDisk(const fs::path&)
{
    return 100'000'000;
}

std::optional<std::uint64_t> unknownDisk(const fs::path&)
{
    return std::nullopt;
}

ui::PathStatus downloadStatus(const std::string& folder, std::optional<std::uint64_t> archiveBytes,
                              FreeBytesProbe disk = roomyDisk)
{
    return downloadFolderStatus(folder, archiveBytes, disk);
}

void writeFile(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string utf8(const fs::path& path)
{
    return fileio::utf8FromPath(path);
}

// An HVSC as far as the checks look: its documents, a tune, and the user's own things.
fs::path makeHvsc(const fs::path& root, int release)
{
    writeFile(root / "DOCUMENTS" / "hv_sids.txt", "Release " + std::to_string(release) + "\n");
    writeFile(root / "DOCUMENTS" / "Songlengths.md5", "[Database]\n");
    writeFile(root / "MUSICIANS" / "H" / "Hubbard_Rob" / "Commando.sid", "PSID");
    writeFile(root / "custom" / "mine.sid", "PSID");
    writeFile(root / "Liked Songs1.m3u", "#EXTM3U\n");
    return root;
}

Settings settingsFor(const fs::path& collection)
{
    Settings settings;
    settings.hvscPath = utf8(collection);
    return settings;
}

TEST_CASE("hvsc view: the first start's question is asked once, with nothing set up")
{
    CHECK(firstStartDue(false, false, true, Status::Missing));
    CHECK(firstStartDue(false, false, true, Status::Loaded));
    // Answered or skipped before; a collection, a Songlengths.md5 or a STIL.txt is set.
    CHECK_FALSE(firstStartDue(true, false, true, Status::Loaded));
    CHECK_FALSE(firstStartDue(false, true, true, Status::Loaded));
    // The self-test asks nothing.
    CHECK_FALSE(firstStartDue(false, false, false, Status::Missing));
    // A settings file that is damaged or can't be read doesn't say whether it was asked,
    // and without a settings directory the answer can't be kept.
    CHECK_FALSE(firstStartDue(false, false, true, Status::Corrupt));
    CHECK_FALSE(firstStartDue(false, false, true, Status::Unreadable));
    CHECK_FALSE(firstStartDue(false, false, true, std::nullopt));
}

TEST_CASE("hvsc view: a folder's normal form has no separator at its end")
{
    test::TempDir dir("flipsid-hvsc-view");
    const fs::path collection = dir / "C64Music";
    const std::string plain = hvscCollectionText(utf8(collection));
    CHECK(hvscCollectionText(utf8(collection) + "/") == plain);
    CHECK(plain.back() != '/');
    CHECK(hvscCollectionPath(plain).filename() == "C64Music");
    CHECK(hvscCollectionPath({}).empty());
    CHECK(hvscCollectionText({}).empty());
}

TEST_CASE("hvsc view: a typed folder has to be a whole path; ~ is the home folder")
{
    // Whatever folder the app was started from, "C64Music" isn't meant to be in it.
    CHECK(hvscCollectionPath("C64Music").empty());
    CHECK(hvscCollectionPath("./C64Music").empty());
    CHECK(hvscCollectionText("music/C64Music").empty());
    // The settings' own folder is the library's, which takes such a path from there.
    CHECK(hvscSettingsFolder("C64Music") == fs::absolute("C64Music").lexically_normal());
    CHECK(hvscSettingsFolder({}).empty());

    ui::PathStatus status = existingFolderStatus("C64Music");
    CHECK(status.problem);
    CHECK(status.text == wholePathProblem);
    status = downloadStatus("C64Music", std::nullopt);
    CHECK(status.problem);
    CHECK(status.text == wholePathProblem);

#ifndef _WIN32
    const char* home = std::getenv("HOME");
    if (home == nullptr || *home == '\0' || !fs::path(home).is_absolute()) {
        MESSAGE("no HOME here, skipping");
        return;
    }
    const fs::path there = (fs::path(home) / "flipsid-no-such-folder" / "C64Music").lexically_normal();
    CHECK(hvscCollectionPath("~/flipsid-no-such-folder/C64Music") == there);
    CHECK(hvscCollectionPath("~") == fs::path(home).lexically_normal());
    // Only at the start, and only the user's own.
    CHECK(hvscCollectionPath("~other/C64Music").empty());
    // The field's line says where that is: the typed text doesn't.
    status = downloadStatus("~/flipsid-no-such-folder/C64Music", std::nullopt);
    CHECK(status.text.starts_with("That is " + utf8(there) + "."));
    CHECK(downloadStatus(utf8(there), std::nullopt).text.find("That is") == std::string::npos);
    status = existingFolderStatus("~");
    CHECK_FALSE(status.problem);
    CHECK(status.text.starts_with("That is " + utf8(fs::path(home).lexically_normal()) + "."));
#endif
}

TEST_CASE("hvsc view: a download goes into the settings directory, on Windows beside the cache")
{
    test::TempDir dir("flipsid-hvsc-view");
    const std::string pref = utf8(dir.path()) + "/";
    CHECK(fileio::pathFromUtf8(defaultHvscFolder(pref)) == dir / "C64Music");
    const std::string local = utf8(dir / "Local" / "flipSID");
    CHECK(fileio::pathFromUtf8(defaultHvscFolder(pref, local)) == dir / "Local" / "flipSID" / "C64Music");
    CHECK(defaultHvscFolder({}).empty());
}

TEST_CASE("hvsc view: the facts of an HVSC, a plain folder and a missing one")
{
    test::TempDir dir("flipsid-hvsc-view");
    const fs::path hvsc = makeHvsc(dir / "C64Music", 85);

    const HvscFacts facts = hvscFactsAt(utf8(hvsc) + "/");
    CHECK(facts.collection == utf8(hvsc) + "/"); // as the settings have it
    CHECK(facts.isHvsc);
    CHECK(facts.installed == 85);
    CHECK(facts.ownEntries == std::vector<std::string>{"Liked Songs1.m3u", "custom/"});
    CHECK(facts.freeBytes.has_value());

    // HVSC's documents without the file that names the release.
    fs::remove(hvsc / "DOCUMENTS" / "hv_sids.txt");
    const HvscFacts unnamed = hvscFactsAt(utf8(hvsc));
    CHECK(unnamed.isHvsc);
    CHECK_FALSE(unnamed.installed.has_value());

    writeFile(dir / "sids" / "tune.sid", "PSID");
    const HvscFacts plain = hvscFactsAt(utf8(dir / "sids"));
    CHECK_FALSE(plain.isHvsc);
    CHECK_FALSE(plain.installed.has_value());
    CHECK(plain.ownEntries.empty()); // nothing is HVSC's there, so nothing is said to be kept

    // A folder of that name which isn't the update's own is in its way (hvsc/update.h).
    CHECK(facts.obstacle.empty());
    writeFile(dir / "C64Music.new" / "by-hand.txt", "x");
    const HvscFacts blocked = hvscFactsAt(utf8(hvsc));
    CHECK(blocked.obstacle.find("C64Music.new") != std::string::npos);
    CHECK(blocked.obstacle.back() == '.');
    fs::remove_all(dir / "C64Music.new");

    const HvscFacts missing = hvscFactsAt(utf8(dir / "nowhere"));
    CHECK_FALSE(missing.isHvsc);
    CHECK(missing.missing);
    CHECK_FALSE(hvscFactsAt(utf8(dir / "sids")).missing);
    CHECK(hvscFactsAt({}) == HvscFacts());
}

TEST_CASE("hvsc view: a folder of SIDs without HVSC's documents is a warning, not a problem")
{
    test::TempDir dir("flipsid-hvsc-view");
    const fs::path hvsc = makeHvsc(dir / "C64Music", 85);
    writeFile(dir / "sids" / "tune.sid", "PSID");

    const ui::PathStatus good = existingFolderStatus(utf8(hvsc));
    CHECK(good.text.empty());
    CHECK_FALSE(good.problem);
    CHECK_FALSE(good.warning);

    const ui::PathStatus plain = existingFolderStatus(utf8(dir / "sids"));
    CHECK(plain.text == ui::plainSidFolderWarning);
    CHECK(plain.warning);
    CHECK_FALSE(plain.problem); // it can be used

    const ui::PathStatus missing = existingFolderStatus(utf8(dir / "nowhere"));
    CHECK(missing.problem);
    CHECK(missing.text == "Not found");
    // A file isn't a folder; nothing typed says nothing.
    CHECK(existingFolderStatus(utf8(dir / "sids" / "tune.sid")).problem);
    CHECK(existingFolderStatus({}).text.empty());
}

TEST_CASE("hvsc view: Settings' HVSC folder says which release it is")
{
    test::TempDir dir("flipsid-hvsc-view");
    const fs::path hvsc = makeHvsc(dir / "C64Music", 85);

    SettingsHvscCheck check = settingsHvscCheck(utf8(hvsc));
    CHECK(check.release == "HVSC #85");
    CHECK(check.status.text == "HVSC with Songlengths.md5 (no STIL.txt)");
    CHECK_FALSE(check.status.problem);
    CHECK_FALSE(check.status.warning);

    writeFile(hvsc / "DOCUMENTS" / "STIL.txt", "#\n");
    fs::remove(hvsc / "DOCUMENTS" / "hv_sids.txt");
    check = settingsHvscCheck(utf8(hvsc));
    CHECK(check.release == "HVSC, release unknown");
    CHECK(check.status.text == "HVSC with Songlengths.md5 and STIL.txt");

    writeFile(dir / "sids" / "tune.sid", "PSID");
    check = settingsHvscCheck(utf8(dir / "sids"));
    CHECK(check.release == "Not an HVSC collection");
    CHECK(check.status.warning);
    CHECK_FALSE(check.status.problem);
    CHECK(check.status.text == ui::plainSidFolderWarning);

    check = settingsHvscCheck(utf8(dir / "nowhere"));
    CHECK(check.status.problem);
    CHECK(check.release.empty());
    // No folder: nothing to say, and the line offers the download.
    check = settingsHvscCheck({});
    CHECK(check.status.text.empty());
    CHECK(check.release.empty());
}

TEST_CASE("hvsc view: a release before #68 is refused, in Settings and in the question")
{
    test::TempDir dir("flipsid-hvsc-view");
    const fs::path old = dir / "old";
    writeFile(old / "DOCUMENTS" / "hv_sids.txt", "Release 60\n");
    writeFile(old / "DOCUMENTS" / "Songlengths.txt", "; the old hash\n");
    SettingsHvscCheck check = settingsHvscCheck(utf8(old));
    CHECK(check.status.problem);
    CHECK(check.status.text == ui::hvscTooOldText(60, hvsc::minSupportedRelease));
    CHECK(check.release == "HVSC #60, too old");
    const ui::PathStatus existing = existingFolderStatus(utf8(old));
    CHECK(existing.problem);
    CHECK(existing.text == check.status.text);
    // The facts still say what it is: the window shows the release and the update.
    const HvscFacts facts = hvscFactsAt(utf8(old));
    CHECK(facts.isHvsc);
    CHECK(facts.installed == 60);
    // #68 itself is taken (its Songlengths.md5 is what is read).
    const fs::path ok = dir / "ok";
    writeFile(ok / "DOCUMENTS" / "hv_sids.txt", "Release 68\n");
    writeFile(ok / "DOCUMENTS" / "Songlengths.md5", "[Database]\n");
    CHECK_FALSE(settingsHvscCheck(utf8(ok)).status.problem);
    CHECK(settingsHvscCheck(utf8(ok)).release == "HVSC #68");
    // The view carries the floor and the tested release for the window's age line.
    Settings settings;
    settings.hvscPath = utf8(old);
    HvscViewInput input;
    input.settings = &settings;
    input.facts = facts;
    const ui::HvscView view = hvscView(input);
    CHECK(view.minRelease == hvsc::minSupportedRelease);
    CHECK(view.testedRelease == hvsc::testedRelease);
    CHECK(ui::hvscAgeText(view).problem);
}

TEST_CASE("hvsc view: the documents alone: where they go, their folder of SIDs, and their result")
{
    test::TempDir dir("flipsid-hvsc-view");
    const std::string folder = hvscDocumentsFolder(utf8(dir.path()) + "/");
    CHECK(folder == utf8(dir / "hvsc-documents"));
    CHECK(hvscDocumentsFolder({}).empty());
    CHECK(hvscDocumentsSonglengths(folder) == utf8(dir / "hvsc-documents" / "Songlengths.md5"));
    CHECK(hvscDocumentsStil(folder) == utf8(dir / "hvsc-documents" / "STIL.txt"));
    Settings settings;
    CHECK_FALSE(usesHvscDocuments(settings, folder));
    settings.songlengthsPath = hvscDocumentsSonglengths(folder);
    CHECK(usesHvscDocuments(settings, folder));
    CHECK_FALSE(usesHvscDocuments(settings, {}));

    // The optional folder of SIDs: empty is fine, a folder is fine, the rest isn't.
    CHECK(sidFolderStatus({}).text.empty());
    CHECK_FALSE(sidFolderStatus({}).problem);
    CHECK(sidFolderStatus("sids").problem); // not a whole path
    CHECK(sidFolderStatus(utf8(dir / "nowhere")).problem);
    writeFile(dir / "sids" / "tune.sid", "PSID");
    const ui::PathStatus sids = sidFolderStatus(utf8(dir / "sids"));
    CHECK_FALSE(sids.problem);
    CHECK_FALSE(sids.warning);
    CHECK(sids.text.empty());
    writeFile(dir / "hvsc" / "DOCUMENTS" / "Songlengths.md5", "[Database]\n");
    CHECK(sidFolderStatus(utf8(dir / "hvsc")).text ==
          "An HVSC: the downloaded song lengths and tune info are read instead of its own.");

    // The result's texts, and the view's note; a later documents job's result is the one
    // shown, over an update's.
    hvsc::DocumentsResult result;
    result.release = 85;
    result.bytes = 8'962'918;
    CHECK(hvscDocumentsResultText(result) == "HVSC #85's song lengths and tune info are installed (9.0 MB).");
    result.error = hvsc::DownloadError::Network;
    result.message = "no route to host";
    CHECK(hvscDocumentsResultText(result) ==
          "The download of the song lengths and tune info failed: no route to host.");
    result.error = hvsc::DownloadError::Cancelled;
    CHECK(hvscDocumentsResultText(result).starts_with("Cancelled."));
    result = {};
    result.release = 85;
    result.bytes = 8'962'918;
    HvscViewInput input;
    input.settings = &settings;
    input.documentsFolder = folder;
    input.documentsRelease = 85;
    input.updater.lastUpdate = hvsc::UpdateResult{};
    input.updater.lastUpdateRelease = 84;
    input.updater.lastDocuments = result;
    input.updater.lastDocumentsFolder = fileio::pathFromUtf8(folder);
    input.updater.lastResult = hvsc::Updater::Job::Documents;
    ui::HvscView view = hvscView(input);
    CHECK(view.documentsFolder == folder);
    CHECK(view.documentsRelease == 85);
    CHECK(view.resultOk == true);
    CHECK(view.resultText == "HVSC #85's song lengths and tune info are installed (9.0 MB).");
    CHECK(view.noteText == "They are in " + folder + ", as Settings' Song lengths and STIL.");
    CHECK(ui::hvscInstalledText(view) == "HVSC #85's song lengths and tune info, no collection");
    // While the documents download runs, the job is theirs.
    input.updater.state = hvsc::Updater::State::Updating;
    input.updater.job = hvsc::Updater::Job::Documents;
    view = hvscView(input);
    CHECK(view.state == ui::HvscView::State::Downloading);
    CHECK(view.documentsJob);
    CHECK_FALSE(view.resultOk); // not beside the try that runs
}

TEST_CASE("hvsc view: the download folder is told its free space, and what can't be one")
{
    test::TempDir dir("flipsid-hvsc-view");

    // A folder that isn't there yet is fine: it is made.
    const ui::PathStatus fresh = downloadStatus(utf8(dir / "new" / "C64Music"), std::nullopt);
    CHECK_FALSE(fresh.problem);
    CHECK(fresh.text.find("available there.") != std::string::npos);
    CHECK(fresh.text.find("isn't empty") == std::string::npos);

    CHECK(fresh.text.find("10.0 GB available there.") != std::string::npos);

    // More than the disk has: the archive's size decides, and the text names both.
    const ui::PathStatus tight = downloadStatus(utf8(dir / "C64Music"), std::uint64_t(1) << 60);
    CHECK(tight.problem);
    CHECK(tight.text.find("Not enough free space there") != std::string::npos);
    CHECK(tight.text.find("about") == std::string::npos); // the size is known
    // Too little for the usual release, whose size is a guess until it was asked.
    const ui::PathStatus small = downloadStatus(utf8(dir / "C64Music"), std::nullopt, tightDisk);
    CHECK(small.problem);
    CHECK(small.text == "Not enough free space there: 100 MB available, about 543 MB needed");
    // A disk that doesn't say: no figure, and no refusal.
    const ui::PathStatus unknown = downloadStatus(utf8(dir / "new" / "C64Music"), std::nullopt, unknownDisk);
    CHECK_FALSE(unknown.problem);
    CHECK(unknown.text.find("available") == std::string::npos);
    // The machine's own disk, by default: it answers, whatever it has.
    const ui::PathStatus real = downloadFolderStatus(utf8(dir / "new" / "C64Music"), std::nullopt);
    CHECK(real.text.find("available") != std::string::npos);

    writeFile(dir / "file.txt", "x");
    CHECK(downloadStatus(utf8(dir / "file.txt"), std::nullopt).problem);
    CHECK(downloadStatus(utf8(dir.path().root_path()), std::nullopt).problem);
    CHECK(downloadStatus({}, std::nullopt).text.empty());

    // What is there is said before files appear in it.
    writeFile(dir / "stuff" / "notes.txt", "x");
    const ui::PathStatus used = downloadStatus(utf8(dir / "stuff"), std::nullopt);
    CHECK_FALSE(used.problem);
    CHECK(used.text.find("isn't empty") != std::string::npos);
    const fs::path hvsc = makeHvsc(dir / "C64Music", 84);
    const ui::PathStatus over = downloadStatus(utf8(hvsc), std::nullopt);
    CHECK_FALSE(over.problem);
    CHECK(over.text.find("An HVSC is there already") != std::string::npos);
}

TEST_CASE("hvsc view: no download where it would delete the user's own things")
{
    test::TempDir dir("flipsid-hvsc-view");
    // A folder that isn't an HVSC, with a folder under one of HVSC's names: the release
    // would take its place, with everything inside.
    writeFile(dir / "stuff" / "notes.txt", "x");
    writeFile(dir / "stuff" / "DOCUMENTS" / "letter.txt", "mine");
    ui::PathStatus status = downloadStatus(utf8(dir / "stuff"), std::nullopt);
    CHECK(status.problem); // the button stays off
    CHECK(status.text.starts_with("DOCUMENTS/ in "));
    CHECK(status.text.find("would be replaced") != std::string::npos);
    // Spelled as people do, on a volume that takes it for the same name.
    writeFile(dir / "music" / "Demos" / "mine.txt", "x");
    std::error_code ec;
    status = downloadStatus(utf8(dir / "music"), std::nullopt);
    if (fs::exists(dir / "music" / "DEMOS", ec)) {
        CHECK(status.problem);
        CHECK(status.text.starts_with("Demos/ in "));
    } else {
        CHECK_FALSE(status.problem);
    }

    // A folder beside it that the update would empty and remove, and that isn't its own.
    writeFile(dir / "C64Music.download" / "my-files.zip", "x");
    status = downloadStatus(utf8(dir / "C64Music"), std::nullopt);
    CHECK(status.problem);
    CHECK(status.text.find("C64Music.download") != std::string::npos);
    CHECK(status.text.find("in the way") != std::string::npos);
    fs::remove_all(dir / "C64Music.download");
    CHECK_FALSE(downloadStatus(utf8(dir / "C64Music"), std::nullopt).problem);
}

TEST_CASE("hvsc view: what a finished job leaves in the settings")
{
    using Job = hvsc::Updater::Job;
    Settings settings;
    hvsc::Updater::Snapshot job;
    job.finished = 1;

    // A check that got an answer is stamped; one that failed or was cancelled isn't.
    job.lastJob = Job::Check;
    job.checked = true;
    job.lastCheck = hvsc::ReleaseCheck{std::nullopt, "nothing listening"};
    CHECK_FALSE(stampHvscCheck(settings, job, 1'791'800'000));
    CHECK(settings.hvsc.lastCheck == 0);
    job.lastCheck = hvsc::ReleaseCheck{86, {}};
    job.checked = false; // an older answer, not this job's
    CHECK_FALSE(stampHvscCheck(settings, job, 1'791'800'000));
    job.checked = true;
    CHECK(stampHvscCheck(settings, job, 1'791'800'000));
    CHECK(settings.hvsc.lastCheck == 1'791'800'000);
    CHECK(settings.hvsc.latestSeen == 86);
    CHECK(hvscFolderToAdopt(settings, job, {}).empty()); // a check installs nothing

    // The first start's download: no folder was set, the release is in place (also when
    // the app quit while it was being put there), so it is the collection.
    test::TempDir dir("flipsid-hvsc-view");
    const std::string downloaded = hvscCollectionText(utf8(dir / "C64Music"));
    job.lastJob = Job::Update;
    job.lastUpdate = hvsc::UpdateResult{};
    job.lastUpdateCollection = hvscCollectionPath(downloaded);
    job.lastUpdateRelease = 86;
    CHECK(hvscFolderToAdopt(settings, job, {}) == downloaded);
    // Not one that failed or was cancelled.
    job.lastUpdate->error = hvsc::UpdateError::Cancelled;
    CHECK(hvscFolderToAdopt(settings, job, {}).empty());
    job.lastUpdate->error = hvsc::UpdateError::None;
    // An update in place changes no folder, however the settings spell it.
    settings.hvscPath = downloaded + "/";
    CHECK(hvscFolderToAdopt(settings, job, settings.hvscPath).empty());
    // A folder the user chose while it downloaded stays theirs.
    settings.hvscPath = utf8(dir / "my-sids");
    CHECK(hvscFolderToAdopt(settings, job, {}).empty());
    // ... and the window says where the download is.
    HvscViewInput input;
    input.settings = &settings;
    input.updater = job;
    CHECK(hvscView(input).noteText.find("It is in " + downloaded + ", which isn't the HVSC folder") == 0);
    settings.hvscPath = downloaded;
    CHECK(hvscView(input).noteText.empty());
}

TEST_CASE("hvsc view: the last check's time, and how an update ended")
{
    CHECK(hvscLastCheckText(0).empty());
    CHECK(hvscLastCheckText(-5).empty());
    // Local time, so only its shape is the same everywhere: "Last checked 2026-10-12 14:03".
    const std::string text = hvscLastCheckText(1'791'800'000);
    CHECK(text.starts_with("Last checked 20"));
    CHECK(text.size() == std::string("Last checked 2026-10-12 14:03").size());

    hvsc::UpdateResult result;
    result.files = 61'324;
    CHECK(hvscResultText(result, 85) == "HVSC #85 is installed: 61,324 files.");

    result.error = hvsc::UpdateError::Cancelled;
    result.message = "cancelled";
    CHECK(hvscResultText(result, 85).starts_with("Cancelled."));

    result.error = hvsc::UpdateError::Space;
    result.needed = 542'519'714;
    result.available = 100'000'000;
    CHECK(hvscResultText(result, 85) ==
          "Not enough free disk space for HVSC #85: 543 MB needed, 100 MB available.");

    result.error = hvsc::UpdateError::Download;
    result.message = "the download ended early";
    CHECK(hvscResultText(result, 85) == "The download failed: the download ended early.");
    // An update that wasn't told the release, and couldn't ask.
    CHECK(hvscResultText(result, 0) == "The HVSC server didn't answer: the download ended early.");

    result.error = hvsc::UpdateError::Folder;
    result.message = "/music/C64Music.new is in the way";
    CHECK(hvscResultText(result, 85) == "HVSC #85 can't go there: /music/C64Music.new is in the way.");

    result.error = hvsc::UpdateError::Verify;
    result.message = "what was downloaded isn't HVSC #85 (it says 84).";
    CHECK(hvscResultText(result, 85) == "The download was dropped: what was downloaded isn't HVSC #85 (it says 84).");
}

TEST_CASE("hvsc view: an installed HVSC with a newer release out")
{
    test::TempDir dir("flipsid-hvsc-view");
    const fs::path hvsc = makeHvsc(dir / "C64Music", 85);
    Settings settings = settingsFor(hvsc);
    settings.hvsc.latestSeen = 86; // from a check in an earlier run
    settings.hvsc.lastCheck = 1'791'800'000;
    settings.hvsc.checkReleases = true;

    HvscViewInput input;
    input.settings = &settings;
    input.facts = hvscFactsAt(settings.hvscPath);
    input.defaultDownloadFolder = "/somewhere/C64Music";
    const HvscView view = hvscView(input);

    CHECK(view.collection == settings.hvscPath);
    CHECK(view.installed == 85);
    CHECK(view.isHvsc);
    CHECK(view.latest == 86);
    CHECK(view.checkReleases);
    CHECK(view.lastCheckText.starts_with("Last checked "));
    CHECK(view.ownEntries == std::vector<std::string>{"Liked Songs1.m3u", "custom/"});
    CHECK(view.state == HvscView::State::Idle);
    CHECK_FALSE(view.resultOk.has_value());
    CHECK(view.defaultDownloadFolder == "/somewhere/C64Music");
    // Nobody asked for the size in this run: the window says "about".
    CHECK_FALSE(view.archiveBytes.has_value());
    CHECK_FALSE(view.neededBytes.has_value());
    // What the status bar and the window make of it.
    CHECK(ui::hvscStatusItem(view).text == "HVSC #86 is available");
    CHECK(ui::hvscUpdateLabel(view) == "Update to #86");
    CHECK(ui::hvscCheckText(view).text == "HVSC #86 is available");
}

TEST_CASE("hvsc view: facts about another folder than the settings' aren't shown")
{
    test::TempDir dir("flipsid-hvsc-view");
    const fs::path hvsc = makeHvsc(dir / "C64Music", 85);
    Settings settings = settingsFor(dir / "elsewhere");
    settings.hvsc.latestSeen = 86;

    HvscViewInput input;
    input.settings = &settings;
    input.facts = hvscFactsAt(utf8(hvsc)); // the probe of the folder before
    const HvscView view = hvscView(input);
    CHECK_FALSE(view.installed.has_value());
    CHECK_FALSE(view.isHvsc);
    CHECK(view.ownEntries.empty());
    CHECK(ui::hvscStatusItem(view).text.empty()); // nothing installed is older than #86
    // Nobody has looked at the settings' folder yet, which isn't "not an HVSC": the
    // window waits (at startup too, with no facts at all).
    CHECK(view.factsPending);
    CHECK(ui::hvscInstalledText(view) == "Looking at the folder\xE2\x80\xA6");
    input.facts = {};
    CHECK(hvscView(input).factsPending);
    input.facts = hvscFactsAt(settings.hvscPath); // looked at: a folder that isn't there
    CHECK_FALSE(hvscView(input).factsPending);
    CHECK(hvscView(input).collectionMissing);
    CHECK(ui::hvscInstalledText(hvscView(input)) == "The collection's folder isn't there");

    // No collection at all: the window offers the download.
    Settings none;
    input.settings = &none;
    input.facts = {};
    const HvscView empty = hvscView(input);
    CHECK(empty.collection.empty());
    CHECK_FALSE(empty.factsPending); // nothing to look at
    CHECK(ui::hvscInstalledText(empty) == "Not installed yet");
    CHECK(ui::hvscUpdateLabel(empty) == "Download HVSC (about 85 MB)");
    // Without settings (the self-test) there is nothing to show.
    CHECK(hvscView({}).collection.empty());
}

TEST_CASE("hvsc view: the archive's size and the space it needs")
{
    Settings settings;
    settings.hvscPath = "/music/C64Music";
    settings.hvsc.latestSeen = 85;

    HvscViewInput input;
    input.settings = &settings;
    input.facts.collection = settings.hvscPath;
    input.facts.isHvsc = true;
    input.facts.installed = 85;
    input.facts.freeBytes = 600'000'000;
    input.updater.lastCheck = hvsc::ReleaseCheck{85, {}};
    input.updater.archiveBytes = 84'827'547;

    HvscView view = hvscView(input);
    CHECK(view.archiveBytes == 84'827'547);
    CHECK(view.neededBytes == hvsc::requiredFreeBytes(84'827'547));
    CHECK(view.freeBytes == 600'000'000);
    CHECK_FALSE(view.spaceShort);
    CHECK(view.updateProblem.empty());
    CHECK_FALSE(view.asked);
    // What stands in the update's way, and whether the question was answered before.
    input.facts.obstacle = "/music/C64Music.new is in the way.";
    settings.hvsc.asked = true;
    CHECK(hvscView(input).updateProblem == input.facts.obstacle);
    CHECK(hvscView(input).asked);
    input.facts.obstacle.clear();
    CHECK(ui::hvscUpdateLabel(view) == "Install #85 again");

    input.facts.freeBytes = 500'000'000;
    CHECK(hvscView(input).spaceShort);

    // The size is another release's than the one the button installs: not said.
    input.updater.lastCheck = hvsc::ReleaseCheck{84, {}};
    view = hvscView(input);
    CHECK_FALSE(view.archiveBytes.has_value());
    CHECK_FALSE(view.neededBytes.has_value());
    // Without a size, HVSC #85's decides whether there is room.
    CHECK(view.spaceShort);
    input.facts.freeBytes = 600'000'000;
    CHECK_FALSE(hvscView(input).spaceShort);

    // A failed check the user asked for shows; the release seen before stays.
    input.checkMessage = "The HVSC server didn't answer: nothing listening.";
    view = hvscView(input);
    CHECK(view.checkMessage == input.checkMessage);
    CHECK(view.latest == 85);
    CHECK(ui::hvscCheckText(view).problem);
}

TEST_CASE("hvsc view: a running job's state, phase and progress")
{
    Settings settings;
    HvscViewInput input;
    input.settings = &settings;
    using State = hvsc::Updater::State;

    input.updater.state = State::Checking;
    input.updater.job = hvsc::Updater::Job::Check;
    CHECK(hvscView(input).state == HvscView::State::Checking);
    // An update that asks which release is the latest is an update: progress and Cancel.
    input.updater.job = hvsc::Updater::Job::Update;
    HvscView starting = hvscView(input);
    CHECK(starting.state == HvscView::State::Starting);
    CHECK(ui::hvscProgress(starting).phase == "Looking for the latest release\xE2\x80\xA6");
    CHECK(ui::hvscStatusItem(starting).text == "HVSC: starting");
    CHECK(ui::hvscCheckText(starting).text.empty()); // not the check line's "Checking..."
    // The try before it failed: beside this one that would read as its own failure.
    hvsc::UpdateResult failed;
    failed.error = hvsc::UpdateError::Download;
    failed.message = "nothing listening";
    input.updater.lastUpdate = failed;
    CHECK_FALSE(hvscView(input).resultOk.has_value());
    input.updater.job = hvsc::Updater::Job::Check; // a check leaves it on the screen
    CHECK(hvscView(input).resultOk == false);
    input.updater.lastUpdate.reset();
    input.updater.job = hvsc::Updater::Job::Update;

    input.updater.state = State::Updating;
    input.updater.release = 85;
    input.updater.phase = hvsc::UpdatePhase::Downloading;
    input.updater.done = 31'200'000;
    input.updater.total = 84'800'000;
    HvscView view = hvscView(input);
    CHECK(view.state == HvscView::State::Downloading);
    CHECK(view.jobRelease == 85);
    CHECK(view.done == 31'200'000);
    CHECK(view.total == 84'800'000);
    CHECK(ui::hvscProgress(view).bar == "31.2 of 84.8 MB");
    CHECK(ui::hvscStatusItem(view).text == "HVSC #85: 37 %");

    input.updater.phase = hvsc::UpdatePhase::Unpacking;
    input.updater.files = 12'340;
    view = hvscView(input);
    CHECK(view.state == HvscView::State::Unpacking);
    CHECK(ui::hvscProgress(view).bar == "12,340 files unpacked");

    input.updater.phase = hvsc::UpdatePhase::Installing;
    CHECK(hvscView(input).state == HvscView::State::Installing);

    input.updater.state = State::Cancelling;
    CHECK(hvscView(input).state == HvscView::State::Cancelling);

    // After the job the updater keeps its last numbers; the idle view doesn't show them.
    input.updater.state = State::Idle;
    input.updater.job = hvsc::Updater::Job::None;
    input.updater.release = 0;
    view = hvscView(input);
    CHECK(view.state == HvscView::State::Idle);
    CHECK(view.done == 0);
    CHECK(view.files == 0);
}

TEST_CASE("hvsc view: an update's result, with its lists and the settings' own files")
{
    Settings settings;
    settings.hvscPath = "/music/C64Music";
    HvscViewInput input;
    input.settings = &settings;

    hvsc::UpdateResult result;
    result.files = 61'324;
    result.plan.added = {"update/"};
    result.plan.replaced = {"DEMOS/", "DOCUMENTS/", "GAMES/", "MUSICIANS/", "readme.1st"};
    result.plan.kept = {"custom/"};
    input.updater.lastUpdate = result;
    input.updater.lastUpdateRelease = 86;
    input.updater.lastJob = hvsc::Updater::Job::Update;

    HvscView view = hvscView(input);
    CHECK(view.resultOk == true);
    CHECK(view.resultText == "HVSC #86 is installed: 61,324 files.");
    CHECK(view.added == result.plan.added);
    CHECK(view.replaced == result.plan.replaced);
    CHECK(view.kept == result.plan.kept);
    CHECK(view.noteText.empty());
    CHECK_FALSE(view.httpsNote);

    // Settings' own Songlengths.md5 and STIL.txt go before the collection's: say so.
    settings.songlengthsPath = "/music/Songlengths.md5";
    view = hvscView(input);
    CHECK(view.noteText.find("Song lengths still come from /music/Songlengths.md5.") != std::string::npos);
    CHECK(view.noteText.find("STIL") == std::string::npos);
    settings.stilPath = "/music/STIL.txt";
    view = hvscView(input);
    CHECK(view.noteText.find("STIL texts still come from /music/STIL.txt.") != std::string::npos);

    // A failure has no lists and no note, and the HTTPS case its own explanation.
    hvsc::UpdateResult failed;
    failed.error = hvsc::UpdateError::Download;
    failed.message = "the server now sends this download to HTTPS";
    failed.https = true;
    input.updater.lastUpdate = failed;
    view = hvscView(input);
    CHECK(view.resultOk == false);
    CHECK_FALSE(view.resultCancelled);
    CHECK(view.httpsNote);
    CHECK(view.resultText == "The download failed: the server now sends this download to HTTPS.");
    CHECK(view.kept.empty());
    CHECK(view.noteText.empty());

    // A cancel is the user's doing: said, but not as an error.
    hvsc::UpdateResult cancelled;
    cancelled.error = hvsc::UpdateError::Cancelled;
    input.updater.lastUpdate = cancelled;
    view = hvscView(input);
    CHECK(view.resultOk == false);
    CHECK(view.resultCancelled);
}

} // namespace
} // namespace flipsid
