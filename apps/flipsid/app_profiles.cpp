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
namespace {

const char* sourceText(ProfileSource source)
{
    switch (source) {
    case ProfileSource::PlaylistEntry:
        return "the playlist entry's";
    case ProfileSource::Subtune:
        return "the subtune's";
    case ProfileSource::Tune:
        return "the tune's";
    case ProfileSource::TuneChip:
        return "the default for the tune's chip";
    case ProfileSource::UnknownChip:
        return "the default for an unknown chip";
    }
    return "?";
}

const char* clockText(ClockMode clock, ClockSource source)
{
    const bool ntsc = clock == ClockMode::Ntsc;
    switch (source) {
    case ClockSource::Profile:
        return ntsc ? "NTSC (the profile's)" : "PAL (the profile's)";
    case ClockSource::Tune:
        return ntsc ? "NTSC (the tune's)" : "PAL (the tune's)";
    case ClockSource::Preferred:
        return ntsc ? "NTSC (the default for an unknown clock)"
                    : "PAL (the default for an unknown clock)";
    }
    return "?";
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
    view.abEngine = abEngine_;
    if (!snapshot.tune || !snapshot.tuneHeard) {
        return view;
    }
    // The same resolution the player's lookup made, for what's heard.
    const SettingsQuery query = settingsQuery(*snapshot.tune, snapshot.subtune);
    ResolveRequest request;
    request.header = {query.chip, query.clock};
    playingProfile_ = resolveProfile(*profiles_, request);
    view.playingId = playingProfile_.profile.id;
    view.source = playingProfile_.source;
    view.clock = playingProfile_.clock;
    view.clockSource = playingProfile_.clockSource;

    const std::string logged = playingProfile_.profile.id + playingProfile_.profile.name +
                               std::to_string(static_cast<int>(playingProfile_.clock));
    if (logged != loggedProfile_) {
        loggedProfile_ = logged;
        logInfo("profile: \"%s\" (%s), clock %s", playingProfile_.profile.name.c_str(),
                sourceText(playingProfile_.source), clockText(playingProfile_.clock, playingProfile_.clockSource));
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
    if (c.toggleEngine) {
        if (abEngine_) {
            abEngine_.reset();
            logInfo("engine: back to the profile's");
        } else {
            const Engine profiles = playingProfile_.profile.engine.engine;
            abEngine_ = profiles == Engine::ReSidFp ? Engine::ReSid : Engine::ReSidFp;
            logInfo("engine: comparing with %s (not saved)", engineName(*abEngine_).data());
        }
        changeProfiles(*profiles_);
    }
}

} // namespace flipsid
