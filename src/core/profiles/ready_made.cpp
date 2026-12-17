// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/profiles/ready_made.h>

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/grue_presets.h>
#include <flipsid/engines/lankila_presets.h>

#include <algorithm>
#include <array>
#include <string>
#include <variant>

namespace flipsid {
namespace {

constexpr ChipModel m6581 = ChipModel::Mos6581;
constexpr ChipModel m8580 = ChipModel::Mos8580;

// The ids are fixed forever: files, playlists and later versions know a ready-made profile
// by them. Lankila's and reSIDfp-grue's rows go by preset key, not by table index, so
// reordering their presets changes no id. A test checks every Lankila and reSIDfp-grue
// preset has one row.
constexpr std::array<ReadyMade, 66> list{{
    {defaultProfile6581Id, Engine::ReSidFp, m6581, "default"},
    {defaultProfile8580Id, Engine::ReSidFp, m8580, "default"},
    {"dfd74273-da4b-4a0f-8058-7ae86f547200", Engine::ReSidFp, m6581, "r2"},
    {"3a3403c9-1a2a-47dc-a7a5-c9ded24f207f", Engine::ReSidFp, m6581, "r3"},
    {"98e81ea4-19bb-4945-ae68-f1dfc143a15b", Engine::ReSidFp, m6581, "r4"},
    {"64a91875-7114-4f9b-9b8d-01d447765a47", Engine::ReSidFp, m8580, "r5"},
    {"246cb3d4-6a40-4792-8ce3-8ea3f62c36b3", Engine::ReSid, m6581, "default"},
    {"9ca6a140-db0b-4be7-b5b0-d8a6beb937ea", Engine::ReSid, m8580, "default"},
    {"0f08fe05-e2d8-437a-b622-f91ed81a3613", Engine::Lankila, m6581, "default"},
    {"87c4b3f7-8699-492b-9218-262cb913b21c", Engine::Lankila, m8580, "default"},
    {"e17fd87f-3320-4053-81da-a97149032c26", Engine::Lankila, m6581, "alankila-6581r4ar-3789"},
    {"b540c6b1-b2b6-4f4c-aab2-452cefd73a4a", Engine::Lankila, m6581, "alankila-6581r3-3984-1"},
    {"c3984a58-45fa-4048-b5c0-e581998a85e5", Engine::Lankila, m6581, "alankila-6581r3-3984-2"},
    {"a7ba2106-f5af-405c-a91c-73894d7b49f8", Engine::Lankila, m6581, "lordnightmare-6581r3-4285"},
    {"106c4804-dc25-4866-b6d4-00212fc68234", Engine::Lankila, m6581, "lordnightmare-6581r3-4485"},
    {"3b76ed37-1b2f-4041-aaec-00bef777d7c0", Engine::Lankila, m6581, "lordnightmare-6581r4-1986s"},
    {"3241be20-b9ee-4bae-b3e9-d1fc2b7bcd7a", Engine::Lankila, m6581, "zrx-6581r3-0384"},
    {"c216db72-cdfb-48a3-89ce-cd8b0634b847", Engine::Lankila, m6581, "zrx-6581r3-1984"},
    {"4bd238bd-b0c5-439f-b992-4dcbf622ae49", Engine::Lankila, m6581, "zrx-6581r3-3684"},
    {"7197614f-8940-4c44-a00d-bd01405482a3", Engine::Lankila, m6581, "zrx-6581r3-3985"},
    {"62435c57-730d-42a5-8a55-8c6a063a43b3", Engine::Lankila, m6581, "zrx-6581r4ar-2286"},
    {"762ed005-6e58-49ac-95fd-bd41ce78c349", Engine::Lankila, m6581, "trurl-6581r3-0784"},
    {"4e05f212-3c12-40dd-ad18-d91879d36d20", Engine::Lankila, m6581, "trurl-6581r3-0486s"},
    {"9cb78cd5-cc1a-4753-846a-c339fa859b4a", Engine::Lankila, m6581, "trurl-6581r3-3384"},
    {"80769299-cac4-425f-8942-1fd26e72022d", Engine::Lankila, m6581, "trurl-6581r3-4885"},
    {"94d77ff8-bcf2-4665-a08e-dd3ba7faf776", Engine::Lankila, m6581, "trurl-6581r4ar-3789"},
    {"63b73fbf-1785-4c21-b153-6db2fc8ae836", Engine::Lankila, m6581, "trurl-6581r4ar-4486"},
    {"efdf6f6d-1638-4764-9e22-cf884c4b27b6", Engine::Lankila, m6581, "nata-6581r3-2083"},
    {"15561830-be4f-4304-95a2-92a44350b91f", Engine::Lankila, m6581, "grue-6581r4ar-3488"},
    {"368aa4bf-5e05-442b-8c31-5eff3ed55fa7", Engine::Lankila, m6581, "krullo-6581"},
    {"99792ef6-1193-4ad8-a0d8-178da67a8de7", Engine::Lankila, m6581, "enigma-6581r3-4885"},
    {"0e282fc9-b0aa-4f93-81dd-b8ee17bf03d3", Engine::Lankila, m6581, "enigma-6581r3-1585"},
    {"71d7fb22-89a3-462d-9ebe-670a66789186", Engine::Lankila, m8580, "trurl-8580r5-1489"},
    {"85138aeb-da58-4313-b9d0-8704dc74f502", Engine::Lankila, m8580, "trurl-8580r5-3691"},
    {"294962c2-9995-443e-91a4-f1b03736b5d5", Engine::Grue, m6581, "default"},
    {"5342e3d2-4ada-40c5-90c2-308e0a06f71d", Engine::Grue, m8580, "default"},
    {"9633ad22-abf2-4582-ae5c-074d0db3af1f", Engine::Grue, m8580, "average-8580"},
    {"4ad6b497-c8ff-4ca8-97f9-c0d43db62ab1", Engine::Grue, m8580, "grue-8580r5-5092"},
    {"b53ed136-9b61-4c42-bf5f-702751d19193", Engine::Grue, m8580, "grue-8580r5-3488"},
    {"665a402f-7d4e-4ddb-948f-320a2910782c", Engine::Grue, m8580, "rixa-8580r5-0689"},
    {"5faf154a-c249-4e19-b264-9d75c7e0dc2a", Engine::Grue, m8580, "trurl-8580r5-1489"},
    {"f4ff65b3-1b6f-4889-97fa-a81528e4eed6", Engine::Grue, m6581, "average-6581"},
    {"ee3e0372-96f1-4fc2-876f-8680d4988d74", Engine::Grue, m6581, "grue-6581-1283"},
    {"ddc13779-bce8-41ea-9ecb-5ef0ec8ab15a", Engine::Grue, m6581, "grue-6581-2383"},
    {"f8ca5fc1-9f7b-43df-a75c-247bd995448c", Engine::Grue, m6581, "grue-6581-3284"},
    {"42aed0e0-affb-47c8-938c-20f601d7ac79", Engine::Grue, m6581, "grue-6581-3384"},
    {"5ef5eb52-4abf-42f4-ad55-be048428499d", Engine::Grue, m6581, "grue-6581-3484"},
    {"ececde01-d957-4619-b516-c7dc204f3319", Engine::Grue, m6581, "trurl-6581-0784"},
    {"f1d7dc7b-efe5-4514-ba8d-d502cf88063e", Engine::Grue, m6581, "grue-6581-1185"},
    {"5fa948f2-2769-468e-bfc9-cf3c9ff9a447", Engine::Grue, m6581, "grue-6581-2185"},
    {"ac174d26-3425-411a-920d-84e6f536cb7a", Engine::Grue, m6581, "rixa-6581-0586"},
    {"e060fa6e-f846-4de3-a02a-f27442aa8f78", Engine::Grue, m6581, "rixa-6581r3-4885"},
    {"32042090-3cd9-4641-b9f0-04867508b135", Engine::Grue, m6581, "grue-6581r3-4885"},
    {"edf0b9c6-4d64-4284-805f-8124d696e762", Engine::Grue, m6581, "grue-6581r3-0686"},
    {"d832919e-9452-4bb8-94f8-d8f8a362656f", Engine::Grue, m6581, "grue-6581r4ar-3488"},
    {"a1c9baef-507b-42f1-82d2-ca331ab89627", Engine::Grue, m6581, "grue-6581r4ar-3488-dead"},
    {"58fa4fdb-5672-4dc0-a50d-202fad77b848", Engine::Grue, m6581, "trurl-6581r4ar-5286"},
    {"c210f43d-7b76-4842-b96c-f8f64aeb10aa", Engine::Grue, m6581, "trurl-6581r4ar-4486"},
    {"1135a401-d04f-4fba-882c-64c5a7b120c1", Engine::Grue, m6581, "trurl-6581r4ar-3789"},
    {"c217d53b-d65f-4228-a1ef-44fa50fe2f53", Engine::Grue, m6581, "trurl-6581-4383-sx64"},
    {"f13a1120-91b3-42a6-9d7e-de7fa7a023fd", Engine::Grue, m6581, "trurl-6581-4383"},
    {"eae36bdd-c807-4b76-800a-0416f9d093d2", Engine::Grue, m6581, "trurl-6581r3-4885-c128d"},
    {"f9edefee-8458-4c22-a0da-581f5286c2c2", Engine::Grue, m6581, "trurl-6581-3384"},
    {"1fdf67a8-a13a-4ea6-9eec-f41aeeda268a", Engine::Grue, m6581, "trurl-6581-3084"},
    {"a569e514-12b1-446e-8c2e-2fff386447d3", Engine::Grue, m6581, "trurl-6581r3-4785"},
    {"28c69867-cc56-4eb0-960c-be8238a9188d", Engine::Grue, m6581, "trurl-6581r3-0486s-v13"},
}};

} // namespace

std::span<const ReadyMade> readyMadeList()
{
    return list;
}

const ReadyMade* readyMade(std::string_view id)
{
    const auto it = std::ranges::find(list, id, &ReadyMade::id);
    return it != list.end() ? &*it : nullptr;
}

Profile readyMadeProfile(const ReadyMade& entry)
{
    Profile profile;
    profile.id = entry.id;
    profile.model = entry.model;
    profile.sound = defaultSound(entry.engine);
    const bool is8580 = entry.model == ChipModel::Mos8580;
    if (auto* v = std::get_if<ReSidFpSettings>(&profile.sound.values)) {
        if (is8580) {
            applyPreset(*v, preset8580FromKey(entry.preset).value_or(Preset8580::Default));
        } else {
            applyPreset(*v, preset6581FromKey(entry.preset).value_or(Preset6581::Default));
        }
    } else if (auto* r = std::get_if<ReSidSettings>(&profile.sound.values)) {
        if (is8580) {
            applyPreset(*r, preset8580FromKey(entry.preset).value_or(Preset8580::Default));
        } else {
            applyPreset(*r, preset6581FromKey(entry.preset).value_or(Preset6581::Default));
        }
    } else if (auto* l = std::get_if<LankilaSettings>(&profile.sound.values)) {
        applyLankilaPreset(*l, entry.model,
                           lankilaPresetFromKey(entry.model, entry.preset)
                               .value_or(LankilaPreset::Default));
    } else if (auto* g = std::get_if<GrueSettings>(&profile.sound.values)) {
        applyGruePreset(*g, entry.model,
                        gruePresetFromKey(entry.model, entry.preset).value_or(GruePreset::Default));
    }
    // [PROPOSED] "<engine> · <what>", U+00B7 as the status bar's separator: the picker
    // groups them by engine, but a name alone (a playlist, the log) must still say it.
    const std::string model(modelKey(entry.model));
    std::string what;
    if (entry.preset == "default") {
        what = "Default " + model;
    } else if (entry.engine == Engine::Lankila || entry.engine == Engine::Grue) {
        what = std::string(presetName(profile.sound, entry.model));
    } else {
        // "6581R3 (SOASC)" reads "SOASC 6581R3" here, the engine already being said.
        std::string name(presetName(profile.sound, entry.model));
        what = "SOASC " + name.substr(0, name.find(' '));
    }
    profile.name = std::string(engineName(entry.engine)) + " \xC2\xB7 " + what;
    normalize(profile);
    return profile;
}

std::vector<Profile> readyMadeProfiles()
{
    std::vector<Profile> profiles;
    profiles.reserve(list.size());
    for (const ReadyMade& entry : list) {
        profiles.push_back(readyMadeProfile(entry));
    }
    return profiles;
}

} // namespace flipsid
