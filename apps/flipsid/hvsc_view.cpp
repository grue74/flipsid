// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "hvsc_view.h"

#include <flipsid/common/file_io.h>
#include <flipsid/library/scanner.h>
#include <flipsid/ui/search_format.h> // countText

#include <cstdlib>
#include <ctime>
#include <exception>
#include <system_error>

namespace flipsid {
namespace {

namespace fs = std::filesystem;

fs::path pathOf(const std::string& utf8)
{
    try {
        return fileio::pathFromUtf8(utf8);
    } catch (const std::exception&) {
        return {};
    }
}

bool isFolder(const fs::path& path)
{
    std::error_code ec;
    return fs::is_directory(path, ec);
}

bool isFile(const fs::path& path)
{
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

// HVSC's documents are there: what Settings has always taken for an HVSC.
bool hasSonglengths(const fs::path& folder)
{
    return isFile(folder / "DOCUMENTS" / "Songlengths.md5");
}

// "~" and "~/Music" from the home folder; anything else as it is.
std::string withHome(const std::string& folder)
{
#ifndef _WIN32
    if (folder == "~" || folder.starts_with("~/")) {
        if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
            return home + folder.substr(1);
        }
    }
#endif
    return folder;
}

// Where a path that started with "~" leads, for the field's line: the typed text doesn't
// say it.
std::string homeNote(const std::string& folder, const fs::path& path)
{
    return withHome(folder) != folder ? "That is " + fileio::utf8FromPath(path) + "." : std::string();
}

std::string joined(const std::string& first, const std::string& second)
{
    return first.empty() || second.empty() ? first + second : first + " " + second;
}

std::string sentence(std::string text)
{
    if (!text.empty() && text.back() != '.') {
        text += '.';
    }
    return text;
}

} // namespace

bool firstStartDue(bool asked, bool configured, bool interactive,
                   std::optional<SettingsStore::Status> loaded)
{
    return !asked && !configured && interactive && loaded &&
           (*loaded == SettingsStore::Status::Loaded || *loaded == SettingsStore::Status::Missing);
}

fs::path hvscCollectionPath(const std::string& folder)
{
    const fs::path path = pathOf(withHome(folder));
    return path.is_absolute() ? library::normalCollectionRoot(path) : fs::path();
}

fs::path hvscSettingsFolder(const std::string& hvscPath)
{
    const fs::path path = pathOf(hvscPath);
    return path.empty() ? path : library::normalCollectionRoot(path);
}

std::string hvscCollectionText(const std::string& folder)
{
    return fileio::utf8FromPath(hvscCollectionPath(folder));
}

std::string defaultHvscFolder(const std::string& prefDir, const std::string& localData)
{
    const fs::path base = pathOf(localData.empty() ? prefDir : localData);
    return base.empty() ? std::string() : fileio::utf8FromPath((base / "C64Music").lexically_normal());
}

std::string hvscDocumentsFolder(const std::string& prefDir)
{
    const fs::path base = pathOf(prefDir);
    return base.empty() ? std::string() : fileio::utf8FromPath((base / "hvsc-documents").lexically_normal());
}

std::string hvscDocumentsSonglengths(const std::string& folder)
{
    return folder.empty() ? std::string() : fileio::utf8FromPath(pathOf(folder) / "Songlengths.md5");
}

std::string hvscDocumentsStil(const std::string& folder)
{
    return folder.empty() ? std::string() : fileio::utf8FromPath(pathOf(folder) / "STIL.txt");
}

bool usesHvscDocuments(const Settings& settings, const std::string& folder)
{
    return !folder.empty() && settings.songlengthsPath == hvscDocumentsSonglengths(folder);
}

HvscFacts hvscFactsAt(const std::string& collection)
{
    HvscFacts facts;
    facts.collection = collection;
    const fs::path folder = hvscSettingsFolder(collection);
    if (folder.empty()) {
        return facts;
    }
    if (!isFolder(folder)) {
        facts.missing = true;
        return facts;
    }
    facts.installed = hvsc::installedRelease(folder);
    facts.isHvsc = facts.installed.has_value() || hasSonglengths(folder);
    if (facts.isHvsc) {
        facts.ownEntries = hvsc::ownTopEntries(folder);
        facts.obstacle = sentence(hvsc::updateObstacle(folder));
    }
    facts.freeBytes = hvsc::freeBytesAt(folder);
    return facts;
}

namespace {

ui::PathStatus folderStatus(const fs::path& path)
{
    if (path.empty() || !isFolder(path)) {
        return {"Not found", true};
    }
    // Too old for its song lengths to be read: refused (DESIGN §8.1), with the update as
    // the way out.
    if (const std::optional<int> release = hvsc::installedRelease(path);
        release && *release < hvsc::minSupportedRelease) {
        return {ui::hvscTooOldText(*release, hvsc::minSupportedRelease), true};
    }
    if (!hasSonglengths(path)) {
        return {ui::plainSidFolderWarning, false, true};
    }
    return {};
}

} // namespace

ui::PathStatus existingFolderStatus(const std::string& folder)
{
    if (folder.empty()) {
        return {};
    }
    const fs::path path = hvscCollectionPath(folder);
    if (path.empty()) {
        return {wholePathProblem, true};
    }
    ui::PathStatus status = folderStatus(path);
    if (!status.problem) {
        status.text = joined(homeNote(folder, path), status.text);
    }
    return status;
}

ui::PathStatus sidFolderStatus(const std::string& folder)
{
    if (folder.empty()) {
        return {};
    }
    const fs::path path = hvscCollectionPath(folder);
    if (path.empty()) {
        return {wholePathProblem, true};
    }
    if (!isFolder(path)) {
        return {"Not found", true};
    }
    return {joined(homeNote(folder, path),
                   hasSonglengths(path) ? "An HVSC: the downloaded song lengths and tune info are read "
                                          "instead of its own."
                                        : std::string()),
            false};
}

SettingsHvscCheck settingsHvscCheck(const std::string& folder)
{
    SettingsHvscCheck check;
    if (folder.empty()) {
        return check;
    }
    const fs::path path = hvscSettingsFolder(folder);
    check.status = folderStatus(path);
    if (check.status.problem) {
        if (const std::optional<int> release = hvsc::installedRelease(path)) {
            check.release = "HVSC #" + std::to_string(*release) + ", too old";
        }
        return check;
    }
    if (check.status.warning) {
        check.release = "Not an HVSC collection";
        return check;
    }
    check.status.text = isFile(path / "DOCUMENTS" / "STIL.txt") ? "HVSC with Songlengths.md5 and STIL.txt"
                                                                : "HVSC with Songlengths.md5 (no STIL.txt)";
    const std::optional<int> release = hvsc::installedRelease(path);
    check.release = release ? "HVSC #" + std::to_string(*release) : std::string("HVSC, release unknown");
    return check;
}

ui::PathStatus downloadFolderStatus(const std::string& folder, std::optional<std::uint64_t> archiveBytes,
                                    FreeBytesProbe freeBytesAt)
{
    if (folder.empty()) {
        return {};
    }
    const fs::path path = hvscCollectionPath(folder);
    std::error_code ec;
    if (path.empty()) {
        return {wholePathProblem, true};
    }
    if (!path.has_filename()) {
        // A drive's root has no name to put ".download" after, and isn't a folder to fill.
        return {"A folder of its own is needed, not a whole disk", true};
    }
    const fs::file_status status = fs::status(path, ec);
    if (fs::exists(status) && !fs::is_directory(status)) {
        return {"That is a file, not a folder", true};
    }
    // What the engine would refuse, said before the click: things of the user's under
    // HVSC's names, which the release would replace; a folder in the update's way; a disk
    // of its own.
    if (std::string obstacle = hvsc::updateObstacle(path); !obstacle.empty()) {
        return {sentence(std::move(obstacle)), true};
    }
    const std::optional<std::uint64_t> free = freeBytesAt(path);
    const std::uint64_t needed = hvsc::requiredFreeBytes(archiveBytes.value_or(usualHvscArchiveBytes));
    if (free && *free < needed) {
        return {"Not enough free space there: " + ui::byteText(*free) + " available, " +
                    (archiveBytes ? "" : "about ") + ui::byteText(needed) + " needed",
                true};
    }
    std::string text = joined(homeNote(folder, path),
                              free ? ui::byteText(*free) + " available there." : std::string());
    if (hvsc::installedRelease(path) || hasSonglengths(path)) {
        text += (text.empty() ? "" : " ") +
                std::string("An HVSC is there already: the download replaces it, and keeps "
                            "what else is at its top.");
    } else if (fs::is_directory(status) && !fs::is_empty(path, ec) && !ec) {
        // The rule of an update holds for any folder: say it before files appear in one
        // the user has things in.
        text += (text.empty() ? "" : " ") +
                std::string("The folder isn't empty: HVSC's folders (DEMOS, GAMES, MUSICIANS, "
                            "DOCUMENTS, update) go in beside what is there.");
    }
    return {std::move(text), false};
}

std::string hvscLastCheckText(std::int64_t when)
{
    if (when <= 0) {
        return {};
    }
    const std::time_t time = static_cast<std::time_t>(when);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &time) != 0) {
        return {};
    }
#else
    if (localtime_r(&time, &local) == nullptr) {
        return {};
    }
#endif
    char text[48];
    if (std::strftime(text, sizeof(text), "Last checked %Y-%m-%d %H:%M", &local) == 0) {
        return {};
    }
    return text;
}

std::string hvscResultText(const hvsc::UpdateResult& result, int release)
{
    const std::string name = release > 0 ? "HVSC #" + std::to_string(release) : std::string("HVSC");
    switch (result.error) {
    case hvsc::UpdateError::None:
        return name + " is installed: " + ui::countText(result.files) + " files.";
    case hvsc::UpdateError::Cancelled:
        return "Cancelled. What was downloaded is kept, and the next try goes on from there.";
    case hvsc::UpdateError::Space:
        return "Not enough free disk space for " + name + ": " + ui::byteText(result.needed) +
               " needed, " + ui::byteText(result.available) + " available.";
    case hvsc::UpdateError::Download:
        // Without a release the source didn't even say which one it has.
        return sentence((release > 0 ? "The download failed: " : "The HVSC server didn't answer: ") +
                        result.message);
    case hvsc::UpdateError::Unpack:
        return sentence("Unpacking " + name + " failed: " + result.message);
    case hvsc::UpdateError::Verify:
        return sentence("The download was dropped: " + result.message);
    case hvsc::UpdateError::Install:
        return sentence("Installing " + name + " failed: " + result.message);
    case hvsc::UpdateError::Folder:
        return sentence(name + " can't go there: " + result.message);
    }
    return sentence(result.message);
}

std::string hvscDocumentsResultText(const hvsc::DocumentsResult& result)
{
    const std::string name = result.release ? "HVSC #" + std::to_string(*result.release) : std::string("HVSC");
    switch (result.error) {
    case hvsc::DownloadError::None:
        return name + "'s song lengths and tune info are installed (" + ui::byteText(result.bytes) + ").";
    case hvsc::DownloadError::Cancelled:
        return "Cancelled. What was downloaded is kept, and the next try goes on from there.";
    case hvsc::DownloadError::Write:
        return sentence("The song lengths and tune info couldn't be written: " + result.message);
    case hvsc::DownloadError::Url:
    case hvsc::DownloadError::Https:
    case hvsc::DownloadError::Network:
    case hvsc::DownloadError::Status:
        break;
    }
    return sentence("The download of the song lengths and tune info failed: " + result.message);
}

bool stampHvscCheck(Settings& settings, const hvsc::Updater::Snapshot& job, std::int64_t now)
{
    if (!job.checked || !job.lastCheck || !job.lastCheck->release) {
        return false;
    }
    settings.hvsc.lastCheck = now;
    settings.hvsc.latestSeen = *job.lastCheck->release;
    return true;
}

std::string hvscFolderToAdopt(const Settings& settings, const hvsc::Updater::Snapshot& job,
                              const std::string& pathAtStart)
{
    if (job.lastJob != hvsc::Updater::Job::Update || !job.lastUpdate || !job.lastUpdate->ok() ||
        settings.hvscPath != pathAtStart) {
        return {};
    }
    std::string folder = fileio::utf8FromPath(job.lastUpdateCollection);
    if (folder == fileio::utf8FromPath(hvscSettingsFolder(settings.hvscPath))) {
        return {};
    }
    return folder;
}

ui::HvscView hvscView(const HvscViewInput& input)
{
    ui::HvscView view;
    view.defaultDownloadFolder = input.defaultDownloadFolder;
    view.documentsFolder = input.documentsFolder;
    view.documentsRelease = input.documentsRelease;
    view.minRelease = hvsc::minSupportedRelease;
    view.testedRelease = hvsc::testedRelease;
    if (input.settings == nullptr) {
        return view;
    }
    const Settings& settings = *input.settings;
    const hvsc::Updater::Snapshot& updater = input.updater;

    view.collection = settings.hvscPath;
    // Facts about another folder than the settings have now are on their way out.
    const bool known = !settings.hvscPath.empty() && input.facts.collection == settings.hvscPath;
    if (known) {
        view.installed = input.facts.installed;
        view.isHvsc = input.facts.isHvsc;
        view.collectionMissing = input.facts.missing;
        view.ownEntries = input.facts.ownEntries;
        view.freeBytes = input.facts.freeBytes;
        view.updateProblem = input.facts.obstacle;
    }
    // Not "not an HVSC": nobody has looked yet. The probe of the folder is on its way.
    view.factsPending = !settings.hvscPath.empty() && !known;
    view.asked = settings.hvsc.asked;

    // The settings carry the release across restarts; every answer of the source is
    // stamped there, so they are this session's too.
    if (settings.hvsc.latestSeen > 0) {
        view.latest = settings.hvsc.latestSeen;
    }
    view.checkMessage = input.checkMessage;
    view.lastCheckText = hvscLastCheckText(settings.hvsc.lastCheck);
    view.checkReleases = settings.hvsc.checkReleases;

    // The size is the release's the source named last: not an older answer's.
    if (updater.archiveBytes && updater.lastCheck && updater.lastCheck->release &&
        view.latest == updater.lastCheck->release) {
        view.archiveBytes = updater.archiveBytes;
        view.neededBytes = hvsc::requiredFreeBytes(*updater.archiveBytes);
    }
    if (view.isHvsc && view.freeBytes) {
        view.spaceShort = *view.freeBytes < view.neededBytes.value_or(hvsc::requiredFreeBytes(usualHvscArchiveBytes));
    }

    using State = hvsc::Updater::State;
    switch (updater.state) {
    case State::Idle:
        break;
    case State::Checking:
        // An update that asks which release is the latest is an update, with Cancel.
        view.state = updater.job == hvsc::Updater::Job::Update ? ui::HvscView::State::Starting
                                                               : ui::HvscView::State::Checking;
        break;
    case State::Cancelling:
        view.state = ui::HvscView::State::Cancelling;
        break;
    case State::Updating:
        view.state = updater.phase == hvsc::UpdatePhase::Downloading ? ui::HvscView::State::Downloading
                     : updater.phase == hvsc::UpdatePhase::Unpacking ? ui::HvscView::State::Unpacking
                                                                     : ui::HvscView::State::Installing;
        break;
    }
    view.documentsJob = updater.state != State::Idle && updater.job == hvsc::Updater::Job::Documents;
    if (updater.state == State::Updating || updater.state == State::Cancelling) {
        view.done = updater.done;
        view.total = updater.total;
        view.files = updater.files;
    }
    view.jobRelease = updater.release;

    // The last documents download's end, the same way.
    if (updater.lastResult == hvsc::Updater::Job::Documents && updater.lastDocuments &&
        updater.job != hvsc::Updater::Job::Documents) {
        const hvsc::DocumentsResult& result = *updater.lastDocuments;
        view.resultOk = result.ok();
        view.resultCancelled = result.error == hvsc::DownloadError::Cancelled;
        view.resultText = hvscDocumentsResultText(result);
        view.httpsNote = result.https;
        if (result.ok()) {
            view.noteText = "They are in " + fileio::utf8FromPath(updater.lastDocumentsFolder) +
                            ", as Settings' Song lengths and STIL.";
        }
    }
    // The last update's end, until the next one starts: beside a try that runs, the
    // failure before it would read as this one's. A later documents download's end is
    // shown instead (above).
    if (updater.lastResult != hvsc::Updater::Job::Documents && updater.lastUpdate &&
        updater.job != hvsc::Updater::Job::Update) {
        const hvsc::UpdateResult& result = *updater.lastUpdate;
        view.resultOk = result.ok();
        view.resultCancelled = result.error == hvsc::UpdateError::Cancelled;
        view.resultText = hvscResultText(result, updater.lastUpdateRelease);
        view.httpsNote = result.https;
        if (result.ok()) {
            view.added = result.plan.added;
            view.replaced = result.plan.replaced;
            view.kept = result.plan.kept;
            // Settings' own files go before the collection's (DESIGN §4.5), so the new
            // release's aren't what is read.
            if (!settings.songlengthsPath.empty()) {
                view.noteText = "Song lengths still come from " + settings.songlengthsPath + ".";
            }
            if (!settings.stilPath.empty()) {
                view.noteText += (view.noteText.empty() ? "" : " ") +
                                 ("STIL texts still come from " + settings.stilPath + ".");
            }
            if (!view.noteText.empty()) {
                view.noteText += " Clear them in Settings to use the collection's own.";
            }
            // The HVSC folder was set to another one while this was downloaded: that one
            // stays (hvscFolderToAdopt()).
            if (const std::string where = fileio::utf8FromPath(updater.lastUpdateCollection);
                !where.empty() && where != fileio::utf8FromPath(hvscSettingsFolder(settings.hvscPath))) {
                view.noteText = joined("It is in " + where + ", which isn't the HVSC folder in Settings: "
                                       "choose it there to use it.",
                                       view.noteText);
            }
        }
    }
    return view;
}

} // namespace flipsid
