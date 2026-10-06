// SPDX-License-Identifier: GPL-2.0-or-later
#include <flipsid/profiles/resolve.h>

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
    yyjson_mut_val* root = yyjson_mut_obj(doc.get());
    yyjson_mut_doc_set_root(doc.get(), root);
    json::Writer writer(doc.get(), root);
    writeProfile(writer, profile);
    yyjson_val* changesRoot = yyjson_doc_get_root(changes.get());
    // The engine's chip is only ever the model's copy: a changed model takes it along.
    if (yyjson_obj_get(changesRoot, "model") != nullptr) {
        yyjson_mut_obj_remove_key(yyjson_mut_obj_get(root, "engine"), "chip");
    }
    // A preset named in the overrides brings its own values (readEngineSettings()), so the
    // base profile's values for that model mustn't be read over them; values given
    // explicitly beside the preset still are.
    yyjson_val* changesEngine = yyjson_obj_get(changesRoot, "engine");
    yyjson_mut_val* baseEngine = yyjson_mut_obj_get(root, "engine");
    if (yyjson_is_obj(changesEngine) && baseEngine != nullptr) {
        const auto named = [&](const char* key) {
            return yyjson_obj_get(changesEngine, key) != nullptr;
        };
        if (named("lankilaPreset6581")) {
            yyjson_mut_obj_remove_key(baseEngine, "lankila6581");
        }
        if (named("lankilaPreset8580")) {
            yyjson_mut_obj_remove_key(baseEngine, "lankila8580");
        }
        // The values chipValues() covers for each model.
        if (named("preset6581")) {
            yyjson_mut_obj_remove_key(baseEngine, "filter6581Curve");
            yyjson_mut_obj_remove_key(baseEngine, "combinedWaveforms6581");
            yyjson_mut_obj_remove_key(baseEngine, "residBias6581");
        }
        if (named("preset8580")) {
            yyjson_mut_obj_remove_key(baseEngine, "filter8580Curve");
            yyjson_mut_obj_remove_key(baseEngine, "combinedWaveforms8580");
            yyjson_mut_obj_remove_key(baseEngine, "residBias8580");
        }
    }
    json::mergeOver(doc.get(), root, changesRoot);

    // readProfile() reads immutable values.
    const json::Doc merged(yyjson_mut_doc_imut_copy(doc.get(), nullptr));
    if (!merged) {
        return profile;
    }
    std::vector<std::string> ignored;
    const json::Reader reader(yyjson_doc_get_root(merged.get()), "overrides",
                              notes != nullptr ? notes : &ignored);
    Profile result;
    readProfile(reader, result);
    result.id = profile.id;
    result.name = profile.name;
    return result;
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
        if (const Profile* profile = profiles.find(choice->profileId)) {
            resolved.profile = withOverrides(*profile, choice->overrides, &resolved.notes);
            resolved.overridden = !choice->overrides.empty();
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

    resolved.engine = resolved.profile.engine;
    resolved.engine.chip = resolved.profile.model;
    if (resolved.profile.engine.clock != ClockMode::Auto) {
        resolved.clock = resolved.profile.engine.clock;
        resolved.clockSource = ClockSource::Profile;
    } else if (request.header.clock != ClockMode::Auto) {
        resolved.clock = request.header.clock;
        resolved.clockSource = ClockSource::Tune;
        resolved.engine.clock = ClockMode::Auto;
    } else {
        resolved.clock = profiles.defaults().clock;
        resolved.clockSource = ClockSource::Preferred;
        // libsidplayfp plays an unknown clock as PAL by itself; NTSC has to be forced.
        resolved.engine.clock = resolved.clock == ClockMode::Ntsc ? ClockMode::Ntsc
                                                                  : ClockMode::Auto;
    }
    return resolved;
}

} // namespace flipsid
