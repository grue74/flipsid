// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The app's side of SID profiles (app.h, DESIGN §4.2): profiles.json in the settings
// directory, the player's settings lookup, which resolves each tune's profile and clock on
// the player's worker, and the Engine panel's edits, drafts and comparisons.

#include "app.h"

#include <flipsid/common/file_io.h>
#include <flipsid/log/log.h>
#include <flipsid/ui/format.h>

#include <chrono>
#include <exception>
#include <utility>

namespace flipsid {
namespace {

const char* clockText(ClockMode clock)
{
    return clock == ClockMode::Ntsc ? "NTSC" : clock == ClockMode::Pal ? "PAL" : "Auto";
}

} // namespace

void App::loadProfiles(const std::string& prefDir)
{
    if (prefDir.empty()) {
        return; // loadSettings() said nothing is saved
    }
    std::filesystem::path file;
    try {
        file = fileio::pathFromUtf8(prefDir) / "profiles.json";
    } catch (const std::exception&) {
        logWarn("profiles: the settings directory's name isn't UTF-8; not saving profiles");
        return;
    }
    profileStore_ = std::make_unique<ProfileStore>(std::move(file));
    ProfileStore::Status status{};
    ProfilesRead read = profileStore_->load(&status);
    const std::string name = fileio::utf8FromPath(profileStore_->path());
    switch (status) {
    case ProfileStore::Status::Loaded:
        logInfo("profiles: loaded %s, %zu profiles (%zu modified)", name.c_str(),
                read.profiles.profiles().size(), read.profiles.drafts().size());
        break;
    case ProfileStore::Status::Missing:
        logInfo("profiles: none yet (%s), the ready-made ones", name.c_str());
        break;
    case ProfileStore::Status::Corrupt:
        logWarn("profiles: %s isn't a profiles file; the ready-made ones", name.c_str());
        break;
    case ProfileStore::Status::Unreadable:
        logWarn("profiles: %s can't be read; the ready-made ones", name.c_str());
        break;
    }
    for (const std::string& note : read.notes) {
        logWarn("profiles: %s", note.c_str());
    }
    savedProfiles_ = read.profiles;
    profiles_ = std::make_shared<const ProfileSet>(std::move(read.profiles));
    if (!read.converted) {
        return;
    }

    // A file from before #241: its clock and stereo go to settings.json, unless that has
    // its own already (an older flipSID may have written schema-1 profiles since), and both
    // files are written now, so the conversion happens once.
    bool settingsChange = false;
    if (read.clock) {
        if (!settingsHadClock_) {
            settings_.clock = *read.clock;
            settingsChange = true;
            logInfo("profiles: the clock is a global setting now: %s", clockText(*read.clock));
        } else if (*read.clock != settings_.clock) {
            logInfo("profiles: the profiles' clock (%s) isn't used: the settings have %s",
                    clockText(*read.clock), clockText(settings_.clock));
        }
    }
    if (read.stereo) {
        if (!settingsHadStereo_) {
            settings_.stereo = *read.stereo;
            settingsChange = true;
            logInfo("profiles: multi-SID tunes are mixed in %s (a global setting now)",
                    *read.stereo ? "stereo" : "mono");
        } else if (*read.stereo != settings_.stereo) {
            logInfo("profiles: the profiles' %s mix isn't used: the settings have %s",
                    *read.stereo ? "stereo" : "mono", settings_.stereo ? "stereo" : "mono");
        }
    }
    std::string error;
    // settings.json first: once profiles.json is schema 2 its clock and stereo are gone, so
    // they must be safe elsewhere before. If they can't be, profiles.json stays schema 1
    // and is converted again next time.
    if (settingsChange && settingsStore_) {
        if (!settingsStore_->save(settings_, error)) {
            logError("settings: couldn't save: %s; profiles.json isn't converted and profiles "
                     "aren't saved this session",
                     error.c_str());
            profileStore_.reset();
            return;
        }
        settingsHadClock_ = settingsHadClock_ || read.clock.has_value();
        settingsHadStereo_ = settingsHadStereo_ || read.stereo.has_value();
    }
    if (!profileStore_->backupBeforeConvert(error)) {
        // Without the copy the old file isn't replaced, this session: an older flipSID may
        // still want it. The converted profiles work, unsaved.
        logError("profiles: couldn't keep a copy of the old file (%s), so it isn't converted "
                 "and profiles aren't saved this session: %s",
                 fileio::utf8FromPath(profileStore_->backupPath()).c_str(), error.c_str());
        profileStore_.reset();
        return;
    }
    logInfo("profiles: converted to schema %d; the old file is %s", profilesSchemaVersion,
            fileio::utf8FromPath(profileStore_->backupPath()).c_str());
    savedProfiles_ = ProfileSet::empty(); // so saveProfiles() writes it
    saveProfiles();
}

void App::loadTuneOverrides(const std::string& prefDir)
{
    if (prefDir.empty()) {
        return; // nothing is saved
    }
    std::filesystem::path file;
    try {
        file = fileio::pathFromUtf8(prefDir) / "overrides.json";
    } catch (const std::exception&) {
        return; // loadProfiles() said so
    }
    tuneOverridesStore_ = std::make_unique<TuneOverridesStore>(std::move(file));
    std::vector<std::string> notes;
    TuneOverridesStore::Status status{};
    TuneOverrides overrides = tuneOverridesStore_->load(notes, &status);
    const std::string name = fileio::utf8FromPath(tuneOverridesStore_->path());
    for (const std::string& note : notes) {
        logWarn("tune overrides: %s: %s", name.c_str(), note.c_str());
    }
    if (status == TuneOverridesStore::Status::Loaded) {
        logInfo("tune overrides: %zu tunes, from %s", overrides.tunes().size(), name.c_str());
    } else if (status == TuneOverridesStore::Status::Unreadable) {
        logError("tune overrides: %s couldn't be read; it isn't replaced this session", name.c_str());
    }
    savedTuneOverrides_ = overrides;
    tuneOverrides_ = std::make_shared<const TuneOverrides>(std::move(overrides));
}

void App::saveTuneOverrides()
{
    if (!tuneOverridesStore_ || *tuneOverrides_ == savedTuneOverrides_) {
        return;
    }
    std::string error;
    if (tuneOverridesStore_->save(*tuneOverrides_, error)) {
        savedTuneOverrides_ = *tuneOverrides_;
        logInfo("tune overrides: saved, %zu tunes", tuneOverrides_->tunes().size());
    } else {
        // Tried again with the next change.
        logError("tune overrides: couldn't save: %s", error.c_str());
    }
}

void App::loadTuneMarkers(const std::string& prefDir)
{
    if (prefDir.empty()) {
        return; // nothing is saved
    }
    std::filesystem::path file;
    try {
        file = fileio::pathFromUtf8(prefDir) / "markers.json";
    } catch (const std::exception&) {
        return; // loadProfiles() said so
    }
    tuneMarkersStore_ = std::make_unique<TuneMarkersStore>(std::move(file));
    std::vector<std::string> notes;
    TuneMarkersStore::Status status{};
    TuneMarkers markers = tuneMarkersStore_->load(notes, &status);
    const std::string name = fileio::utf8FromPath(tuneMarkersStore_->path());
    for (const std::string& note : notes) {
        logWarn("markers: %s: %s", name.c_str(), note.c_str());
    }
    if (status == TuneMarkersStore::Status::Loaded) {
        logInfo("markers: %zu, from %s", markers.markers().size(), name.c_str());
    } else if (status == TuneMarkersStore::Status::Unreadable) {
        logError("markers: %s couldn't be read; it isn't replaced this session", name.c_str());
    }
    savedTuneMarkers_ = markers;
    tuneMarkers_ = std::make_shared<const TuneMarkers>(std::move(markers));
}

void App::saveTuneMarkers()
{
    if (!tuneMarkersStore_ || *tuneMarkers_ == savedTuneMarkers_) {
        return;
    }
    std::string error;
    if (tuneMarkersStore_->save(*tuneMarkers_, error)) {
        savedTuneMarkers_ = *tuneMarkers_;
        logInfo("markers: saved, %zu", tuneMarkers_->markers().size());
    } else {
        logError("markers: couldn't save: %s", error.c_str());
    }
}

void App::reconcileTuneMarkers()
{
    // Only over a whole scanned collection, once the scan is done: an index from
    // Songlengths.md5 alone, or a scan still on its way, would lose every marker.
    const auto index = library_ ? library_->index() : nullptr;
    if (!index || index == markersReconciledFor_ || tuneMarkers_->empty() ||
        index->mode() != library::IndexMode::Collection || libraryStatus_.activity != library::LibraryActivity::Idle) {
        return;
    }
    markersReconciledFor_ = index;
    TuneMarkers markers = *tuneMarkers_;
    const auto result = markers.reconcile(
        [&](const library::Md5& md5) { return !index->findMd5(md5).empty(); },
        [&](const std::string& path) -> std::optional<library::Md5> {
            const auto tune = index->findPath(path);
            return tune ? std::optional<library::Md5>(index->tune(*tune).md5) : std::nullopt;
        });
    if (result.moved + result.removed == 0) {
        return;
    }
    logInfo("markers: %zu moved to the tune now at their path, %zu cleared (no such tune any more)", result.moved,
            result.removed);
    tuneMarkers_ = std::make_shared<const TuneMarkers>(std::move(markers));
    settingsChanged();
}

void App::setTuneMarkers(const ui::TuneMarkerRequest& c)
{
    TuneMarkers markers = *tuneMarkers_;
    std::size_t changed = 0;
    for (const auto& tune : c.tunes) {
        changed += markers.set(tune.md5, tune.subtune, c.marker, tune.hvscPath) ? 1 : 0;
    }
    if (changed == 0) {
        return;
    }
    logInfo("markers: %zu tune%s marked %s", changed, changed == 1 ? "" : "s",
            c.marker.empty() ? "with nothing" : c.marker.c_str());
    tuneMarkers_ = std::make_shared<const TuneMarkers>(std::move(markers));
    settingsChanged();
    scheduler_.requestFrame();
}

ResolvedProfile App::resolveFor(const ProfileSet& profiles, const TuneOverrides& tunes,
                                const std::optional<EntryOverrides>& entry,
                                const SettingsQuery& query, const PlaybackOptions& playback)
{
    ResolveRequest request;
    request.header = {query.chip, query.clock};
    request.playback = playback;
    if (entry && entry->subtune == query.subtune && entry->md5 == query.md5) {
        request.playlistEntry = &entry->choice;
    }
    ProfileChoice tune;
    if (const auto md5 = library::Md5::fromHex(query.md5)) {
        if (const TuneOverride* chosen = tunes.find(*md5)) {
            tune.profileId = chosen->profile;
            tune.chip = chosen->chip == 6581   ? ChipModel::Mos6581
                        : chosen->chip == 8580 ? ChipModel::Mos8580
                                               : ChipModel::Auto;
            request.tune = &tune;
        }
    }
    return resolveProfile(profiles, request);
}

void App::saveProfiles()
{
    if (!profileStore_ || *profiles_ == savedProfiles_) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    std::string error;
    if (profileStore_->save(*profiles_, error)) {
        savedProfiles_ = *profiles_;
        logInfo("profiles: saved in %.1f ms",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count());
    } else {
        // Tried again with the next change; the profiles stay in use meanwhile.
        logError("profiles: couldn't save: %s", error.c_str());
    }
}

void App::installProfiles()
{
    if (!player_) {
        return; // applyPlayerSettings() installs them
    }
    // The set is immutable and the lambda keeps it alive, with copies of the rest: safe on
    // the player's worker.
    player_->setSettingsLookup([profiles = profiles_, compare = compareProfile_,
                                tunes = tuneOverrides_, entry = entryOverrides_,
                                playback = playbackOptions()](const SettingsQuery& query) {
        const ResolvedProfile resolved = resolveFor(*profiles, *tunes, entry, query, playback);
        // Compared: that profile's sound, with the tune's clock as resolved. A compared
        // profile deleted since plays as the tune's own.
        if (const Profile* other = compare ? profiles->playable(*compare) : nullptr) {
            EngineSettings settings = engineSettings(*other, resolved.engine.clock,
                                                     playback.stereo, playback.dualSid);
            applyDualSid(settings, *profiles, playback, other->model);
            return settings;
        }
        return resolved.engine;
    });
}

void App::changeProfiles(ProfileSet profiles)
{
    profiles_ = std::make_shared<const ProfileSet>(std::move(profiles));
    logged_.engineRequested = ui::FrameScheduler::Clock::now(); // the log says when a change is heard
    if (player_) {
        wakeDevice(); // a switch needs the device to hand over
    }
    installProfiles();
    settingsChanged();
    scheduler_.requestFrame();
}

ui::ProfilesView App::profilesView(const PlayerSnapshot& snapshot)
{
    ui::ProfilesView view;
    view.profiles = profiles_.get();
    view.forcedClock = settings_.clock;
    view.dualSid = settings_.dualSid;
    view.dualSidProfile = settings_.dualSidProfile;
    // Automatic is the other model's default: of what plays, or of the 6581 tunes' default
    // before anything has played.
    const Profile* comparedNow = compareProfile_ ? profiles_->playable(*compareProfile_) : nullptr;
    const ChipModel first = comparedNow != nullptr ? comparedNow->model
                            : playingProfile_.profile.id.empty()
                                ? profiles_->defaultFor(ChipModel::Mos6581).model
                                : playingProfile_.profile.model;
    view.dualSidAutoName =
        profiles_->defaultFor(first == ChipModel::Mos8580 ? ChipModel::Mos6581 : ChipModel::Mos8580)
            .name;
    if (!snapshot.tune || !snapshot.tuneHeard) {
        return view;
    }
    // The same resolution the player's lookup made, for what's heard.
    const SettingsQuery query = settingsQuery(*snapshot.tune, snapshot.subtune);
    playingProfile_ = resolveFor(*profiles_, *tuneOverrides_, entryOverrides_, query, playbackOptions());
    // Comparing with the profile that plays anyway is no comparison (the next tune's
    // default is it): back to the tune's own.
    if (compareProfile_ && *compareProfile_ == playingProfile_.profile.id) {
        compareProfile_.reset();
        logInfo("profiles: comparing ended: \"%s\" plays anyway",
                playingProfile_.profile.name.c_str());
        installProfiles();
    }
    view.playing.id = playingProfile_.profile.id;
    view.playing.name = playingProfile_.profile.name;
    view.playing.source = playingProfile_.source;
    view.playing.clockSource = playingProfile_.clockSource;
    view.playing.modified = playingProfile_.modified;
    if (const Profile* compared = compareProfile_ ? profiles_->playable(*compareProfile_) : nullptr) {
        view.playing.comparingId = compared->id;
        view.playing.comparingName = compared->name;
        view.playing.comparingModified = profiles_->modified(compared->id);
    }

    // The clock and its reason are in the "emulated as" line (logPlayerChanges()).
    std::string logged = "\"" + playingProfile_.profile.name + "\"" +
                         (playingProfile_.modified ? " (modified)" : "") + " (" +
                         ui::profileSourceText(playingProfile_.source, snapshot.tune.get()) + ")";
    if (logged != loggedProfile_) {
        logInfo("profile: %s", logged.c_str());
        loggedProfile_ = std::move(logged);
    }
    return view;
}

void App::applyProfileCommands(const ui::Commands& c)
{
    if (!c.tunes.sids.empty()) {
        // The SIDs tunes play on everywhere (#315).
        TuneOverrides overrides = *tuneOverrides_;
        for (const ui::TuneSids& change : c.tunes.sids) {
            const TuneOverride* was = overrides.find(change.md5);
            TuneOverride now = was != nullptr ? *was : TuneOverride{};
            if (change.everySubtune) {
                now.sids.clear();
                now.subtuneSids.clear();
            } else if (change.subtune == 0) {
                now.sids = change.sids;
            } else if (change.sids.empty()) {
                now.subtuneSids.erase(change.subtune);
            } else {
                now.subtuneSids[change.subtune] = change.sids;
            }
            if (!change.hvscPath.empty()) {
                now.hvscPath = change.hvscPath;
            }
            std::string sids;
            for (const std::string& id : change.sids) {
                sids += (sids.empty() ? "" : ", ") + (id.empty() ? std::string("automatic") : id);
            }
            logInfo("tune overrides: %s (%s)%s: SIDs %s", change.md5.hex().c_str(), now.hvscPath.c_str(),
                    change.subtune == 0 ? "" : (", subtune " + std::to_string(change.subtune)).c_str(),
                    sids.empty() ? "automatic" : sids.c_str());
            overrides.set(change.md5, std::move(now));
        }
        if (overrides != *tuneOverrides_) {
            tuneOverrides_ = std::make_shared<const TuneOverrides>(std::move(overrides));
            settingsChanged();
            refreshSidOutChoices();
            scheduler_.requestFrame();
        }
    }
    if (!c.tunes.sounds.empty()) {
        TuneOverrides overrides = *tuneOverrides_;
        for (const ui::TuneSound& change : c.tunes.sounds) {
            const TuneOverride* was = overrides.find(change.md5);
            TuneOverride now = was != nullptr ? *was : TuneOverride{};
            now.chip = change.chip.value_or(now.chip);
            now.profile = change.profile.value_or(now.profile);
            // The chip its header names is no override (user decision 2026-10-11).
            if (now.profile.empty()) {
                now.chip = chipOverride(now.chip, headerChipOf(change.md5));
            }
            if (!change.hvscPath.empty()) {
                now.hvscPath = change.hvscPath;
            }
            logInfo("tune overrides: %s (%s): chip %s, profile %s", change.md5.hex().c_str(),
                    now.hvscPath.c_str(), now.chip == 0 ? "the tune's" : std::string(chipOverrideName(now.chip)).c_str(),
                    now.profile.empty() ? "none" : now.profile.c_str());
            overrides.set(change.md5, std::move(now));
        }
        if (overrides != *tuneOverrides_) {
            tuneOverrides_ = std::make_shared<const TuneOverrides>(std::move(overrides));
            logged_.engineRequested = ui::FrameScheduler::Clock::now();
            if (player_) {
                wakeDevice(); // what plays may switch over
            }
            installProfiles();
            settingsChanged();
            scheduler_.requestFrame();
        }
    }
    const bool change = c.profileDraft || c.saveProfile || c.saveProfileAs || c.revertProfile ||
                        c.removeProfile || c.restoreProfiles || c.defaultProfile ||
                        c.unknownChipDefault || c.preferredClock;
    if (change) {
        ProfileSet set = *profiles_;
        const auto nameOf = [&set](const std::string& id) {
            const Profile* profile = set.find(id);
            return profile != nullptr ? profile->name : id;
        };
        if (c.profileDraft && set.setDraft(*c.profileDraft)) {
            if (set.modified(c.profileDraft->id)) {
                logInfo("profiles: \"%s\" changed (not saved): %s", c.profileDraft->name.c_str(),
                        ui::soundSummary(c.profileDraft->sound, c.profileDraft->model).c_str());
            } else {
                logInfo("profiles: \"%s\" is as saved again", c.profileDraft->name.c_str());
            }
        }
        if (c.saveProfile) {
            const Profile* draft = set.draftOf(*c.saveProfile);
            const std::string name = draft != nullptr ? draft->name : nameOf(*c.saveProfile);
            const Profile* before = set.find(*c.saveProfile);
            const ChipModel oldModel = before != nullptr ? before->model : ChipModel::Auto;
            if (set.saveDraft(*c.saveProfile)) {
                const Profile& saved = *set.find(*c.saveProfile);
                logInfo("profiles: saved \"%s\": %s", name.c_str(),
                        ui::soundSummary(saved.sound, saved.model).c_str());
                // Defaults may name a profile of either model [PROPOSED]: a changed model
                // keeps them, which is worth a word.
                const ProfileDefaults& d = set.defaults();
                const std::string& oldDefault =
                    oldModel == ChipModel::Mos8580 ? d.for8580 : d.for6581;
                if (saved.model != oldModel && oldDefault == saved.id) {
                    logInfo("profiles: \"%s\" plays on the %s now, and is still the default for "
                            "%s tunes",
                            name.c_str(), modelKey(saved.model).data(), modelKey(oldModel).data());
                }
            } else {
                logWarn("profiles: \"%s\" not saved: %s", name.c_str(),
                        draft == nullptr ? "it has no changes"
                                         : "it's the last profile of its chip; Save as new");
            }
        }
        if (c.saveProfileAs) {
            const std::string from = nameOf(c.saveProfileAs->id);
            const std::string id = set.saveDraftAs(c.saveProfileAs->id, c.saveProfileAs->name,
                                                   c.saveProfileAs->takeDefaults);
            if (!id.empty()) {
                logInfo("profiles: saved \"%s\" as a new profile, from \"%s\"",
                        c.saveProfileAs->name.c_str(), from.c_str());
                mainWindow_.editProfile(id);
            }
        }
        if (c.revertProfile && set.revert(*c.revertProfile)) {
            logInfo("profiles: \"%s\" reverted to how it was saved",
                    nameOf(*c.revertProfile).c_str());
        }
        if (c.removeProfile) {
            const std::string name = nameOf(*c.removeProfile);
            if (set.remove(*c.removeProfile)) {
                logInfo("profiles: deleted \"%s\"", name.c_str());
                if (compareProfile_ == *c.removeProfile) {
                    compareProfile_.reset();
                    logInfo("profiles: comparing ended: \"%s\" is gone", name.c_str());
                }
            } else {
                logWarn("profiles: \"%s\" not deleted: tunes need a profile of its chip",
                        name.c_str());
            }
        }
        if (c.restoreProfiles) {
            const RestorePlan plan = planRestore(set);
            const std::size_t added = restore(set, plan, *c.restoreProfiles);
            logInfo("profiles: restored %zu ready-made profile%s%s", added, added == 1 ? "" : "s",
                    plan.clashes.empty() ? ""
                    : *c.restoreProfiles ? ", replacing the ones with their names"
                                         : ", not the ones whose names are taken");
        }
        if (c.defaultProfile && set.setDefault(c.defaultProfile->model, c.defaultProfile->id)) {
            logInfo("profiles: \"%s\" is the default for %s tunes",
                    nameOf(c.defaultProfile->id).c_str(), modelKey(c.defaultProfile->model).data());
        }
        if (c.unknownChipDefault && set.setUnknownDefault(*c.unknownChipDefault)) {
            logInfo("profiles: tunes with an unknown chip get the %s default",
                    modelKey(*c.unknownChipDefault).data());
        }
        if (c.preferredClock && set.setPreferredClock(*c.preferredClock)) {
            logInfo("profiles: tunes with an unknown clock play %s", clockText(*c.preferredClock));
        }
        if (compareProfile_ && set.playable(*compareProfile_) == nullptr) {
            compareProfile_.reset();
        }
        if (!(set == *profiles_)) {
            changeProfiles(std::move(set));
        }
    }

    // The app's own playback settings, a profile's before #241: the lookup captures them.
    bool playback = false;
    if (c.forcedClock && *c.forcedClock != settings_.clock) {
        settings_.clock = *c.forcedClock;
        logInfo("settings: clock %s%s", clockText(settings_.clock),
                settings_.clock == ClockMode::Auto ? " (the tune's header)" : ", forced");
        playback = true;
    }
    if (c.stereo && *c.stereo != settings_.stereo) {
        settings_.stereo = *c.stereo;
        logInfo("settings: multi-SID tunes mixed in %s", settings_.stereo ? "stereo" : "mono");
        playback = true;
    }
    if (c.dualSid && *c.dualSid != settings_.dualSid) {
        settings_.dualSid = *c.dualSid;
        logInfo("settings: dual SID %s", settings_.dualSid ? "on" : "off");
        playback = true;
    }
    if (c.dualSidProfile && *c.dualSidProfile != settings_.dualSidProfile) {
        settings_.dualSidProfile = *c.dualSidProfile;
        const Profile* second = profiles_->playable(settings_.dualSidProfile);
        logInfo("settings: dual SID's second chip: %s",
                second != nullptr ? second->name.c_str() : "the other model's default");
        playback = true;
    }
    if (playback) {
        changeProfiles(*profiles_);
    }

    // Comparing with the profile that plays anyway ends the comparison.
    const bool sameAsPlaying = c.compareProfile && !playingProfile_.profile.id.empty() &&
                               *c.compareProfile == playingProfile_.profile.id;
    if ((c.endCompare || sameAsPlaying) && compareProfile_) {
        compareProfile_.reset();
        logInfo("profiles: comparing ended: back to \"%s\"", playingProfile_.profile.name.c_str());
        changeProfiles(*profiles_);
    } else if (c.compareProfile && !sameAsPlaying && c.compareProfile != compareProfile_) {
        if (const Profile* other = profiles_->playable(*c.compareProfile)) {
            compareProfile_ = c.compareProfile;
            lastCompared_ = *c.compareProfile;
            logInfo("profiles: comparing with \"%s\" (not saved)", other->name.c_str());
            changeProfiles(*profiles_);
        }
    }
}

} // namespace flipsid
