// SPDX-License-Identifier: GPL-2.0-or-later
//
// The app's side of SID profiles (app.h, DESIGN §4.2): profiles.json in the settings
// directory, the player's settings lookup, which resolves each tune's profile and clock on
// the player's worker, and the Engine panel's edits.

#include "app.h"

#include <flipsid/common/file_io.h>
#include <flipsid/log/log.h>
#include <flipsid/ui/format.h>

#include <chrono>
#include <exception>
#include <utility>

namespace flipsid {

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
        logInfo("profiles: loaded %s, %zu of the user's", name.c_str(),
                read.profiles.userProfiles().size());
        break;
    case ProfileStore::Status::Missing:
        logInfo("profiles: none yet (%s), only the built-in ones", name.c_str());
        break;
    case ProfileStore::Status::Corrupt:
        logWarn("profiles: %s isn't a profiles file; only the built-in ones", name.c_str());
        break;
    case ProfileStore::Status::Unreadable:
        logWarn("profiles: %s can't be read; only the built-in ones", name.c_str());
        break;
    }
    for (const std::string& note : read.notes) {
        logWarn("profiles: %s", note.c_str());
    }
    savedProfiles_ = read.profiles;
    profiles_ = std::make_shared<const ProfileSet>(std::move(read.profiles));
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
    // The set is immutable and the lambda keeps it alive: safe on the player's worker.
    player_->setSettingsLookup([profiles = profiles_, ab = abEngine_](const SettingsQuery& query) {
        ResolveRequest request;
        request.header = {query.chip, query.clock};
        EngineSettings settings = resolveProfile(*profiles, request).engine;
        if (ab) {
            settings.engine = *ab;
        }
        return settings;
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
    view.playing.abEngine = abEngine_;
    if (!snapshot.tune || !snapshot.tuneHeard) {
        return view;
    }
    // The same resolution the player's lookup made, for what's heard.
    const SettingsQuery query = settingsQuery(*snapshot.tune, snapshot.subtune);
    ResolveRequest request;
    request.header = {query.chip, query.clock};
    playingProfile_ = resolveProfile(*profiles_, request);
    // Comparing with the engine the profile plays anyway is no comparison (its engine was
    // changed to the compared one, or the next tune's profile uses it): back to the profile's.
    if (abEngine_ && *abEngine_ == playingProfile_.profile.engine.engine) {
        abEngine_.reset();
        logInfo("engine: back to the profile's");
        installProfiles();
        view.playing.abEngine.reset();
    }
    view.playing.id = playingProfile_.profile.id;
    view.playing.engine = playingProfile_.profile.engine.engine;
    view.playing.name = playingProfile_.profile.name;
    view.playing.source = playingProfile_.source;
    view.playing.clockSource = playingProfile_.clockSource;

    // The clock and its reason are in the "emulated as" line (logPlayerChanges()).
    std::string logged = "\"" + playingProfile_.profile.name + "\" (" +
                         ui::profileSourceText(playingProfile_.source, snapshot.tune.get()) + ")";
    if (logged != loggedProfile_) {
        logInfo("profile: %s", logged.c_str());
        loggedProfile_ = std::move(logged);
    }
    return view;
}

void App::applyProfileCommands(const ui::Commands& c)
{
    const bool change = c.profile || c.duplicateProfile || c.removeProfile || c.defaultProfile ||
                        c.unknownChipDefault || c.preferredClock;
    if (change) {
        ProfileSet set = *profiles_;
        if (c.profile && set.update(*c.profile)) {
            logInfo("profiles: \"%s\" changed: %s", c.profile->name.c_str(),
                    ui::engineSummary(c.profile->engine).c_str());
        }
        if (c.duplicateProfile) {
            if (const Profile* original = set.find(*c.duplicateProfile)) {
                Profile copy = *original;
                copy.id.clear();
                copy.name = original->name + " copy";
                const std::string id = set.add(std::move(copy));
                logInfo("profiles: made \"%s copy\" from \"%s\"", original->name.c_str(),
                        original->name.c_str());
                mainWindow_.editProfile(id);
            }
        }
        if (c.removeProfile) {
            if (const Profile* gone = set.find(*c.removeProfile)) {
                logInfo("profiles: deleted \"%s\"", gone->name.c_str());
            }
            set.remove(*c.removeProfile);
        }
        if (c.defaultProfile && set.setDefault(c.defaultProfile->model, c.defaultProfile->id)) {
            logInfo("profiles: \"%s\" is the default for %s tunes",
                    set.find(c.defaultProfile->id)->name.c_str(),
                    modelKey(c.defaultProfile->model).data());
        }
        if (c.unknownChipDefault && set.setUnknownDefault(*c.unknownChipDefault)) {
            logInfo("profiles: tunes with an unknown chip get the %s default",
                    modelKey(*c.unknownChipDefault).data());
        }
        if (c.preferredClock && set.setPreferredClock(*c.preferredClock)) {
            logInfo("profiles: tunes with an unknown clock play %s",
                    *c.preferredClock == ClockMode::Ntsc ? "NTSC" : "PAL");
        }
        if (!(set == *profiles_)) {
            changeProfiles(std::move(set));
        }
    }
    // The panel offers the engines other than the playing profile's; a stale frame's
    // button for that engine itself ends the comparison.
    const bool sameAsPlaying = c.compareEngine && !playingProfile_.profile.id.empty() &&
                                *c.compareEngine == playingProfile_.profile.engine.engine;
    if ((c.endCompare || sameAsPlaying) && abEngine_) {
        abEngine_.reset();
        logInfo("engine: back to the profile's");
        changeProfiles(*profiles_);
    } else if (c.compareEngine && !sameAsPlaying && c.compareEngine != abEngine_) {
        abEngine_ = c.compareEngine;
        logInfo("engine: comparing with %s (not saved)", engineName(*abEngine_).data());
        changeProfiles(*profiles_);
    }
}

} // namespace flipsid
