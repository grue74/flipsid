// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/profiles/resolve.h>

#include "sound_json.h"

#include <flipsid/settings/json.h>

#include <utility>

namespace flipsid {

Profile withOverrides(const Profile& profile, std::string_view overrides,
                      std::vector<std::string>* notes)
{
    if (overrides.empty()) {
        return profile;
    }
    std::string error;
    const json::Doc changes = json::parse(overrides, error);
    if (!changes || !yyjson_is_obj(yyjson_doc_get_root(changes.get()))) {
        if (notes != nullptr) {
            notes->push_back("overrides: not a JSON object" +
                             (error.empty() ? std::string() : ": " + error));
        }
        return profile;
    }
    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    if (!doc) {
        return profile;
    }
    yyjson_val* changesRoot = yyjson_doc_get_root(changes.get());
    yyjson_val* changesEngine = yyjson_obj_get(changesRoot, "engine");
    std::vector<std::string> ignored;
    std::vector<std::string>& noteList = notes != nullptr ? *notes : ignored;

    // The model and the engine first, by the Engine panel's rules: merged as JSON, the
    // other model's or engine's members would only be dropped again.
    Profile base = profile;
    const json::Reader top(changesRoot, "overrides", &noteList);
    if (const auto model = top.oneOf("model", modelKeys)) {
        changeModel(base, modelFromKeyIndex(*model));
    }
    const json::Reader engineChanges = top.object("engine");
    if (const auto engine = engineChanges.oneOf("engine", detail::engineKeys)) {
        switchEngine(base.sound, static_cast<Engine>(*engine));
    }

    yyjson_mut_val* root = yyjson_mut_obj(doc.get());
    yyjson_mut_doc_set_root(doc.get(), root);
    json::Writer writer(doc.get(), root);
    writeProfile(writer, base);
    // A preset named in the overrides brings its own values (readProfile()), so the base
    // profile's values for that model mustn't be read over them; values given explicitly
    // beside the preset still are.
    yyjson_mut_val* baseEngine = yyjson_mut_obj_get(root, "engine");
    if (yyjson_is_obj(changesEngine) && baseEngine != nullptr) {
        const auto named = [&](const char* key) {
            return yyjson_obj_get(changesEngine, key) != nullptr;
        };
        const char* values[][2] = {
            {"lankilaPreset6581", "lankila6581"},  {"lankilaPreset8580", "lankila8580"},
            {"preset6581", "filter6581Curve"},     {"preset6581", "combinedWaveforms6581"},
            {"preset6581", "residBias6581"},       {"preset8580", "filter8580Curve"},
            {"preset8580", "combinedWaveforms8580"}, {"preset8580", "residBias8580"},
        };
        for (const auto& [preset, value] : values) {
            if (named(preset)) {
                yyjson_mut_obj_remove_key(baseEngine, value);
            }
        }
    }
    json::mergeOver(doc.get(), root, changesRoot);

    // Done above, by the rules (and the base has the result).
    yyjson_mut_obj_put(root, yyjson_mut_str(doc.get(), "model"),
                       yyjson_mut_str(doc.get(), modelKey(base.model).data()));
    yyjson_mut_obj_put(yyjson_mut_obj_get(root, "engine"), yyjson_mut_str(doc.get(), "engine"),
                       yyjson_mut_str(doc.get(), detail::engineKeys[static_cast<std::size_t>(
                                                     base.sound.engine())].data()));

    // readProfile() reads immutable values.
    const json::Doc merged(yyjson_mut_doc_imut_copy(doc.get(), nullptr));
    if (!merged) {
        return profile;
    }
    const json::Reader reader(yyjson_doc_get_root(merged.get()), "overrides", &noteList);
    Profile result;
    readProfile(reader, result);
    result.id = profile.id;
    result.name = profile.name;
    return result;
}

ClockMode resolveClock(const HeaderModels& header, ClockMode forced, ClockMode preferred,
                       ClockMode& clock, ClockSource& source)
{
    if (forced != ClockMode::Auto) {
        clock = forced;
        source = ClockSource::Forced;
        return forced;
    }
    if (header.clock != ClockMode::Auto) {
        clock = header.clock;
        source = ClockSource::Tune;
        return ClockMode::Auto;
    }
    clock = preferred == ClockMode::Ntsc ? ClockMode::Ntsc : ClockMode::Pal;
    source = ClockSource::Preferred;
    // libsidplayfp plays an unknown clock as PAL by itself; NTSC has to be forced.
    return clock == ClockMode::Ntsc ? ClockMode::Ntsc : ClockMode::Auto;
}

ResolvedProfile resolveProfile(const ProfileSet& profiles, const ResolveRequest& request)
{
    ResolvedProfile resolved;
    const std::pair<const ProfileChoice*, ProfileSource> choices[] = {
        {request.playlistEntry, ProfileSource::PlaylistEntry},
        {request.subtune, ProfileSource::Subtune},
        {request.tune, ProfileSource::Tune},
    };
    bool chosen = false;
    for (const auto& [choice, source] : choices) {
        if (choice == nullptr) {
            continue;
        }
        if (const Profile* profile = profiles.playable(choice->profileId)) {
            resolved.profile = withOverrides(*profile, choice->overrides, &resolved.notes);
            resolved.overridden = !choice->overrides.empty();
            resolved.source = source;
            chosen = true;
            break;
        }
        // No profile of its own (or one that's gone), but a chip: that chip's default.
        if (choice->chip != ChipModel::Auto) {
            resolved.profile = profiles.defaultFor(choice->chip);
            resolved.source = source;
            chosen = true;
            break;
        }
    }
    if (!chosen) {
        resolved.profile = profiles.defaultFor(request.header.chip);
        resolved.source = request.header.chip == ChipModel::Auto ? ProfileSource::UnknownChip
                                                                  : ProfileSource::TuneChip;
    }
    resolved.modified = profiles.modified(resolved.profile.id);

    const ClockMode engineClock =
        resolveClock(request.header, request.playback.clock, profiles.defaults().clock,
                     resolved.clock, resolved.clockSource);
    resolved.engine = engineSettings(resolved.profile, engineClock, request.playback.stereo,
                                     request.playback.dualSid);
    applyDualSid(resolved.engine, profiles, request.playback, resolved.profile.model);
    return resolved;
}

const Profile* applyDualSid(EngineSettings& settings, const ProfileSet& profiles,
                            const PlaybackOptions& playback, ChipModel first)
{
    if (!playback.dualSid) {
        return nullptr;
    }
    const Profile* second = playback.dualSidProfile.empty()
                                ? nullptr
                                : profiles.playable(playback.dualSidProfile);
    if (second == nullptr) {
        second = &profiles.defaultFor(first == ChipModel::Mos8580 ? ChipModel::Mos6581
                                                                  : ChipModel::Mos8580);
    }
    settings.dualSound = second->sound;
    settings.dualChip = second->model == ChipModel::Mos8580 ? ChipModel::Mos8580
                                                            : ChipModel::Mos6581;
    return second;
}

} // namespace flipsid
