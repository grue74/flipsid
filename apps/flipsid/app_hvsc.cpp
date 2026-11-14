// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The app's side of HVSC's download and update (app.h, DESIGN §8.1): the updater and its
// one worker thread, the HVSC window and the first start's question, the release check
// at startup, and what a finished update does to the settings and the library.
// Everything here runs on the UI thread and returns at once, but for stopHvsc(), which
// waits for the job it cancels (with the window hidden). What is decided without a window
// is in hvsc_view.h.

#include "app.h"
#include "reveal.h"

#include <flipsid/common/file_io.h>
#include <flipsid/log/log.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <exception>
#include <mutex>
#include <string>
#include <utility>

namespace flipsid {
namespace {

using Clock = ui::FrameScheduler::Clock;

std::int64_t unixNow()
{
    return static_cast<std::int64_t>(std::time(nullptr));
}

// Windows: %LOCALAPPDATA%\flipSID, where the index cache is too (app_library.cpp's
// userCacheDir()), since the settings directory roams with the profile. Empty elsewhere:
// the download goes into the settings directory.
std::string localDataDir()
{
#if defined(_WIN32)
#ifndef NDEBUG
    // FLIPSID_PREF_DIR keeps a test run's download with its settings.
    if (const char* dir = SDL_getenv("FLIPSID_PREF_DIR"); dir != nullptr && *dir != '\0') {
        return {};
    }
#endif
    const char* local = SDL_getenv("LOCALAPPDATA"); // UTF-8
    return local != nullptr && *local != '\0' ? std::string(local) + "\\flipSID" : std::string();
#else
    return {};
#endif
}

std::size_t fieldOf(ui::HvscFolder which)
{
    return static_cast<std::size_t>(which);
}

const char* stateName(const hvsc::Updater::Snapshot& job)
{
    switch (job.state) {
    case hvsc::Updater::State::Idle:
        return "idle";
    case hvsc::Updater::State::Checking:
        return "checking";
    case hvsc::Updater::State::Cancelling:
        return "cancelling";
    case hvsc::Updater::State::Updating:
        return job.phase == hvsc::UpdatePhase::Downloading ? "downloading"
               : job.phase == hvsc::UpdatePhase::Unpacking ? "unpacking"
                                                           : "installing";
    }
    return "";
}

} // namespace

void App::loadHvsc(const std::string& prefDir)
{
    hvscDefaultFolder_ = defaultHvscFolder(prefDir, localDataDir());
    hvscDocumentsFolder_ = hvscDocumentsFolder(prefDir);
    readHvscDocuments();
    const bool configured = !settings_.hvscPath.empty() || !settings_.songlengthsPath.empty() ||
                            !settings_.stilPath.empty();
    hvscAskFirstStart_ = firstStartDue(settings_.hvsc.asked, configured, interactive_, settingsLoaded_);
    if (hvscAskFirstStart_) {
        logInfo("hvsc: no collection yet and never asked: asking where the SID files are");
    }
}

void App::startHvsc()
{
    if (hvscUpdater_) {
        return;
    }
    // onChange runs on the updater's thread; wake() is safe from any thread but the audio
    // ones.
    hvscUpdater_ = std::make_unique<hvsc::Updater>([this] { wake(); });
    // The check itself waits for the facts: only an installed HVSC has a release to be
    // newer than, and reading that off a dead network drive mustn't hold the start up.
    hvscStartupFacts_ = interactive_;
    hvscStartupCheck_ = interactive_ && settingsStore_ &&
                        hvsc::releaseCheckDue(settings_.hvsc.checkReleases, settings_.hvsc.lastCheck, unixNow());
    probeHvsc();
}

void App::stopHvsc()
{
    if (hvscUpdater_) {
        if (hvscUpdater_->busy()) {
            // A download's part stays for the next try; a release being put in place is
            // waited for (DESIGN §8.1).
            logInfo("hvsc: stopping the running job (%s) for the quit", stateName(hvscUpdater_->snapshot()));
            // The wait is on this thread, and a server's name that can't be found holds
            // it for as long as the system takes (http.h): the user quit, so there is no
            // window to sit frozen meanwhile.
            if (window_ != nullptr) {
                SDL_HideWindow(window_);
            }
        }
        hvscUpdater_->stop();
        // A job that ended since the loop's last look, or in this wait (a release that
        // was being put in place is in place now): what it leaves in the settings, which
        // are saved next. The library and the windows are on their way out.
        if (const hvsc::Updater::Snapshot job = hvscUpdater_->snapshot(); job.finished != hvscJobsSeen_) {
            hvscJobsSeen_ = job.finished;
            if (stampHvscCheck(settings_, job, unixNow())) {
                logInfo("hvsc: the source has #%d (heard at the quit)", settings_.hvsc.latestSeen);
            }
            if (std::string folder = hvscFolderToAdopt(settings_, job, hvscPathAtUpdate_); !folder.empty()) {
                logInfo("hvsc: #%d was installed in %s at the quit: it is the HVSC folder now",
                        job.lastUpdateRelease, folder.c_str());
                settings_.hvscPath = std::move(folder);
            }
        }
        hvscUpdater_.reset();
    }
    if (hvscProbe_) {
        // Not waited for: it may be reading a network drive that has gone away. It is
        // told to keep to itself and left to end by itself, with what it reads its own.
        {
            std::lock_guard lock(hvscProbe_->quiet);
            hvscProbe_->abandoned = true;
        }
        hvscProbe_->thread.detach();
        hvscProbe_.reset();
    }
    hvscAwake_.set(false, nullptr);
}

void App::probeHvsc()
{
    if (settings_.hvscPath.empty()) {
        // Nothing to read. A probe that still runs is about a folder that was cleared: its
        // facts are dropped by their folder's name.
        takeHvscFacts({});
        return;
    }
    if (hvscProbe_) {
        hvscProbeAgain_ = true;
        return;
    }
    hvscProbe_ = std::make_shared<HvscProbe>();
    // The thread holds the probe too: a quit doesn't wait for it (stopHvsc()), and from
    // then on (`abandoned`, under `quiet`) it touches neither the app nor the log.
    hvscProbe_->thread = std::thread([this, probe = hvscProbe_, collection = settings_.hvscPath] {
        HvscFacts facts;
        std::string failure;
        try {
            facts = hvscFactsAt(collection);
        } catch (const std::exception& e) {
            failure = e.what();
            facts = {};
            facts.collection = collection;
        }
        std::lock_guard lock(probe->quiet);
        if (probe->abandoned) {
            return;
        }
        if (!failure.empty()) {
            logWarn("hvsc: couldn't look at %s: %s", collection.c_str(), failure.c_str());
        }
        probe->facts = std::move(facts);
        probe->done.store(true, std::memory_order_release);
        wake();
    });
}

void App::takeHvscFacts(HvscFacts facts)
{
    const bool current = facts.collection == settings_.hvscPath;
    // Not for the free space alone, which is another number at every look.
    const bool news = facts.collection != hvscFacts_.collection || facts.missing != hvscFacts_.missing ||
                      facts.isHvsc != hvscFacts_.isHvsc ||
                      facts.installed != hvscFacts_.installed || facts.ownEntries != hvscFacts_.ownEntries;
    if (current && news) {
        if (facts.collection.empty()) {
            logInfo("hvsc: no collection folder is set");
        } else if (facts.installed) {
            logInfo("hvsc: %s is HVSC #%d, with %zu entries of the user's own at its top",
                    facts.collection.c_str(), *facts.installed, facts.ownEntries.size());
        } else {
            logInfo("hvsc: %s %s", facts.collection.c_str(),
                    facts.missing  ? "isn't there"
                    : facts.isHvsc ? "is an HVSC that doesn't say which release"
                                   : "is not an HVSC");
        }
    }
    scheduler_.requestFrame();
    if (!current) {
        return; // about a folder the settings have left; the next probe is on its way
    }
    hvscFacts_ = std::move(facts);
    if (!hvscFacts_.collection.empty() && std::ranges::find(hvscFolders_, hvscFacts_.collection) == hvscFolders_.end()) {
        hvscFolders_.push_back(hvscFacts_.collection);
    }
    if (!hvscFacts_.collection.empty() && !hvscFacts_.missing && hvscRebasedTo_ != hvscFacts_.collection) {
        hvscRebasedTo_ = hvscFacts_.collection;
        rebaseCollectionFiles(hvscFacts_.collection);
    }
    const bool tooOld = hvscFacts_.installed && *hvscFacts_.installed < hvsc::minSupportedRelease;
    if (std::exchange(hvscStartupFacts_, false) && (hvscFacts_.missing || tooOld)) {
        // At startup only: the Browser would say "0 tunes" and a problem, and this window
        // is where it's mended (another folder, or the download into this one). A release
        // too old to read is refused the same way, with the update as the way out.
        if (tooOld) {
            logWarn("hvsc: %s is HVSC #%d, before #%d, which flipSID needs; showing the HVSC window",
                    hvscFacts_.collection.c_str(), *hvscFacts_.installed, hvsc::minSupportedRelease);
        } else {
            logWarn("hvsc: the collection's folder %s isn't there; showing the HVSC window",
                    hvscFacts_.collection.c_str());
        }
        openHvscWindow();
    }
    if (!hvscStartupCheck_) {
        return;
    }
    hvscStartupCheck_ = false;
    // The documents alone have a release to be newer than too.
    const std::optional<int> have = hvscFacts_.installed ? hvscFacts_.installed : hvscDocumentsRelease_;
    if (!have || !hvscUpdater_) {
        return;
    }
    // Decision 8: at startup, at most weekly, 37 bytes. A failure is only logged
    // (hvscUserCheck_ is off whenever this one can start: every job's end clears it). A
    // check the user asked for meanwhile is the one that runs, and keeps its flag.
    if (hvscUpdater_->check(settings_.hvsc.source)) {
        logInfo("hvsc: checking for a new release (the weekly check; #%d is %s)", *have,
                hvscFacts_.installed ? "installed" : "the documents'");
    }
}

void App::updateHvsc()
{
    if (hvscProbe_ && hvscProbe_->done.load(std::memory_order_acquire)) {
        hvscProbe_->thread.join();
        HvscFacts facts = std::move(hvscProbe_->facts);
        hvscProbe_.reset();
        takeHvscFacts(std::move(facts));
        if (std::exchange(hvscProbeAgain_, false)) {
            probeHvsc();
        }
    }
    if (!hvscUpdater_) {
        return;
    }
    const hvsc::Updater::Snapshot job = hvscUpdater_->snapshot();
    const bool updating = job.state == hvsc::Updater::State::Updating ||
                          job.state == hvsc::Updater::State::Cancelling;
    // With the window hidden and nothing playing macOS would nap the unpacking.
    if (hvscAwake_.set(updating, "Updating HVSC")) {
        logInfo("hvsc: %s the hold against App Nap", updating ? "took" : "let go of");
    }
    const std::uint8_t state = static_cast<std::uint8_t>(static_cast<unsigned>(job.state) * 4 +
                                                         (updating ? static_cast<unsigned>(job.phase) : 0));
    if (state != hvscLoggedState_) {
        hvscLoggedState_ = state;
        if (job.state != hvsc::Updater::State::Idle) {
            logInfo("hvsc: %s%s", stateName(job),
                    job.release > 0 ? (" #" + std::to_string(job.release)).c_str() : "");
        }
        scheduler_.requestFrame();
    }
    // The frames that show its progress come from scheduleProgressFrames().
    if (job.finished != hvscJobsSeen_) {
        hvscJobsSeen_ = job.finished;
        takeHvscJob(job);
    }
}

void App::scheduleProgressFrames(Clock::time_point now)
{
    // Neither the updater nor the library's scan announces its megabytes and files, so
    // while either runs each frame asks for the next, at the rate a playing tune redraws
    // (the user, 2026-10-14). Asked for after the frame, as the player's are: asked for
    // before it, a frame that started just after the deadline took it, and the loop slept
    // until the next input, so the bars stood still for seconds (seen on Windows). A
    // hidden window draws no frames; the job's end still wakes the loop.
    const bool updating = hvscUpdater_ && hvscUpdater_->snapshot().state != hvsc::Updater::State::Idle;
    const bool scanning = library_ && libraryStatus_.activity != library::LibraryActivity::Idle;
    if (!updating && !scanning) {
        return;
    }
    const auto interval = std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(1)) /
                          std::max<std::uint32_t>(settings_.playingFps, 1);
    scheduler_.requestFrameAt(now + interval);
}

void App::takeHvscJob(const hvsc::Updater::Snapshot& job)
{
    scheduler_.requestFrame();
    const bool userCheck = std::exchange(hvscUserCheck_, false);
    if (job.checked && job.lastCheck) {
        // Only an answer is stamped: after a failure the next start tries again.
        if (stampHvscCheck(settings_, job, unixNow())) {
            hvscCheckMessage_.clear();
            settingsChanged();
            logInfo("hvsc: the source has #%d%s", *job.lastCheck->release,
                    job.archiveBytes ? (", " + ui::byteText(*job.archiveBytes)).c_str() : "");
        } else {
            logWarn("hvsc: the release check failed: %s", job.lastCheck->message.c_str());
            if (userCheck && job.lastJob == hvsc::Updater::Job::Check) {
                hvscCheckMessage_ = "The HVSC server didn't answer: " + job.lastCheck->message + ".";
            }
        }
    }
    // The free space and the archive's size aren't what the Download field was told.
    if (const std::string& draft = hvscDrafts_[fieldOf(ui::HvscFolder::Download)]; !draft.empty()) {
        checkHvscFolder({ui::HvscFolder::Download, draft});
    }
    if (job.lastJob == hvsc::Updater::Job::Documents && job.lastDocuments) {
        takeHvscDocuments(*job.lastDocuments, fileio::utf8FromPath(job.lastDocumentsFolder));
        return;
    }
    if (job.lastJob != hvsc::Updater::Job::Update || !job.lastUpdate) {
        return;
    }
    const hvsc::UpdateResult& result = *job.lastUpdate;
    const std::string collection = fileio::utf8FromPath(job.lastUpdateCollection);
    const std::string text = hvscResultText(result, job.lastUpdateRelease);
    if (!result.ok()) {
        if (result.error == hvsc::UpdateError::Cancelled) {
            logInfo("hvsc: the update of %s was cancelled", collection.c_str());
        } else {
            logError("hvsc: the update of %s failed: %s", collection.c_str(), text.c_str());
            if (!hvscWindow_.isOpen()) {
                showTimedNotice(text); // the window has it; without it the status bar does
            }
        }
        probeHvsc();
        return;
    }
    logInfo("hvsc: #%d is installed in %s: %llu files; %zu top entries added, %zu replaced, %zu kept",
            job.lastUpdateRelease, collection.c_str(), static_cast<unsigned long long>(result.files),
            result.plan.added.size(), result.plan.replaced.size(), result.plan.kept.size());
    const bool inPlace = fileio::utf8FromPath(hvscSettingsFolder(settings_.hvscPath)) == collection;
    std::string notice = text;
    if (const std::string folder = hvscFolderToAdopt(settings_, job, hvscPathAtUpdate_); !folder.empty()) {
        // A download into a folder of its own: only now is it the collection, so the
        // Browser never showed a folder that wasn't there yet. The library reads it as
        // any new folder.
        setHvscPath(folder);
    } else if (!inPlace) {
        // The HVSC folder was set to another one while this ran (the question again, or
        // Settings): the user's choice stays, and the window says where the download is.
        logInfo("hvsc: the HVSC folder was changed to \"%s\" meanwhile and stays; the download is in %s",
                settings_.hvscPath.c_str(), collection.c_str());
        notice += " It is in " + collection + ", which isn't the HVSC folder in Settings.";
    } else {
        // The same sources again would do nothing; a refresh finds the changed
        // hv_sids.txt and reads every file again.
        if (library_) {
            library_->refresh(false);
        }
        probeHvsc();
        if (settingsWindow_.isOpen()) {
            checkSettingsPaths();
        }
    }
    // Done: the window's job is over, and the status bar says so (user decision 2026-11-14).
    hvscWindow_.close();
    showTimedNotice(notice);
}

void App::takeHvscDocuments(const hvsc::DocumentsResult& result, const std::string& folder)
{
    const std::string text = hvscDocumentsResultText(result);
    const std::string sidFolder = std::exchange(hvscSidFolderAtDocuments_, {});
    if (!result.ok()) {
        if (result.error == hvsc::DownloadError::Cancelled) {
            logInfo("hvsc: the documents' download into %s was cancelled", folder.c_str());
        } else {
            logError("hvsc: the documents' download into %s failed: %s", folder.c_str(), text.c_str());
            if (!hvscWindow_.isOpen()) {
                showTimedNotice(text);
            }
        }
        return;
    }
    logInfo("hvsc: #%d's documents are in %s: %llu files, %llu bytes%s%s", result.release.value_or(0),
            folder.c_str(), static_cast<unsigned long long>(result.files),
            static_cast<unsigned long long>(result.bytes), sidFolder.empty() ? "" : "; the collection is ",
            sidFolder.c_str());
    // Settings' own files go before the collection's (DESIGN §4.5): these are read from
    // now on, over any folder's. One edit for all three paths: one library refresh.
    ui::SettingsEdits edits;
    edits.settings = settings_;
    edits.settings->songlengthsPath = hvscDocumentsSonglengths(folder);
    edits.settings->stilPath = hvscDocumentsStil(folder);
    if (!sidFolder.empty()) {
        edits.settings->hvscPath = sidFolder;
    }
    applySettingsEdits(edits, player_ ? player_->snapshot() : snapshotBeforePlayer());
    readHvscDocuments();
    probeHvsc();
    hvscWindow_.close();
    showTimedNotice(text);
}

void App::readHvscDocuments()
{
    hvscDocumentsRelease_.reset();
    if (usesHvscDocuments(settings_, hvscDocumentsFolder_)) {
        try {
            hvscDocumentsRelease_ = hvsc::documentsRelease(fileio::pathFromUtf8(hvscDocumentsFolder_));
        } catch (const std::exception& e) {
            logWarn("hvsc: couldn't look at the documents in %s: %s", hvscDocumentsFolder_.c_str(), e.what());
        }
    }
}

ui::HvscView App::hvscView()
{
    HvscViewInput input;
    input.settings = &settings_;
    input.facts = hvscFacts_;
    if (hvscUpdater_) {
        input.updater = hvscUpdater_->snapshot();
    }
    input.checkMessage = hvscCheckMessage_;
    input.defaultDownloadFolder = hvscDefaultFolder_;
    input.documentsFolder = hvscDocumentsFolder_;
    input.documentsRelease = hvscDocumentsRelease_;
    ui::HvscView view = flipsid::hvscView(input);
    view.askFirstStart = hvscAskFirstStart_;
    view.folderCheck = hvscFolderCheck_;
    view.downloadFolderCheck = hvscDownloadCheck_;
    view.sidFolderCheck = hvscSidCheck_;
    view.pickedFolder = std::exchange(hvscPicked_, std::nullopt);
    return view;
}

void App::openHvscWindow()
{
    hvscWindow_.open();
    probeHvsc(); // the free space isn't what it was
    scheduler_.requestFrame();
}

void App::setHvscPath(const std::string& path)
{
    onSettingsPicked(ui::SettingsPath::Hvsc, path);
}

void App::checkHvscFolder(const ui::HvscFolderPath& folder)
{
    hvscDrafts_[fieldOf(folder.which)] = folder.path;
    if (folder.which == ui::HvscFolder::Existing) {
        hvscFolderCheck_ = existingFolderStatus(folder.path);
    } else if (folder.which == ui::HvscFolder::Sid) {
        hvscSidCheck_ = sidFolderStatus(folder.path);
    } else {
        hvscDownloadCheck_ = downloadFolderStatus(
            folder.path, hvscUpdater_ ? hvscUpdater_->snapshot().archiveBytes : std::nullopt);
    }
    scheduler_.requestFrame();
}

void App::showHvscFolderPicker(ui::HvscFolder which)
{
    // As Settings' pickers: where the field points now, which SDL takes for a file, so the
    // picker opens in its parent with the folder there to pick.
    const std::string& draft = hvscDrafts_[fieldOf(which)];
    showFileDialog(std::nullopt, true, nullptr, 0,
                   draft.empty() ? std::string() : hvscCollectionText(draft),
                   which == ui::HvscFolder::Existing   ? DialogUse::HvscExisting
                   : which == ui::HvscFolder::Download ? DialogUse::HvscDownload
                                                       : DialogUse::HvscSid);
}

void App::onHvscFolderPicked(ui::HvscFolder which, const std::string& path)
{
    logInfo("hvsc: picked %s for %s", path.c_str(),
            which == ui::HvscFolder::Existing   ? "the folder to use"
            : which == ui::HvscFolder::Download ? "the download"
                                                : "the folder of SIDs");
    // Into the field, which asks for its check; nothing is set until Continue or the button.
    hvscPicked_ = ui::HvscFolderPath{which, path};
    scheduler_.requestFrame();
}

void App::startHvscUpdate(int release, const std::string& folder)
{
    startHvsc();
    updateHvsc(); // a job that ended since the last look is taken first
    hvsc::UpdateOptions options;
    options.source = settings_.hvsc.source; // empty: the updater's own
    options.release = release;
    // Normal form: a separator at the end of a typed path would put the folders the
    // update works in inside the collection.
    // A typed folder has to be a whole path (hvsc_view.h); the settings' is the library's.
    options.collection = folder.empty() ? hvscSettingsFolder(settings_.hvscPath) : hvscCollectionPath(folder);
    if (options.collection.empty()) {
        logWarn("hvsc: no folder to update%s", folder.empty() ? "" : " (not a whole path)");
        return;
    }
    const std::string collection = fileio::utf8FromPath(options.collection);
    if (!hvscUpdater_->update(std::move(options))) {
        logInfo("hvsc: a job is running already; the update of %s wasn't started", collection.c_str());
        return;
    }
    // Where the settings pointed when it started: a folder chosen meanwhile isn't
    // replaced by the download's at its end (hvscFolderToAdopt()).
    hvscPathAtUpdate_ = settings_.hvscPath;
    logInfo("hvsc: updating %s to %s", collection.c_str(),
            release > 0 ? ("#" + std::to_string(release)).c_str() : "the latest release");
    scheduler_.requestFrame();
}

void App::startHvscDocuments(const std::string& sidFolder)
{
    startHvsc();
    updateHvsc();
    if (hvscDocumentsFolder_.empty()) {
        logWarn("hvsc: no settings directory for the documents; nothing started");
        return;
    }
    // The folder of SIDs has to be a whole path, as the others; an empty one is none.
    const std::string collection = sidFolder.empty() ? std::string() : hvscCollectionText(sidFolder);
    if (!sidFolder.empty() && collection.empty()) {
        logWarn("hvsc: the folder of SIDs \"%s\" isn't a whole path; nothing started", sidFolder.c_str());
        return;
    }
    hvsc::DocumentsOptions options;
    options.source = settings_.hvsc.source;
    options.folder = fileio::pathFromUtf8(hvscDocumentsFolder_);
    if (!hvscUpdater_->documents(std::move(options))) {
        logInfo("hvsc: a job is running already; the documents' download wasn't started");
        return;
    }
    hvscSidFolderAtDocuments_ = collection;
    logInfo("hvsc: downloading HVSC's documents into %s%s%s", hvscDocumentsFolder_.c_str(),
            collection.empty() ? "" : "; the collection will be ", collection.c_str());
    scheduler_.requestFrame();
}

void App::applyHvscCommands(const ui::HvscCommands& c)
{
    if (c.chooseCollection) {
        showSettingsPicker(ui::SettingsPath::Hvsc);
    }
    if (c.openFolder) {
        std::string error;
        bool shown = false;
        try {
            shown = openInFileManager(fileio::pathFromUtf8(*c.openFolder), error);
        } catch (const std::exception& e) {
            error = e.what();
        }
        if (!shown) {
            logError("couldn't open %s in the file manager: %s", c.openFolder->c_str(), error.c_str());
            notice_ = "Couldn't open the file manager: " + error;
            scheduler_.requestFrame();
        }
    }
    if (c.setCheckReleases && *c.setCheckReleases != settings_.hvsc.checkReleases) {
        settings_.hvsc.checkReleases = *c.setCheckReleases;
        logInfo("settings: new HVSC releases %s", settings_.hvsc.checkReleases ? "are checked for, about weekly"
                                                                              : "aren't checked for");
        settingsChanged();
        scheduler_.requestFrame();
    }
    for (const ui::HvscFolderPath& folder : c.checkFolders) {
        checkHvscFolder(folder);
    }
    if (c.browse) {
        showHvscFolderPicker(*c.browse);
    }
    if (c.skipFirstStart || c.useFolder || c.download || c.documents) {
        // Answered: not asked again by itself. The empty Browser still offers it.
        hvscAskFirstStart_ = false;
        if (!settings_.hvsc.asked) {
            settings_.hvsc.asked = true;
            settingsChanged();
        }
        scheduler_.requestFrame();
    }
    if (c.skipFirstStart) {
        logInfo("hvsc: the first start's question was skipped");
    }
    if (c.useFolder && !c.useFolder->empty()) {
        // The whole path, or nothing: the field's check kept Continue off for another.
        if (const std::string folder = hvscCollectionText(*c.useFolder); !folder.empty()) {
            logInfo("hvsc: the first start's answer: use %s", folder.c_str());
            setHvscPath(folder);
        } else {
            logWarn("hvsc: the first start's answer \"%s\" isn't a whole path: nothing is set",
                    c.useFolder->c_str());
        }
    }
    if (c.download && !c.download->empty()) {
        logInfo("hvsc: the answer: download HVSC into %s", c.download->c_str());
        openHvscWindow(); // the progress, and Cancel
        startHvscUpdate(0, *c.download);
    }
    if (c.documents) {
        logInfo("hvsc: the answer: download HVSC's documents only%s%s",
                c.documents->sidFolder.empty() ? "" : ", with the SIDs in ", c.documents->sidFolder.c_str());
        openHvscWindow();
        startHvscDocuments(c.documents->sidFolder);
    }
    if (c.check) {
        startHvsc();
        updateHvsc();
        hvscCheckMessage_.clear();
        if (hvscUpdater_->check(settings_.hvsc.source)) {
            hvscUserCheck_ = true;
            logInfo("hvsc: checking for a new release (asked for)");
        } else if (hvscUpdater_->snapshot().state == hvsc::Updater::State::Checking) {
            // The weekly check got there first: it is the user's now, and its failure
            // shows. (An update's own look at the source isn't a check job: takeHvscJob().)
            hvscUserCheck_ = true;
        }
        // "Check now" is what is pressed after making room: the free space again too.
        probeHvsc();
        scheduler_.requestFrame();
    }
    if (c.update) {
        startHvscUpdate(c.update->release, c.update->folder);
    }
    if (c.cancel && hvscUpdater_) {
        logInfo("hvsc: cancel asked for");
        hvscUpdater_->cancel(); // doesn't announce itself: the next poll shows "Cancelling"
        scheduler_.requestFrame();
    }
}

#ifndef NDEBUG
bool App::runHvscDebugAction(const std::string& action, ui::Commands& commands)
{
    ui::HvscCommands hvscCommands;
    if (action == "hvsc") {
        commands.openHvsc = true;
    } else if (action == "firststart") {
        commands.openFirstStart = true;
    } else if (action == "hvsc:check") {
        hvscCommands.check = true;
    } else if (action == "hvsc:update") {
        // As the window's button: over an HVSC, else into the folder in its field; and
        // like it, not before the collection's folder was looked at.
        if (!settings_.hvscPath.empty() && hvscFacts_.collection != settings_.hvscPath) {
            logWarn("hvsc:update: the collection's folder hasn't been looked at yet; nothing started");
            return true;
        }
        const bool inPlace = hvscFacts_.isHvsc && hvscFacts_.collection == settings_.hvscPath;
        const std::string& draft = hvscDrafts_[fieldOf(ui::HvscFolder::Download)];
        hvscCommands.update = ui::HvscCommands::Update{
            settings_.hvsc.latestSeen, inPlace ? std::string() : draft.empty() ? hvscDefaultFolder_ : draft};
    } else if (action == "hvsc:cancel") {
        hvscCommands.cancel = true;
    } else if (action.starts_with("hvsc:choice:")) {
        const std::string which = action.substr(12);
        hvscWindow_.choose(which == "download"  ? ui::HvscChoice::Download
                           : which == "hvsc"    ? ui::HvscChoice::Existing
                                                : ui::HvscChoice::Documents);
        scheduler_.requestFrame();
        return true;
    } else if (action == "hvsc:documents" || action.starts_with("hvsc:documents:")) {
        hvscCommands.documents = ui::HvscCommands::Documents{action.size() > 15 ? action.substr(15) : std::string()};
    } else if (action == "firststart:documents" || action.starts_with("firststart:documents:")) {
        hvscCommands.documents = ui::HvscCommands::Documents{action.size() > 21 ? action.substr(21) : std::string()};
        hvscCommands.setCheckReleases = settings_.hvsc.asked ? settings_.hvsc.checkReleases : true;
    } else if (action.starts_with("hvsc:folder:")) {
        // Into the field for the next frame, and looked at now: hvsc:update reads the
        // app's copy, which a window that isn't drawn wouldn't fill.
        onHvscFolderPicked(ui::HvscFolder::Download, action.substr(12));
        checkHvscFolder({ui::HvscFolder::Download, action.substr(12)});
    } else if (action.starts_with("firststart:folder:")) {
        onHvscFolderPicked(ui::HvscFolder::Existing, action.substr(18));
        checkHvscFolder({ui::HvscFolder::Existing, action.substr(18)});
    } else if (action == "firststart:skip") {
        hvscCommands.skipFirstStart = true;
    } else if (action.starts_with("firststart:use:")) {
        hvscCommands.useFolder = action.substr(15);
        // The question's tick, as it starts: on, or as the user has it when asked again.
        hvscCommands.setCheckReleases = settings_.hvsc.asked ? settings_.hvsc.checkReleases : true;
    } else if (action == "firststart:download" || action.starts_with("firststart:download:")) {
        const std::string folder = action.size() > 20 ? action.substr(20) : std::string();
        hvscCommands.download = folder.empty() ? hvscDefaultFolder_ : folder;
        hvscCommands.setCheckReleases = settings_.hvsc.asked ? settings_.hvsc.checkReleases : true;
    } else if (action == "hvsc:status") {
        const hvsc::Updater::Snapshot job = hvscUpdater_ ? hvscUpdater_->snapshot() : hvsc::Updater::Snapshot();
        logInfo("hvsc status: %s, release %d, %llu of %llu bytes, %llu files, %llu jobs through; "
                "collection \"%s\" %s, installed %d, %zu own entries; latest seen %d, last check %lld, "
                "check %s, asked %s, question %s, window %s; documents #%d in %s",
                stateName(job), job.release, static_cast<unsigned long long>(job.done),
                static_cast<unsigned long long>(job.total), static_cast<unsigned long long>(job.files),
                static_cast<unsigned long long>(job.finished), settings_.hvscPath.c_str(),
                hvscFacts_.isHvsc ? "is an HVSC" : "isn't an HVSC", hvscFacts_.installed.value_or(0),
                hvscFacts_.ownEntries.size(), settings_.hvsc.latestSeen,
                static_cast<long long>(settings_.hvsc.lastCheck), settings_.hvsc.checkReleases ? "on" : "off",
                settings_.hvsc.asked ? "yes" : "no", hvscAskFirstStart_ ? "up" : "down",
                hvscWindow_.isOpen() ? "open" : "closed", hvscDocumentsRelease_.value_or(0),
                hvscDocumentsFolder_.c_str());
        if (job.lastUpdate) {
            logInfo("hvsc status: the last update: %s",
                    hvscResultText(*job.lastUpdate, job.lastUpdateRelease).c_str());
        }
    } else {
        return false;
    }
    applyHvscCommands(hvscCommands);
    return true;
}
#endif

} // namespace flipsid
