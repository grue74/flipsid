// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The ui module without a window: embedded fonts, the theme, and whole frames of the main
// window drawn by ImGui with a stand-in renderer.

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/profiles/profile_store.h>
#include <flipsid/ui/context.h>
#include <flipsid/ui/engine_controls.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/theme.h>

#include "../src/ui/widgets.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace flipsid::ui {
namespace {

// An ImGui context with a pretend platform and renderer, like ImGui's own
// imgui_impl_null backend: textures are marked uploaded, nothing is drawn.
class HeadlessImGui {
public:
    explicit HeadlessImGui(float contentScale = 1.0f)
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
        io.DisplaySize = ImVec2(1280.0f, 800.0f);
        fontsLoaded = setupContext(nullptr, contentScale);
    }

    ~HeadlessImGui() { destroyContext(); }

    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;

    Commands frame(MainWindow& window, const PlayerSnapshot& player = {},
                   const OutputView& output = {}, const ProfilesView& profiles = {})
    {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        const Commands commands = window.draw(player, output, {}, {}, profiles);
        ImGui::Render();
        if (ImDrawData* data = ImGui::GetDrawData(); data && data->Textures) {
            for (ImTextureData* texture : *data->Textures) {
                if (texture->Status == ImTextureStatus_WantDestroy) {
                    texture->SetTexID(ImTextureID_Invalid);
                    texture->SetStatus(ImTextureStatus_Destroyed);
                } else if (texture->Status != ImTextureStatus_OK) {
                    texture->SetTexID(static_cast<ImTextureID>(1));
                    texture->SetStatus(ImTextureStatus_OK);
                }
            }
        }
        return commands;
    }

    bool fontsLoaded = false;
};

TEST_CASE("ui: the embedded fonts load and have the glyphs the UI needs")
{
    HeadlessImGui imgui;
    REQUIRE(imgui.fontsLoaded);
    const Fonts& f = fonts();
    REQUIRE(f.text != nullptr);
    REQUIRE(f.heading != nullptr);
    REQUIRE(f.mono != nullptr);
    CHECK(ImGui::GetIO().Fonts->Fonts[0] == f.text); // the default font

    // Latin-1, Latin Extended-A and UI symbols are in the subsets (DESIGN §5.5).
    for (ImFont* font : {f.text, f.heading, f.mono}) {
        CHECK(font->IsGlyphInFont(ImWchar{'A'}));
        CHECK(font->IsGlyphInFont(ImWchar{0x00e4})); // a with diaeresis
        CHECK(font->IsGlyphInFont(ImWchar{0x0161})); // s with caron
        CHECK(font->IsGlyphInFont(ImWchar{0x2026})); // ellipsis
        CHECK(font->IsGlyphInFont(ImWchar{0x25b6})); // play triangle
    }
}

TEST_CASE("ui: digits have one width (tabular) and the mono font is monospaced")
{
    HeadlessImGui imgui;
    const Fonts& f = fonts();
    ImFontBaked* inter = f.text->GetFontBaked(fonts().textSize);
    CHECK(inter->GetCharAdvance('1') == doctest::Approx(inter->GetCharAdvance('0')));
    CHECK(inter->GetCharAdvance('1') == doctest::Approx(inter->GetCharAdvance('8')));

    ImFontBaked* mono = f.mono->GetFontBaked(fonts().monoSize);
    CHECK(mono->GetCharAdvance('i') == doctest::Approx(mono->GetCharAdvance('W')));
}

TEST_CASE("ui: the theme scales sizes, not the base font size")
{
    HeadlessImGui imgui(1.5f);
    const ImGuiStyle& style = ImGui::GetStyle();
    CHECK(style.FontSizeBase == doctest::Approx(fonts().textSize));
    CHECK(style.FontScaleDpi == doctest::Approx(1.5f));
    CHECK(style.WindowPadding.x == doctest::Approx(15.0f));

    applyTheme(1.0f);
    CHECK(ImGui::GetStyle().FontScaleDpi == doctest::Approx(1.0f));
    CHECK(ImGui::GetStyle().WindowPadding.x == doctest::Approx(10.0f));
}

// A tune as the player would show it: loaded and playing subtune 2 of 3.
PlayerSnapshot playingSnapshot()
{
    auto tune = std::make_shared<TuneInfo>();
    tune->path = "/music/C64Music/MUSICIANS/H/Hubbard_Rob/Commando.sid";
    tune->title = "Commando";
    tune->author = "Rob Hubbard";
    tune->released = "1985 Elite";
    tune->format = "PlaySID one-file format (PSID)";
    tune->formatVersion = 2;
    tune->md5 = "0123456789abcdef0123456789abcdef";
    tune->subtunes = 3;
    tune->startSubtune = 1;
    tune->sidCount = 1;
    tune->chips[0] = TuneInfo::Chip::Mos6581;
    tune->clock = TuneInfo::Clock::Pal;

    PlayerSnapshot s;
    s.tune = tune;
    s.state = PlayState::Playing;
    s.subtune = 2;
    s.positionMs = 83'500;
    s.sampleRate = 48000;
    s.sidCount = 1;
    s.chips[0] = ChipModel::Mos6581;
    s.clock = ClockMode::Pal;
    s.lengthMs = 200'000;
    s.lengthSource = LengthSource::Songlengths;
    s.lengths = std::make_shared<const std::vector<SubtuneLength>>(std::vector<SubtuneLength>{
        {235'594, LengthSource::Songlengths}, {200'000, LengthSource::Songlengths},
        {180'000, LengthSource::Default}});
    s.songEnd.playForever = false;
    return s;
}

OutputView openOutput()
{
    static const AudioDeviceInfo devices[] = {{"a", "Speakers", true}, {"b", "Headphones", false}};
    OutputView view;
    view.devices = devices;
    view.open = true;
    view.deviceName = "Speakers";
    view.backend = "Core Audio";
    view.sampleRate = 48000;
    view.deviceSampleRate = 44100;
    view.channels = 2;
    view.latencyMs = 10;
    view.bufferMs = 150;
    return view;
}

// Presses and releases a key chord over two frames, and returns what the frames asked for.
Commands press(HeadlessImGui& imgui, MainWindow& window, const PlayerSnapshot& player,
               ImGuiKeyChord chord)
{
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiKey key = static_cast<ImGuiKey>(chord & ~ImGuiMod_Mask_);
    const bool shift = (chord & ImGuiMod_Shift) != 0;
    if (shift) {
        io.AddKeyEvent(ImGuiMod_Shift, true);
    }
    io.AddKeyEvent(key, true);
    Commands commands = imgui.frame(window, player);
    io.AddKeyEvent(key, false);
    if (shift) {
        io.AddKeyEvent(ImGuiMod_Shift, false);
    }
    const Commands after = imgui.frame(window, player);
    // Merge the few fields the tests look at; a press fires in one of the two frames.
    commands.playPause |= after.playPause;
    commands.stop |= after.stop;
    if (!commands.playForever) {
        commands.playForever = after.playForever;
    }
    commands.previousSubtune |= after.previousSubtune;
    commands.nextSubtune |= after.nextSubtune;
    if (!commands.seekMs) {
        commands.seekMs = after.seekMs;
    }
    if (!commands.compareProfile) {
        commands.compareProfile = after.compareProfile;
    }
    commands.endCompare |= after.endCompare;
    return commands;
}

TEST_CASE("ui: the main window draws with and without a tune, and docks every panel")
{
    HeadlessImGui imgui;
    MainWindow window;
    for (int i = 0; i < 3; ++i) {
        const Commands commands = imgui.frame(window);
        CHECK_FALSE(commands.openFile);
        CHECK_FALSE(commands.quit);
        CHECK_FALSE(commands.compareProfile.has_value());
        CHECK_FALSE(commands.endCompare);
        CHECK_FALSE(commands.seekMs.has_value());
    }

    PlayerSnapshot snapshot = playingSnapshot();
    for (int i = 0; i < 3; ++i) {
        const Commands commands = imgui.frame(window, snapshot, openOutput());
        CHECK_FALSE(commands.profileDraft.has_value());
        CHECK_FALSE(commands.volume.has_value());
    }
    // The other states, an engine switch, a seek, an error and a closed output draw too.
    snapshot.state = PlayState::Paused;
    snapshot.switchingEngine = true;
    snapshot.requestedEngine.sound = defaultSound(Engine::ReSid);
    imgui.frame(window, snapshot, openOutput());
    snapshot.activity = PlayerActivity::Seeking;
    snapshot.activityProgress = 0.5f;
    snapshot.seekTargetMs = 120'000;
    snapshot.lastError = "Can't load x.sid: the file is empty";
    snapshot.errorCount = 1;
    imgui.frame(window, snapshot, OutputView{});
    // Muted, and turned down: the status bar says so.
    snapshot.muted = true;
    imgui.frame(window, snapshot, openOutput());
    snapshot.muted = false;
    snapshot.volume = 0.5f;
    imgui.frame(window, snapshot, openOutput());

    for (const char* name : {tuneInfoPanelName, enginePanelName, outputPanelName}) {
        CAPTURE(name);
        ImGuiWindow* panel = ImGui::FindWindowByName(name);
        REQUIRE(panel != nullptr);
        CHECK(panel->DockIsActive);
        CHECK(panel->Active);
    }
}

bool anyProfileCommand(const Commands& c)
{
    return c.profileDraft || c.saveProfile || c.saveProfileAs || c.revertProfile ||
           c.removeProfile || c.restoreProfiles || c.defaultProfile || c.unknownChipDefault ||
           c.preferredClock || c.forcedClock || c.compareProfile || c.endCompare || c.stereo;
}

TEST_CASE("ui: the Engine panel edits profiles, and drawing it changes nothing")
{
    HeadlessImGui imgui;
    MainWindow window;
    PlayerSnapshot snapshot = playingSnapshot();
    snapshot.tuneHeard = true;

    // The ready-made profiles, a 6581 one with a preset whose 0.37 isn't a float (the
    // sliders mustn't turn it into an edit), and a custom Lankila 8580 one with the filter
    // off: its fields draw, greyed.
    ProfileSet set;
    Profile r2;
    r2.name = "R2";
    applyPreset(std::get<ReSidFpSettings>(r2.sound.values), Preset6581::R2Soasc);
    const std::string r2Id = set.add(r2);
    Profile custom;
    custom.name = "Custom 8580";
    custom.model = ChipModel::Mos8580;
    custom.sound = defaultSound(Engine::Lankila);
    custom.sound.filter = false;
    editLankila8580(std::get<LankilaSettings>(custom.sound.values), Lankila8580{.k = 6.0, .b = 30.0});
    const std::string customId = set.add(custom);
    set.setDefault(ChipModel::Mos6581, r2Id);

    ProfilesView view;
    view.profiles = &set;
    view.playing.id = r2Id;
    view.playing.name = "R2";
    const auto frame = [&] { return imgui.frame(window, snapshot, openOutput(), view); };
    for (int i = 0; i < 3; ++i) {
        CHECK_FALSE(anyProfileCommand(frame()));
    }
    ImGuiWindow* panel = ImGui::FindWindowByName(enginePanelName);
    REQUIRE(panel != nullptr);
    // A tab behind Tune Info: to the front, as a click on its tab would.
    ImGui::FocusWindow(panel);
    // Defaults starts open, at the top: close it, as a click would, to measure the rest.
    panel->StateStorage.SetInt(panel->GetID("Defaults"), 0);
    for (int i = 0; i < 2; ++i) {
        CHECK_FALSE(anyProfileCommand(frame()));
    }
    const float closed = panel->ContentSize.y;

    // Open "Profiles" (closed at first), "Advanced", "Experimental" (reSIDfp's and reSID's)
    // and "Defaults", as clicks would.
    panel->StateStorage.SetInt(panel->GetID("Profiles"), 1);
    panel->StateStorage.SetInt(panel->GetID("Advanced"), 1);
    panel->StateStorage.SetInt(panel->GetID("Experimental"), 1);
    panel->StateStorage.SetInt(panel->GetID("Defaults"), 1);
    for (const Engine engine : allEngines) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        // As a draft: it's what the panel shows, marked Modified.
        Profile changed = *set.find(r2Id);
        switchEngine(changed.sound, engine);
        if (auto* lankila = std::get_if<LankilaSettings>(&changed.sound.values)) {
            applyLankilaPreset(*lankila, ChipModel::Mos6581,
                               *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
        }
        set.setDraft(changed);
        view.playing.modified = set.modified(r2Id);
        for (int i = 0; i < 3; ++i) {
            CHECK_FALSE(anyProfileCommand(frame()));
        }
        // The advanced rows and the five defaults at least.
        CHECK(panel->ContentSize.y > closed + 5.0f * ImGui::GetFrameHeight());
    }

    // The debug action "advanced" opens Profiles, Advanced and the engine's Experimental:
    // reSID's too since it has one (the resampler and the external filter).
    {
        Profile resid = *set.find(r2Id);
        switchEngine(resid.sound, Engine::ReSid);
        set.setDraft(resid);
        for (const char* section : {"Profiles", "Advanced", "Experimental"}) {
            panel->StateStorage.SetInt(panel->GetID(section), 0);
        }
        window.openAdvanced();
        for (int i = 0; i < 2; ++i) {
            CHECK_FALSE(anyProfileCommand(frame()));
        }
        for (const char* section : {"Profiles", "Advanced", "Experimental"}) {
            CAPTURE(section);
            CHECK(panel->StateStorage.GetInt(panel->GetID(section), 0) == 1);
        }
    }

    // Another tune's profile: the panel follows it. A ready-made one, a comparison and an
    // engine switch draw too.
    for (const std::string_view id : {std::string_view(customId), defaultProfile8580Id}) {
        view.playing.id = id;
        view.playing.comparingId = r2Id;
        view.playing.comparingName = "R2";
        snapshot.switchingEngine = id == defaultProfile8580Id;
        for (int i = 0; i < 2; ++i) {
            CHECK_FALSE(anyProfileCommand(frame()));
        }
    }

    // Its questions draw without answering themselves.
    window.askSaveProfileAs();
    window.askDeleteProfile();
    for (int i = 0; i < 2; ++i) {
        CHECK_FALSE(anyProfileCommand(frame()));
    }
    set.remove(defaultProfile6581Id);
    window.askRestoreProfiles();
    for (int i = 0; i < 2; ++i) {
        CHECK_FALSE(anyProfileCommand(frame()));
    }

    // Without profiles, it says so.
    view = ProfilesView{};
    CHECK_FALSE(anyProfileCommand(frame()));
}

TEST_CASE("ui: the profile picker groups by engine and model")
{
    ProfileSet set;
    Profile mine;
    mine.id = "mine";
    mine.name = "Mine";
    mine.model = ChipModel::Mos8580;
    mine.sound = defaultSound(Engine::ReSid);
    set.add(mine);
    Profile draft = *set.find("3a3403c9-1a2a-47dc-a7a5-c9ded24f207f"); // reSIDfp SOASC 6581R3
    draft.name = "R3, changed";
    set.setDraft(draft);

    const std::vector<PickerRow> rows = profilePickerRows(set, "mine");
    // One header per chip model: 6581, then 8580.
    const auto headers = std::ranges::count_if(rows, [](const PickerRow& row) { return !row.profile; });
    CHECK(headers == 2);
    CHECK(rows.size() == 2 + 67);

    // The engine buttons: one engine's profiles, each model under its header.
    const std::vector<PickerRow> onlyGrue = profilePickerRows(set, "mine", {}, Engine::Grue);
    CHECK(std::ranges::count_if(onlyGrue, [](const PickerRow& row) { return !row.profile; }) == 2);
    CHECK(onlyGrue.size() == 2 + 32); // the reSIDfp-grue ready-made profiles: 26 6581s, 6 8580s
    CHECK(std::ranges::all_of(onlyGrue, [](const PickerRow& row) { return row.engine == Engine::Grue; }));
    const std::vector<PickerRow> resid = profilePickerRows(set, "mine", "mine", Engine::ReSid);
    REQUIRE(resid.size() == 2);
    CHECK(resid[1].profile->id == "mine");
    CHECK(profilePickerRows(set, "mine", "mine", Engine::Lankila).empty());
    REQUIRE(rows[0].profile == nullptr);
    CHECK(rows[0].model == ChipModel::Mos6581);
    CHECK(rows[1].profile->id == defaultProfile6581Id);
    // Every 6581 profile before every 8580 one, and within a model by engine in the
    // panel's order.
    const auto header8580 = std::ranges::find_if(rows.begin() + 1, rows.end(),
                                                 [](const PickerRow& row) { return !row.profile; });
    REQUIRE(header8580 != rows.end());
    CHECK(header8580->model == ChipModel::Mos8580);
    for (auto row = rows.begin(); row != rows.end(); ++row) {
        CHECK(row->model == (row < header8580 ? ChipModel::Mos6581 : ChipModel::Mos8580));
        if (row->profile != nullptr && row + 1 != rows.end() && (row + 1)->profile != nullptr) {
            const auto order = [](Engine engine) { return std::ranges::find(allEngines, engine); };
            CHECK(order(row->engine) <= order((row + 1)->engine));
        }
    }
    // Each profile in its own model's group, in list order.
    const std::size_t at = pickerRowOf(rows, "mine");
    REQUIRE(at < rows.size());
    CHECK(rows[at].playing);
    CHECK(rows[at].engine == Engine::ReSid);
    CHECK(rows[at].model == ChipModel::Mos8580);
    CHECK(rows[at - 1].profile->id == "9ca6a140-db0b-4be7-b5b0-d8a6beb937ea"); // reSID Default 8580
    const std::size_t r3 = pickerRowOf(rows, "3a3403c9-1a2a-47dc-a7a5-c9ded24f207f");
    REQUIRE(r3 < rows.size());
    CHECK(rows[r3].modified);
    CHECK(rows[r3].profile->name == "R3, changed"); // as it plays
    CHECK(pickerRowOf(rows, "nope") == rows.size());

    // A filter keeps matching names, ignoring case, and only their groups' headers.
    const std::vector<PickerRow> grue = profilePickerRows(set, "", "6581r4ar 3488 (GRUE)");
    REQUIRE(grue.size() == 3);
    CHECK(grue[0].profile == nullptr);
    CHECK(grue[1].profile->name == "Lankila \xC2\xB7 6581R4AR 3488 (Grue)");
    CHECK(grue[2].profile->name == "reSIDfp-grue \xC2\xB7 6581R4AR 3488 (Grue)");
    CHECK(profilePickerRows(set, "", "nothing like it").empty());
}

TEST_CASE("ui: the profile picker's keys skip the headers")
{
    ProfileSet set = ProfileSet::empty();
    for (const char* id : {"a", "b", "c"}) {
        Profile profile;
        profile.id = id;
        profile.name = id;
        set.add(profile);
    }
    Profile r;
    r.id = "r";
    r.name = "r";
    r.model = ChipModel::Mos8580;
    r.sound = defaultSound(Engine::ReSid);
    set.add(r);
    // [header 6581] a b c [header 8580] r
    const std::vector<PickerRow> rows = profilePickerRows(set, "");
    REQUIRE(rows.size() == 6);
    CHECK(movePickerCursor(rows, 1, 1) == 2);
    CHECK(movePickerCursor(rows, 3, 1) == 5); // over the header
    CHECK(movePickerCursor(rows, 5, -1) == 3);
    CHECK(movePickerCursor(rows, 5, 1) == 5); // the last stays
    CHECK(movePickerCursor(rows, 1, -1) == 1);
    CHECK(movePickerCursor(rows, 2, 10) == 5);  // a page past the end: the last
    CHECK(movePickerCursor(rows, 3, -10) == 1); // and back: the first
    const int size = static_cast<int>(rows.size());
    CHECK(movePickerCursor(rows, 3, -size) == 1); // Home
    CHECK(movePickerCursor(rows, 1, size) == 5);  // End
    // No cursor yet: Down starts at the first, Up at the last.
    CHECK(movePickerCursor(rows, rows.size(), 1) == 1);
    CHECK(movePickerCursor(rows, rows.size(), -1) == 5);
    // On a header: Down to its group's first, Up to the one before.
    CHECK(movePickerCursor(rows, 4, 1) == 5);
    CHECK(movePickerCursor(rows, 4, -1) == 3);
    CHECK(movePickerCursor(rows, 0, 1) == 1);

    const std::vector<PickerRow> one = profilePickerRows(set, "", "r");
    REQUIRE(one.size() == 2);
    CHECK(movePickerCursor(one, 1, 1) == 1);
    CHECK(movePickerCursor(one, 1, -1) == 1);
    CHECK(movePickerCursor({}, 0, 1) == 0); // nothing to move to
}

TEST_CASE("ui: Compare with's shortcut: the last compared, else the next profile")
{
    ProfileSet set;
    const std::string_view r3 = "3a3403c9-1a2a-47dc-a7a5-c9ded24f207f";
    // The next one after the playing one in the picker, of its model.
    CHECK(compareCandidate(set, defaultProfile6581Id, "") == "dfd74273-da4b-4a0f-8058-7ae86f547200");
    CHECK(compareCandidate(set, defaultProfile6581Id, r3) == std::string(r3));
    // The last compared is the playing one, or gone: the next one.
    CHECK(compareCandidate(set, r3, r3) == "98e81ea4-19bb-4945-ae68-f1dfc143a15b");
    CHECK(compareCandidate(set, r3, "gone") == "98e81ea4-19bb-4945-ae68-f1dfc143a15b");
    // An 8580 one compares with the next 8580 one, wrapping round: the last is
    // reSIDfp-grue's 8580R5 1489 (Trurl).
    CHECK(compareCandidate(set, "85138aeb-da58-4313-b9d0-8704dc74f502", "") ==
          "5342e3d2-4ada-40c5-90c2-308e0a06f71d");
    CHECK(compareCandidate(set, "5342e3d2-4ada-40c5-90c2-308e0a06f71d", "") ==
          "9633ad22-abf2-4582-ae5c-074d0db3af1f");
    CHECK(compareCandidate(set, "5faf154a-c249-4e19-b264-9d75c7e0dc2a", "") ==
          std::string(defaultProfile8580Id));

    const ProfileSet alone = [] {
        ProfileSet only = ProfileSet::empty();
        Profile profile;
        profile.id = "only";
        profile.name = "Only";
        only.add(profile);
        return only;
    }();
    CHECK_FALSE(compareCandidate(alone, "only", "").has_value());
}

TEST_CASE("ui: the engine buttons' tooltips leave ImGui's stacks balanced")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    // Count ImGui's recoverable errors (a font pushed in a window and popped after it
    // ended was one) rather than asserting on them. Only its error tooltip counts them.
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    PlayerSnapshot snapshot = playingSnapshot();
    ProfileSet set;
    Profile profile;
    profile.name = "Mine";
    const std::string id = set.add(profile);
    ProfilesView view;
    view.profiles = &set;
    view.playing.id = id;
    view.playing.name = profile.name;
    const auto frame = [&] {
        imgui.frame(window, snapshot, openOutput(), view);
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    ImGuiWindow* panel = ImGui::FindWindowByName(enginePanelName);
    REQUIRE(panel != nullptr);
    // A tab behind Tune Info: to the front, as a click on its tab would.
    ImGui::FocusWindow(panel);
    // Defaults, open at the top, would push the engine buttons below a 800-pixel window;
    // Profiles, which holds them, starts closed.
    panel->StateStorage.SetInt(panel->GetID("Defaults"), 0);
    panel->StateStorage.SetInt(panel->GetID("Profiles"), 1);
    for (int i = 0; i < 2; ++i) {
        CHECK(frame() == 0);
    }

    // The last segment, reSIDfp-grue's (widgets::segmented() pushes the control's id, then
    // the index).
    const int index = 3;
    const ImGuiID segments = ImHashStr("engine", 0, panel->ID);
    const ImGuiID grue =
        ImHashStr("reSIDfp-grue", 0, ImHashData(&index, sizeof(index), segments));
    const float x = panel->InnerRect.Max.x - 20.0f;
    std::optional<float> over;
    for (float y = panel->InnerRect.Min.y; y < panel->InnerRect.Max.y && !over; y += 4.0f) {
        io.AddMousePosEvent(x, y);
        CHECK(frame() == 0);
        if (ImGui::GetCurrentContext()->HoveredId == grue) {
            over = y;
        }
    }
    REQUIRE(over);
    // Rest there until the tooltip shows, and a while after.
    for (int i = 0; i < 90; ++i) {
        CHECK(frame() == 0);
    }
    ImGuiWindow* tooltip = ImGui::FindWindowByName("##Tooltip_00");
    REQUIRE(tooltip != nullptr);
    CHECK(tooltip->Active);
    // Wrapped, not one line across the window.
    CHECK(tooltip->Size.x < 0.5f * io.DisplaySize.x);
}

// An item the mouse can hover in a window: its id and a point on it.
struct Hoverable {
    ImGuiID id = 0;
    ImVec2 at;
};

// Every item the mouse finds in `window`'s inner rectangle, swept row by row, top first.
// draw() draws a frame.
template <typename Draw>
std::vector<Hoverable> sweepHoverables(ImGuiWindow& window, const Draw& draw)
{
    ImGuiIO& io = ImGui::GetIO();
    const ImRect inner = window.InnerRect;
    const float step = ImGui::GetFontSize() * 1.5f;
    std::vector<Hoverable> found;
    // Inset: the dock's splitters reach a few pixels into the window, and the padding
    // holds no item.
    for (float y = inner.Min.y + 8.0f; y < inner.Max.y - 8.0f; y += 3.0f) {
        for (float x = inner.Min.x + 8.0f; x < inner.Max.x - 8.0f; x += step) {
            io.AddMousePosEvent(x, y);
            draw();
            const ImGuiContext& g = *ImGui::GetCurrentContext();
            // The window itself, or a child of it (the Output panel's device list).
            const ImGuiWindow* hovered = g.HoveredWindow;
            while (hovered != nullptr && hovered != &window &&
                   (hovered->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                hovered = hovered->ParentWindow;
            }
            const ImGuiID id = hovered == &window ? g.HoveredId : 0;
            if (id != 0 && std::ranges::find(found, id, &Hoverable::id) == found.end()) {
                found.push_back({id, ImVec2(x, y)});
            }
        }
    }
    return found;
}

// Rests the mouse on `item` after a rest on an empty spot (which clears ImGui's shared
// tooltip delay), and returns whether a tooltip showed for it. draw() draws a frame and
// returns ImGui's error count for it.
template <typename Draw>
bool tooltipShows(const Hoverable& item, ImVec2 empty, const Draw& draw)
{
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(empty.x, empty.y);
    for (int i = 0; i < 20; ++i) {
        CHECK(draw() == 0);
    }
    const ImGuiWindow* before = ImGui::FindWindowByName("##Tooltip_00");
    CHECK((before == nullptr || !before->Active));
    io.AddMousePosEvent(item.at.x, item.at.y);
    for (int i = 0; i < 40; ++i) {
        CHECK(draw() == 0);
    }
    CHECK(ImGui::GetCurrentContext()->HoveredId == item.id);
    const ImGuiWindow* tooltip = ImGui::FindWindowByName("##Tooltip_00");
    return tooltip != nullptr && tooltip->Active && tooltip->Size.x > 0.0f &&
           tooltip->Size.x < 0.5f * io.DisplaySize.x; // wrapped, not one long line
}

TEST_CASE("ui: every control in the Engine panel has a tooltip")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    // Tall, so that the whole panel fits with every section open and nothing scrolls.
    io.DisplaySize = ImVec2(1280.0f, 3400.0f);
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    const PlayerSnapshot snapshot = playingSnapshot();

    // One profile for each engine and chip: a reSIDfp draft (Modified, Save and Revert),
    // reSID with Fast sampling, and a Lankila 6581 with the filter off (greyed rows, which
    // still have tooltips).
    ProfileSet set;
    std::vector<std::string> ids;
    for (const Engine engine : allEngines) {
        for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            Profile profile;
            profile.name = std::string(engineName(engine)) + " " + std::string(modelKey(model));
            profile.model = model;
            profile.sound = defaultSound(engine);
            if (auto* resid = std::get_if<ReSidSettings>(&profile.sound.values)) {
                resid->fastSampling = model == ChipModel::Mos6581;
            }
            if (engine == Engine::Lankila && model == ChipModel::Mos6581) {
                profile.sound.filter = false;
            }
            ids.push_back(set.add(profile));
        }
    }
    {
        Profile draft = *set.find(ids[0]);
        draft.name = "reSIDfp 6581, changed";
        set.setDraft(draft);
    }

    ProfilesView view;
    view.profiles = &set;
    const auto frame = [&] {
        imgui.frame(window, snapshot, openOutput(), view);
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    ImGuiWindow* panel = ImGui::FindWindowByName(enginePanelName);
    REQUIRE(panel != nullptr);
    // A tab behind Tune Info: to the front, as a click on its tab would.
    ImGui::FocusWindow(panel);
    for (const char* section : {"Defaults", "Profiles", "Advanced", "Experimental"}) {
        panel->StateStorage.SetInt(panel->GetID(section), 1);
    }

    // Each profile, and the first one again while comparing (Back, Edit, Other...).
    std::vector<std::pair<std::string, std::string>> cases;
    for (const std::string& id : ids) {
        cases.emplace_back(id, "");
    }
    cases.emplace_back(ids[0], ids[2]);
    for (const auto& [id, comparing] : cases) {
        CAPTURE(set.playable(id)->name);
        CAPTURE(comparing);
        view.playing.id = id;
        view.playing.comparingId = comparing;
        view.playing.comparingName = comparing.empty() ? "" : "reSID 6581";
        for (int i = 0; i < 3; ++i) {
            CHECK(frame() == 0);
        }
        // Every row fits: nothing scrolls out of the sweep.
        CHECK(panel->ScrollMax.y == 0.0f);
        // In the top padding, clear of the splitters and the first header.
        const ImVec2 empty(panel->InnerRect.Min.x + 8.0f, panel->InnerRect.Min.y + 6.0f);
        const std::vector<Hoverable> items = sweepHoverables(*panel, frame);
        // Defaults' five rows and Restore, the profile rows, Advanced's and Experimental's.
        CHECK(items.size() >= 20);
        for (const Hoverable& item : items) {
            CAPTURE(item.at.x);
            CAPTURE(item.at.y);
            CHECK(tooltipShows(item, empty, frame));
        }
    }

    // Dual SID on: Defaults get the Left chip row (the profile heard, named) and the Right
    // chip row (its picker and Automatic), with tooltips.
    {
        view.playing.id = ids[0];
        view.playing.comparingId = {};
        view.playing.comparingName = {};
        for (int i = 0; i < 3; ++i) {
            CHECK(frame() == 0);
        }
        const std::size_t without = sweepHoverables(*panel, frame).size();
        view.dualSid = true;
        view.dualSidProfile = ids[2];
        view.dualSidAutoName = "reSIDfp 8580";
        for (int i = 0; i < 3; ++i) {
            CHECK(frame() == 0);
        }
        const ImVec2 empty(panel->InnerRect.Min.x + 8.0f, panel->InnerRect.Min.y + 6.0f);
        const std::vector<Hoverable> items = sweepHoverables(*panel, frame);
        CHECK(items.size() >= without + 2);
        for (const Hoverable& item : items) {
            CHECK(tooltipShows(item, empty, frame));
        }
        std::string text;
        imgui.frame(window, snapshot, openOutput(), view);
        ImGui::NewFrame();
        ImGui::LogToBuffer();
        window.draw(snapshot, openOutput(), {}, {}, view);
        text = ImGui::GetCurrentContext()->LogBuffer.c_str();
        ImGui::LogFinish();
        ImGui::EndFrame();
        CHECK(text.find("Left chip") != std::string::npos);
        CHECK(text.find("Right chip") != std::string::npos);
        CHECK(text.find(set.playable(ids[0])->name) != std::string::npos);
        view.dualSid = false;
        view.dualSidProfile = {};
    }

    // The Output panel's last control (Add device, under the device list). It's a tab
    // beside Engine: bring it to the front, as a click on its tab would.
    ImGuiWindow* output = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(output != nullptr);
    ImGui::FocusWindow(output);
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    const std::vector<Hoverable> outputItems = sweepHoverables(*output, frame);
    // Device, Volume, Mute, Stereo, Local output and Add device.
    REQUIRE(outputItems.size() >= 6);
    const Hoverable last = *std::ranges::max_element(
        outputItems, {}, [](const Hoverable& item) { return item.at.y; });
    CHECK(tooltipShows(last, ImVec2(output->InnerRect.Min.x + 8.0f, output->InnerRect.Min.y + 6.0f),
                       frame));
}

// Two Ultimates and two HardSID entries, as the Output panel gets them: the first of each
// kind with everything a row can say.
struct DeviceRows {
    std::vector<UltimateDeviceSettings> ultimates{2};
    std::vector<UsbSidDeviceSettings> usbSids{2};
    std::vector<std::string> ultimateWarnings{"firmware 3.14e is older than 3.15a"};
    std::vector<std::string> usbSidWarnings{
        "SID 2 is a 8580 in the tune, and plays on the 6581 in socket 2."};
    std::vector<OutputView::UltimateDevice> ultimateItems;
    std::vector<OutputView::UsbSidDevice> usbSidItems;

    DeviceRows()
    {
        ultimates[0].id = "a";
        ultimates[0].name = "Party C64";
        ultimates[0].host = "192.168.1.64";
        ultimates[0].active = true;
        ultimates[0].product = "Ultimate II+";
        ultimates[0].firmware = "3.14e";
        ultimates[1].id = "b";
        ultimates[1].host = "u64.local";
        usbSids[0].id = "c";
        usbSids[0].name = "4U 6581";
        usbSids[0].active = true;
        usbSids[0].sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::None,
                              UsbSidChip::None};
        usbSids[1].id = "d";
        usbSids[1].sockets = {UsbSidChip::None, UsbSidChip::None, UsbSidChip::Mos6581,
                              UsbSidChip::Mos8580};
        refresh();
    }

    // The views, after the settings changed.
    void refresh()
    {
        ultimateItems.assign(ultimates.size(), {});
        for (std::size_t i = 0; i < ultimates.size(); ++i) {
            ultimateItems[i].settings = &ultimates[i];
        }
        if (!ultimateItems.empty()) {
            ultimateItems[0].state = "Failed";
            ultimateItems[0].message = "HTTP 403: Forbidden (password?)";
            ultimateItems[0].warnings = ultimateWarnings;
            ultimateItems[0].problem = true;
        }
        usbSidItems.assign(usbSids.size(), {});
        for (std::size_t i = 0; i < usbSids.size(); ++i) {
            usbSidItems[i].settings = &usbSids[i];
            usbSidItems[i].facts = "HardSID 4U, sockets - - 6581 8580";
        }
        if (!usbSidItems.empty()) {
            usbSidItems[0].state = "Playing";
            usbSidItems[0].facts = "HardSID 4U, USB 0-1.2, sockets 6581 6581 - -";
            usbSidItems[0].plan = "SID 1 (6581) on socket 1, SID 2 (8580) on socket 2";
            usbSidItems[0].warnings = usbSidWarnings;
            usbSidItems[0].test = "Test: the unit answers.";
            usbSidItems[0].testNote = "Test: the unit answers";
        }
    }

    OutputView view()
    {
        OutputView output = openOutput();
        output.ultimateDevices = ultimateItems;
        output.usbSidDevices = usbSidItems;
        output.ultimateActive = true;
        return output;
    }
};

// The Output panel's device list: a child window of the panel.
ImGuiWindow* deviceListOf(const ImGuiWindow& panel)
{
    for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
        if (window->ParentWindow == &panel && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0 &&
            std::string_view(window->Name).find("##outputDevices") != std::string_view::npos) {
            return window;
        }
    }
    return nullptr;
}

// By rows, top first, and from the left within a row.
std::vector<Hoverable> byRow(std::vector<Hoverable> items)
{
    std::sort(items.begin(), items.end(), [](const Hoverable& l, const Hoverable& r) {
        return l.at.y != r.at.y ? l.at.y < r.at.y : l.at.x < r.at.x;
    });
    return items;
}

TEST_CASE("ui: the Output panel's devices: every control has a tooltip")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f); // nothing scrolls
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    const OutputView output = rows.view();

    std::optional<Commands> last;
    const auto frame = [&] {
        last = imgui.frame(window, snapshot, output, ProfilesView{});
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    // A tab beside Engine: to the front, as a click on its tab would.
    ImGuiWindow* panel = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(panel != nullptr);
    ImGui::FocusWindow(panel);
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    CHECK(panel->ScrollMax.y == 0.0f);
    // One list for both kinds, and it never scrolls by itself: the panel does.
    ImGuiWindow* list = deviceListOf(*panel);
    REQUIRE(list != nullptr);
    CHECK(list->ScrollMax.y == 0.0f);
    const ImVec2 empty(panel->InnerRect.Min.x + 8.0f, panel->InnerRect.Min.y + 6.0f);
    const std::vector<Hoverable> found = sweepHoverables(*panel, frame);
    // Device, Volume, Mute, Stereo, Fade out and its Times, Local output; per device the switch, Edit, Test,
    // Remove, and a HardSID's Debug; Add device.
    CHECK(found.size() >= 22);
    for (const Hoverable& item : found) {
        CAPTURE(item.at.x);
        CAPTURE(item.at.y);
        CHECK(tooltipShows(item, empty, frame));
    }
    // Hovering and resting asked for nothing.
    CHECK_FALSE(last->usbSidDevices);
    CHECK_FALSE(last->checkUsbSid);
    CHECK_FALSE(last->ultimateDevices);
}

// A frame's text so far, from ImGui's own log capture. ImGui ends its lines with CR LF on
// Windows (IM_NEWLINE); the tests look for LF.
std::string loggedText()
{
    std::string text = ImGui::GetCurrentContext()->LogBuffer.c_str();
    std::erase(text, '\r');
    return text;
}

TEST_CASE("ui: a HardSID row says a test's result after its state, and a measurement below (#342)")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f);
    io.ConfigErrorRecoveryEnableAssert = false;
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    std::string text; // the last frame's
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            const OutputView output = rows.view();
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
            window.draw(snapshot, output, {}, {}, ProfilesView{});
            text = loggedText();
            ImGui::LogFinish();
            ImGui::Render();
            CHECK(ImGui::GetCurrentContext()->ErrorCountCurrentFrame == 0);
        }
    };
    frames(3);
    ImGuiWindow* panel = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(panel != nullptr);
    ImGui::FocusWindow(panel);
    frames(3);
    // The line a text is on.
    const auto lineOf = [&](std::string_view what) {
        const std::size_t at = text.find(what);
        if (at == std::string::npos) {
            return std::string();
        }
        const std::size_t begin = text.rfind('\n', at);
        const std::size_t end = text.find('\n', at);
        return text.substr(begin == std::string::npos ? 0 : begin + 1,
                           end == std::string::npos ? end : end - (begin + 1));
    };

    // After the state, on the row's first line; the editor's sentence isn't the row's.
    std::string line = lineOf("Test: the unit answers");
    CHECK(line.find("4U 6581") != std::string::npos);
    CHECK(line.find("Playing \xC2\xB7 Test: the unit answers") != std::string::npos);
    CHECK(text.find("Test: the unit answers.") == std::string::npos);

    // 30 s later the app's note is empty: the state alone.
    rows.usbSidItems[0].testNote = {};
    frames(2);
    CHECK(text.find("Test: the unit answers") == std::string::npos);
    CHECK(text.find("\xC2\xB7 Test") == std::string::npos);
    CHECK(lineOf("4U 6581").find("Playing") != std::string::npos);

    // An entry that isn't ticked has no state: the note alone, without the dot.
    rows.usbSidItems[1].testNote = "Test failed: not connected";
    rows.usbSidItems[1].testFailed = true;
    frames(2);
    line = lineOf("Test failed: not connected");
    CHECK(line.find("HardSID") != std::string::npos);
    CHECK(line.find("\xC2\xB7") == std::string::npos);
    rows.usbSidItems[1].testNote = {};
    rows.usbSidItems[1].testFailed = false;

    // A note the panel is too narrow for goes under the name, whole.
    const std::string longNote = "Socket 2 test failed: " + std::string(400, 'w');
    rows.usbSidItems[0].testNote = longNote;
    frames(2);
    CHECK(text.find("Socket 2 test failed: www") != std::string::npos);
    CHECK(lineOf("Socket 2 test failed").find("4U 6581") == std::string::npos);
    CHECK(panel->ScrollMax.x == 0.0f);
    rows.usbSidItems[0].testNote = {};

    // A clock measurement keeps its own line under the row, with no note.
    rows.usbSidItems[0].calibration = "The unit's clock runs 46 ppm slow (\xC2\xB1" "4 ppm).";
    rows.usbSidItems[0].test = rows.usbSidItems[0].calibration;
    frames(2);
    line = lineOf("The unit's clock runs 46 ppm slow");
    CHECK_FALSE(line.empty());
    CHECK(line.find("4U 6581") == std::string::npos);
}

// The window of a HardSID entry's Debug button, whatever its title says.
ImGuiWindow* usbSidDebugWindow()
{
    for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
        if (std::string_view(window->Name).ends_with(usbSidDebugWindowId)) {
            return window;
        }
    }
    return nullptr;
}

// The View menu's tab group (#471) a window is a tab of; an empty one when none.
MainWindow::TabGroup groupOf(const MainWindow& window, const char* name)
{
    for (const MainWindow::TabGroup& group : window.tabGroups()) {
        if (std::ranges::find(group.tabs, name) != group.tabs.end()) {
            return group;
        }
    }
    return {};
}

// Hides or shows the group `name` is a tab of, as View > <group> > All does.
void showGroupOf(MainWindow& window, const char* name, bool show)
{
    window.showGroup(groupOf(window, name).node, show);
}

// The ini file of a run in which the Debug window was dragged out of its tab and left
// floating at 40,60.
std::string iniWithFloatingUsbSidDebug()
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f);
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            window.draw(snapshot, rows.view(), {}, {}, ProfilesView{});
            ImGui::Render();
        }
    };
    frames(3);
    window.openUsbSidDebug("c");
    frames(3);
    ImGui::DockBuilderDockWindow(usbSidDebugWindowId, 0);
    frames(2);
    ImGuiWindow* debug = usbSidDebugWindow();
    REQUIRE(debug != nullptr);
    ImGui::SetWindowPos(debug, ImVec2(40.0f, 60.0f));
    frames(2);
    return ImGui::SaveIniSettingsToMemory();
}

TEST_CASE("ui: a HardSID row's Debug opens a dockable window with one value a line (#342)")
{
    // A place of its own in the ini file, floating: it is left there, not docked (the
    // first open without one is the next test's).
    const std::string ini = iniWithFloatingUsbSidDebug();
    REQUIRE(ini.find("usbSidDebugTab]\nPos=40,60\n") != std::string::npos);
    HeadlessImGui imgui;
    ImGui::LoadIniSettingsFromMemory(ini.c_str(), ini.size());
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f);
    io.ConfigErrorRecoveryEnableAssert = false;
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    using Value = OutputView::UsbSidDevice::DebugValue;
    const std::vector<Value> values = {{"State", "Playing"}, {"Queue", "98 ms"}, {"Writes", "123456"}};
    std::string text; // the last frame's
    Commands last;
    const auto frame = [&] {
        // As the app does: the values of the entry whose window is open, and no other's.
        OutputView output = rows.view();
        std::vector<OutputView::UsbSidDevice> items(output.usbSidDevices.begin(), output.usbSidDevices.end());
        for (OutputView::UsbSidDevice& item : items) {
            if (item.settings->id == window.usbSidDebugDevice()) {
                item.debug = values;
            }
        }
        output.usbSidDevices = items;
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
        last = window.draw(snapshot, output, {}, {}, ProfilesView{});
        text = loggedText();
        ImGui::LogFinish();
        ImGui::Render();
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            CHECK(frame() == 0);
        }
    };
    frames(3);
    ImGuiWindow* panel = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(panel != nullptr);
    ImGui::FocusWindow(panel);
    frames(3);
    // Closed until asked for, and then nothing of it is drawn or wanted.
    CHECK(window.usbSidDebugDevice().empty());
    CHECK(usbSidDebugWindow() == nullptr);
    CHECK(text.find("(debug)") == std::string::npos);

    // The first HardSID row's buttons: Edit, Test, Debug, Remove (an Ultimate's are three).
    ImGuiWindow* list = deviceListOf(*panel);
    REQUIRE(list != nullptr);
    std::vector<Hoverable> buttons;
    {
        const std::vector<Hoverable> found = byRow(sweepHoverables(*panel, frame));
        for (std::size_t i = 0; i < found.size() && buttons.empty(); ++i) {
            const auto sameRow = [&](const Hoverable& item) { return item.at.y == found[i].at.y; };
            if (found[i].at.y >= list->Pos.y && std::ranges::count_if(found, sameRow) == 4) {
                buttons.assign(found.begin() + static_cast<std::ptrdiff_t>(i),
                               found.begin() + static_cast<std::ptrdiff_t>(i + 4));
            }
        }
    }
    REQUIRE(buttons.size() == 4);
    io.AddMousePosEvent(buttons[2].at.x, buttons[2].at.y);
    frames(2);
    io.AddMouseButtonEvent(0, true);
    frames(1);
    io.AddMouseButtonEvent(0, false);
    frames(3);
    // The button asks the app for nothing: the window is the UI's own.
    CHECK_FALSE(last.checkUsbSid);
    CHECK_FALSE(last.usbSidDevices);
    CHECK(window.usbSidDebugDevice() == "c");
    ImGuiWindow* debug = usbSidDebugWindow();
    REQUIRE(debug != nullptr);
    CHECK(debug->Active);
    CHECK(std::string_view(debug->Name) == "4U 6581 (debug)###usbSidDebugTab");
    CHECK(text.find("4U 6581 (debug)\n") != std::string::npos);
    // Floating where the ini file has it, and free to dock; not one of the layout's panels.
    CHECK((debug->Flags & ImGuiWindowFlags_NoDocking) == 0);
    CHECK_FALSE(debug->DockIsActive);
    CHECK(debug->DockId == 0);
    CHECK(debug->Pos.x == 40.0f);
    CHECK(debug->Pos.y == 60.0f);
    CHECK(ImGui::GetCurrentContext()->NavWindow == debug); // in front
    for (const auto& [name, shown] : window.panelVisibility()) {
        CAPTURE(name);
        CHECK(name.find("debug") == std::string::npos);
    }
    // One value a line: its name, then the value.
    for (const Value& value : values) {
        CAPTURE(value.name);
        CHECK(text.find("\n| " + std::string(value.name) + " | " + std::string(value.value) + " |")
              != std::string::npos);
    }

    // A renamed entry: the same window under its new name.
    rows.usbSids[0].name = "Studio 4U";
    frames(2);
    CHECK(usbSidDebugWindow() == debug);
    CHECK(text.find("Studio 4U (debug)\n") != std::string::npos);

    // Another row's Debug (the debug action's way in): the one window follows it.
    window.openUsbSidDebug("d");
    frames(2);
    CHECK(window.usbSidDebugDevice() == "d");
    CHECK(usbSidDebugWindow() == debug);
    CHECK(text.find("HardSID 4U (debug)\n") != std::string::npos);
    CHECK(text.find("| Queue | 98 ms |") != std::string::npos);

    // Its entry removed: the window goes, and nothing is asked of the app any more.
    rows.usbSids.pop_back();
    rows.refresh();
    frames(2);
    CHECK(window.usbSidDebugDevice().empty());
    CHECK_FALSE(debug->Active);
    CHECK(text.find("(debug)") == std::string::npos);

    // Closed by its own button too.
    window.openUsbSidDebug("c");
    frames(2);
    REQUIRE(debug->Active);
    CHECK(window.usbSidDebugDevice() == "c");
    const ImVec2 close(debug->Pos.x + debug->Size.x - ImGui::GetFontSize() * 0.9f,
                       debug->Pos.y + debug->TitleBarHeight * 0.5f);
    io.AddMousePosEvent(close.x, close.y);
    frames(2);
    io.AddMouseButtonEvent(0, true);
    frames(1);
    io.AddMouseButtonEvent(0, false);
    frames(3);
    CHECK(window.usbSidDebugDevice().empty());
    CHECK_FALSE(debug->Active);
    // And opened again by the row's button, in front, where it was.
    ImGui::FocusWindow(panel);
    frames(2);
    io.AddMousePosEvent(buttons[2].at.x, buttons[2].at.y);
    frames(2);
    io.AddMouseButtonEvent(0, true);
    frames(1);
    io.AddMouseButtonEvent(0, false);
    frames(3);
    CHECK(window.usbSidDebugDevice() == "c");
    CHECK(debug->Active);
    CHECK(debug->DockId == 0);
    CHECK(ImGui::GetCurrentContext()->NavWindow == debug);
    // The button again with the window open and in front (floating clear of the row):
    // it stays open and in front, the button doesn't toggle.
    REQUIRE_FALSE(debug->Rect().Contains(buttons[2].at));
    io.AddMousePosEvent(buttons[2].at.x, buttons[2].at.y);
    frames(2);
    io.AddMouseButtonEvent(0, true);
    frames(1);
    CHECK(ImGui::GetCurrentContext()->NavWindow != debug); // the click took the focus
    io.AddMouseButtonEvent(0, false);
    frames(3);
    CHECK(window.usbSidDebugDevice() == "c");
    CHECK(debug->Active);
    CHECK(ImGui::GetCurrentContext()->NavWindow == debug);
    // And asked for by the debug action's way in.
    window.openUsbSidDebug("c");
    frames(2);
    CHECK(window.usbSidDebugDevice() == "c");
    CHECK(debug->Active);
    io.AddMousePosEvent(close.x, close.y);
    frames(2);
    io.AddMouseButtonEvent(0, true);
    frames(1);
    io.AddMouseButtonEvent(0, false);
    frames(3);
    CHECK(window.usbSidDebugDevice().empty());
    // An id nobody has opens nothing.
    window.openUsbSidDebug("nobody");
    frames(2);
    CHECK(window.usbSidDebugDevice().empty());
}

// The tab in front of a docked window's node.
ImGuiID selectedTabOf(const ImGuiWindow& window)
{
    return window.DockNode != nullptr && window.DockNode->TabBar != nullptr
               ? window.DockNode->TabBar->SelectedTabId : 0;
}

TEST_CASE("ui: the HardSID Debug window is a tab after Output at first, and Debug brings it in front")
{
    HeadlessImGui imgui;
    // The floating place the first build of #342 saved, under the id it had then: it
    // doesn't count as a place of the window's.
    const std::string_view stale = "[Window][usbSidDebug]\nPos=416,133\nSize=616,874\nCollapsed=0\n";
    ImGui::LoadIniSettingsFromMemory(stale.data(), stale.size());
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f);
    io.ConfigErrorRecoveryEnableAssert = false;
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    Commands last;
    const auto frame = [&] {
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        last = window.draw(snapshot, rows.view(), {}, {}, ProfilesView{});
        ImGui::Render();
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            CHECK(frame() == 0);
        }
    };
    frames(3);
    ImGuiWindow* output = ImGui::FindWindowByName(outputPanelName);
    ImGuiWindow* tuneInfo = ImGui::FindWindowByName(tuneInfoPanelName);
    ImGuiWindow* browser = ImGui::FindWindowByName(browserPanelName);
    REQUIRE(output != nullptr);
    REQUIRE(tuneInfo != nullptr);
    REQUIRE(browser != nullptr);
    REQUIRE(output->DockNode != nullptr);
    // The default layout: Tune Info in front of the right column, the window closed.
    CHECK(selectedTabOf(*output) == tuneInfo->TabId);
    CHECK(usbSidDebugWindow() == nullptr);
    CHECK(ImGui::FindWindowSettingsByID(ImHashStr(usbSidDebugWindowId)) == nullptr);

    // The first open ever: a tab of Output's node, the last one, and the one in front.
    window.openUsbSidDebug("c");
    frames(3);
    ImGuiWindow* debug = usbSidDebugWindow();
    REQUIRE(debug != nullptr);
    CHECK(std::string_view(debug->Name) == "4U 6581 (debug)###usbSidDebugTab");
    CHECK(debug->Active);
    CHECK(debug->DockIsActive);
    CHECK(debug->DockId == output->DockId);
    REQUIRE(debug->DockNode == output->DockNode);
    CHECK(selectedTabOf(*debug) == debug->TabId);
    CHECK_FALSE(debug->Hidden);
    {
        const ImGuiTabBar* bar = debug->DockNode->TabBar;
        REQUIRE(bar != nullptr);
        std::vector<ImGuiTabItem> tabs(bar->Tabs.begin(), bar->Tabs.end());
        std::ranges::sort(tabs, {}, &ImGuiTabItem::Offset);
        REQUIRE(tabs.size() == 4);
        CHECK(tabs[0].ID == tuneInfo->TabId);
        CHECK(tabs[2].ID == output->TabId);
        CHECK(tabs[3].ID == debug->TabId);
    }
    // The player's keys aren't the window's: with the focus in it they still work (F,
    // play forever: Space is refused while an Ultimate plays, as in these rows).
    CHECK(ImGui::GetCurrentContext()->NavWindow == debug);
    CHECK_FALSE(io.WantTextInput);
    {
        bool playForever = false;
        io.AddKeyEvent(ImGuiKey_F, true);
        CHECK(frame() == 0);
        playForever = playForever || last.playForever;
        io.AddKeyEvent(ImGuiKey_F, false);
        CHECK(frame() == 0);
        playForever = playForever || last.playForever;
        CHECK(playForever);
        CHECK(ImGui::GetCurrentContext()->NavWindow == debug);
        CHECK(window.usbSidDebugDevice() == "c");
    }

    // It stays in front by itself, and no later frame takes the focus back to it.
    ImGui::FocusWindow(output);
    frames(4);
    CHECK(selectedTabOf(*debug) == output->TabId);
    CHECK(window.usbSidDebugDevice() == "c"); // still open, behind Output
    CHECK(debug->Hidden);

    // The row's Debug button, with Output in front: its tab is selected.
    {
        ImGuiWindow* list = deviceListOf(*output);
        REQUIRE(list != nullptr);
        std::vector<Hoverable> buttons;
        const std::vector<Hoverable> found = byRow(sweepHoverables(*output, frame));
        for (std::size_t i = 0; i < found.size() && buttons.empty(); ++i) {
            const auto sameRow = [&](const Hoverable& item) { return item.at.y == found[i].at.y; };
            if (found[i].at.y >= list->Pos.y && std::ranges::count_if(found, sameRow) == 4) {
                buttons.assign(found.begin() + static_cast<std::ptrdiff_t>(i),
                               found.begin() + static_cast<std::ptrdiff_t>(i + 4));
            }
        }
        REQUIRE(buttons.size() == 4);
        CHECK(selectedTabOf(*debug) == output->TabId);
        io.AddMousePosEvent(buttons[2].at.x, buttons[2].at.y);
        frames(2);
        io.AddMouseButtonEvent(0, true);
        frames(1);
        io.AddMouseButtonEvent(0, false);
        frames(3);
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }
    CHECK(window.usbSidDebugDevice() == "c");
    CHECK(debug->DockNode == output->DockNode);
    CHECK(selectedTabOf(*debug) == debug->TabId);
    CHECK_FALSE(debug->Hidden);
    // Asked for again while in front: nothing changes, and it isn't closed.
    window.openUsbSidDebug("c");
    frames(3);
    CHECK(window.usbSidDebugDevice() == "c");
    CHECK(selectedTabOf(*debug) == debug->TabId);

    // Closed (its entry gone) and opened again: the same place, in front again.
    window.openUsbSidDebug("d");
    frames(2);
    CHECK(std::string_view(debug->Name) == "HardSID 4U (debug)###usbSidDebugTab");
    rows.usbSids.pop_back();
    rows.refresh();
    frames(3);
    CHECK(window.usbSidDebugDevice().empty());
    CHECK_FALSE(debug->Active);
    ImGui::FocusWindow(tuneInfo);
    frames(2);
    CHECK(selectedTabOf(*output) == tuneInfo->TabId);
    window.openUsbSidDebug("c");
    frames(3);
    CHECK(debug->Active);
    CHECK(debug->DockId == output->DockId);
    CHECK(selectedTabOf(*debug) == debug->TabId);

    // Moved by the user (here: to the Browser's node): the default place isn't forced
    // back, not on a click and not after it was closed.
    REQUIRE(browser->DockId != 0);
    REQUIRE(browser->DockId != output->DockId);
    ImGui::DockBuilderDockWindow(usbSidDebugWindowId, browser->DockId);
    frames(3);
    CHECK(debug->DockId == browser->DockId);
    window.openUsbSidDebug("c");
    frames(3);
    CHECK(debug->DockId == browser->DockId);
    CHECK(selectedTabOf(*debug) == debug->TabId);
    rows.usbSids.clear();
    rows.refresh();
    frames(3);
    CHECK_FALSE(debug->Active);
    rows = DeviceRows{};
    rows.refresh();
    window.openUsbSidDebug("c");
    frames(3);
    CHECK(debug->Active);
    CHECK(debug->DockId == browser->DockId);
    CHECK(selectedTabOf(*debug) == debug->TabId);

    // View > Reset Layout: back after Output with the panels.
    window.resetLayout();
    frames(3);
    CHECK(debug->Active);
    CHECK(debug->DockId == output->DockId);
    CHECK(debug->DockId != browser->DockId);
    {
        const ImGuiTabBar* bar = debug->DockNode->TabBar;
        REQUIRE(bar != nullptr);
        std::vector<ImGuiTabItem> tabs(bar->Tabs.begin(), bar->Tabs.end());
        std::ranges::sort(tabs, {}, &ImGuiTabItem::Offset);
        REQUIRE(tabs.size() == 4);
        CHECK(tabs[2].ID == output->TabId);
        CHECK(tabs[3].ID == debug->TabId);
    }
}

TEST_CASE("ui: the HardSID Debug window floats at first when the Output panel isn't docked")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f);
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            window.draw(snapshot, rows.view(), {}, {}, ProfilesView{});
            ImGui::Render();
        }
    };
    frames(3);
    ImGuiWindow* output = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(output != nullptr);
    ImGui::DockBuilderDockWindow(outputPanelName, 0); // pulled out of the column
    frames(3);
    REQUIRE(output->DockId == 0);
    window.openUsbSidDebug("c");
    frames(3);
    ImGuiWindow* debug = usbSidDebugWindow();
    REQUIRE(debug != nullptr);
    CHECK(debug->Active);
    CHECK(debug->DockId == 0);
    CHECK_FALSE(debug->DockIsActive);
    CHECK(ImGui::GetCurrentContext()->NavWindow == debug);
}

TEST_CASE("ui: the HardSID Debug window floats at first while the Output panel is closed")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f);
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            window.draw(snapshot, rows.view(), {}, {}, ProfilesView{});
            ImGui::Render();
        }
    };
    frames(3);
    ImGuiWindow* output = ImGui::FindWindowByName(outputPanelName);
    ImGuiWindow* tuneInfo = ImGui::FindWindowByName(tuneInfoPanelName);
    REQUIRE(output != nullptr);
    REQUIRE(tuneInfo != nullptr);
    // Output closed, its column still there with Tune Info and Engine: no tab in it.
    window.setPanelVisibility({{outputPanelName, false}});
    frames(3);
    REQUIRE_FALSE(output->Active);
    REQUIRE(output->DockId != 0); // it remembers its node
    window.openUsbSidDebug("c");
    frames(3);
    ImGuiWindow* debug = usbSidDebugWindow();
    REQUIRE(debug != nullptr);
    CHECK(debug->Active);
    CHECK(debug->DockId == 0);
    CHECK_FALSE(debug->DockIsActive);
    CHECK(tuneInfo->DockIsActive);
    CHECK(groupOf(window, tuneInfoPanelName).anyShown());
    // Floating, it's a group of its own in the View menu.
    CHECK(groupOf(window, usbSidDebugWindowId).tabs.size() == 1);
    CHECK(groupOf(window, usbSidDebugWindowId).node != groupOf(window, tuneInfoPanelName).node);
}

TEST_CASE("ui: the HardSID Debug window floats at first while the info column is hidden")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f);
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            window.draw(snapshot, rows.view(), {}, {}, ProfilesView{});
            ImGui::Render();
        }
    };
    frames(3);
    ImGuiWindow* tuneInfo = ImGui::FindWindowByName(tuneInfoPanelName);
    ImGuiWindow* playlist = ImGui::FindWindowByName(playlistPanelName);
    REQUIRE(tuneInfo != nullptr);
    REQUIRE(playlist != nullptr);
    showGroupOf(window, tuneInfoPanelName, false);
    frames(3);
    REQUIRE_FALSE(groupOf(window, tuneInfoPanelName).anyShown());
    const float wide = playlist->Size.x;
    // The debug action's way in (the row's button is hidden with Output): no tab that
    // would bring the hidden column back.
    window.openUsbSidDebug("c");
    frames(3);
    ImGuiWindow* debug = usbSidDebugWindow();
    REQUIRE(debug != nullptr);
    CHECK(debug->Active);
    CHECK(debug->DockId == 0);
    CHECK_FALSE(groupOf(window, tuneInfoPanelName).anyShown());
    CHECK_FALSE(tuneInfo->Active);
    CHECK(playlist->Size.x == doctest::Approx(wide));
}

TEST_CASE("ui: the HardSID Debug window as a tab of the info column is hidden and shown with its group")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f);
    io.ConfigErrorRecoveryEnableAssert = false;
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            window.draw(snapshot, rows.view(), {}, {}, ProfilesView{});
            ImGui::Render();
            CHECK(ImGui::GetCurrentContext()->ErrorCountCurrentFrame == 0);
        }
    };
    frames(3);
    ImGuiWindow* output = ImGui::FindWindowByName(outputPanelName);
    ImGuiWindow* tuneInfo = ImGui::FindWindowByName(tuneInfoPanelName);
    ImGuiWindow* playlist = ImGui::FindWindowByName(playlistPanelName);
    ImGuiWindow* browser = ImGui::FindWindowByName(browserPanelName);
    REQUIRE(output != nullptr);
    REQUIRE(tuneInfo != nullptr);
    REQUIRE(playlist != nullptr);
    REQUIRE(browser != nullptr);
    window.setPanelVisibility({{enginePanelName, false}});
    window.openUsbSidDebug("c");
    frames(3);
    ImGuiWindow* debug = usbSidDebugWindow();
    REQUIRE(debug != nullptr);
    REQUIRE(debug->DockId == output->DockId);
    REQUIRE(selectedTabOf(*debug) == debug->TabId);
    const float narrow = playlist->Size.x;
    // The View menu's group of the column: Tune Info, Engine (hidden), Output and the
    // Debug tab, in tab order.
    {
        const MainWindow::TabGroup group = groupOf(window, usbSidDebugWindowId);
        REQUIRE(group.tabs.size() == 4);
        CHECK(group.tabs[0] == tuneInfoPanelName);
        CHECK(group.tabs[1] == enginePanelName);
        CHECK(group.tabs[2] == outputPanelName);
        CHECK(group.tabs[3] == usbSidDebugWindowId);
        CHECK(group.shown == std::vector<bool>{true, false, true, true});
        CHECK_FALSE(group.allShown());
        CHECK(group.anyShown());
        CHECK_FALSE(group.floating);
    }

    // The group hidden: the Debug tab goes with the panels, the column closes, and the
    // app is asked for no values meanwhile.
    showGroupOf(window, tuneInfoPanelName, false);
    CHECK_FALSE(groupOf(window, tuneInfoPanelName).anyShown());
    CHECK(window.usbSidDebugDevice().empty());
    frames(3);
    CHECK_FALSE(debug->Active);
    CHECK_FALSE(output->Active);
    CHECK(playlist->Size.x > narrow * 1.2f);
    // Still listed, by the node its tabs remember.
    CHECK(groupOf(window, tuneInfoPanelName).tabs.size() == 4);
    CHECK_FALSE(groupOf(window, tuneInfoPanelName).anyShown());
    // Shown again: the panels that were open, and the tab, where and as it was.
    showGroupOf(window, tuneInfoPanelName, true);
    frames(3);
    CHECK(groupOf(window, tuneInfoPanelName).anyShown());
    CHECK(window.usbSidDebugDevice() == "c");
    CHECK(debug->Active);
    CHECK(debug->DockId == output->DockId);
    CHECK(selectedTabOf(*debug) == debug->TabId);
    CHECK(output->Active);
    CHECK_FALSE(window.panelVisibility().at(enginePanelName));
    CHECK(playlist->Size.x == doctest::Approx(narrow));

    // Opened while the group is hidden, by the debug action: its saved place is in the
    // column, so the column is back with that tab alone.
    showGroupOf(window, tuneInfoPanelName, false);
    frames(3);
    REQUIRE(window.usbSidDebugDevice().empty());
    window.openUsbSidDebug("d");
    frames(3);
    CHECK(debug->Active);
    CHECK(debug->DockId == output->DockId);
    CHECK_FALSE(output->Active);
    CHECK(groupOf(window, tuneInfoPanelName).anyShown());
    // All hides it, and then brings back the panels hidden before it and the window.
    showGroupOf(window, tuneInfoPanelName, false);
    frames(3);
    CHECK_FALSE(groupOf(window, tuneInfoPanelName).anyShown());
    CHECK_FALSE(debug->Active);
    CHECK(playlist->Size.x > narrow * 1.2f);
    showGroupOf(window, tuneInfoPanelName, true);
    frames(3);
    CHECK(output->Active);
    CHECK(tuneInfo->Active);
    CHECK_FALSE(window.panelVisibility().at(enginePanelName));
    CHECK(debug->Active);
    CHECK(window.usbSidDebugDevice() == "d");

    // Its own item in the group's submenu hides and shows just it.
    window.showTab(usbSidDebugWindowId, false);
    frames(3);
    CHECK_FALSE(debug->Active);
    CHECK(output->Active);
    CHECK(window.usbSidDebugDevice().empty());
    CHECK(groupOf(window, tuneInfoPanelName).tabs.size() == 4); // still listed
    window.showTab(usbSidDebugWindowId, true);
    frames(3);
    CHECK(debug->Active);
    CHECK(window.usbSidDebugDevice() == "d");

    // Hidden with the group, its entry removed meanwhile: it doesn't come back.
    showGroupOf(window, tuneInfoPanelName, false);
    rows.usbSids.pop_back();
    rows.refresh();
    frames(2);
    showGroupOf(window, tuneInfoPanelName, true);
    frames(3);
    CHECK(output->Active);
    CHECK_FALSE(debug->Active);
    CHECK(window.usbSidDebugDevice().empty());

    // Elsewhere (the Browser's node, or floating), it's a tab of that group, not the
    // column's: the column's All leaves it.
    window.openUsbSidDebug("c");
    frames(2);
    ImGui::DockBuilderDockWindow(usbSidDebugWindowId, browser->DockId);
    frames(3);
    REQUIRE(debug->DockId == browser->DockId);
    CHECK(groupOf(window, usbSidDebugWindowId).node == groupOf(window, browserPanelName).node);
    CHECK(groupOf(window, tuneInfoPanelName).tabs.size() == 3);
    showGroupOf(window, tuneInfoPanelName, false);
    frames(3);
    CHECK_FALSE(groupOf(window, tuneInfoPanelName).anyShown());
    CHECK(debug->Active);
    CHECK(window.usbSidDebugDevice() == "c");
    showGroupOf(window, tuneInfoPanelName, true);
    frames(2);
    ImGui::DockBuilderDockWindow(usbSidDebugWindowId, 0);
    frames(3);
    REQUIRE(debug->DockId == 0);
    showGroupOf(window, tuneInfoPanelName, false);
    frames(3);
    CHECK_FALSE(groupOf(window, tuneInfoPanelName).anyShown());
    CHECK(debug->Active);
    CHECK(window.usbSidDebugDevice() == "c");
}

// What a frame draws as text, by ImGui's own log capture.
std::string drawnText(HeadlessImGui& imgui, MainWindow& window, const PlayerSnapshot& player,
                      const OutputView& output)
{
    ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
    window.draw(player, output, {}, {}, {});
    const std::string text = loggedText();
    ImGui::LogFinish();
    ImGui::Render();
    (void)imgui;
    return text;
}

TEST_CASE("ui: the null audio device shows as a silent computer, not as an error or a device")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 2000.0f);
    io.ConfigErrorRecoveryEnableAssert = false;
    const PlayerSnapshot snapshot = playingSnapshot();
    OutputView output = openOutput();
    output.deviceName = "NULL Playback Device";
    output.backend = "Null";
    output.deviceSampleRate = 48000;
    output.silent = true;
    output.error = "opening the audio device failed: No such device";

    const auto show = [&] {
        for (int i = 0; i < 3; ++i) {
            imgui.frame(window, snapshot, output, ProfilesView{});
            CHECK(ImGui::GetCurrentContext()->ErrorCountCurrentFrame == 0);
        }
        ImGuiWindow* panel = ImGui::FindWindowByName(outputPanelName);
        REQUIRE(panel != nullptr);
        ImGui::FocusWindow(panel);
        imgui.frame(window, snapshot, output, ProfilesView{});
        return drawnText(imgui, window, snapshot, output);
    };
    std::string text = show();
    // The status bar and the panel say it; the null device's name and figures don't show.
    CHECK(text.find("No audio device") != std::string::npos);
    CHECK(text.find("this computer is silent") != std::string::npos);
    CHECK(text.find("opening the audio device failed: No such device") != std::string::npos);
    CHECK(text.find("Try again") != std::string::npos);
    CHECK(text.find("System default (not available)") != std::string::npos);
    CHECK(text.find("NULL Playback Device") == std::string::npos);
    CHECK(text.find("device latency") == std::string::npos);
    CHECK(text.find("No audio output") == std::string::npos);

    // A chosen device that didn't open.
    output.selectedDevice = "gone";
    text = show();
    CHECK(text.find("Unavailable device") != std::string::npos);
    CHECK(text.find("NULL Playback Device") == std::string::npos);

    // A real device again.
    output = openOutput();
    text = show();
    CHECK(text.find("No audio device") == std::string::npos);
    CHECK(text.find("device latency") != std::string::npos);
}

// The status bar's line of a frame's text (drawnText()'s form): the one with the underruns
// while a tune plays, else the one that begins with `state`.
std::string statusLineOf(const std::string& text, std::string_view state = "Underruns")
{
    const std::size_t at = text.find(state);
    if (at == std::string::npos) {
        return {};
    }
    const std::size_t begin = text.rfind('\n', at);
    const std::size_t end = text.find('\n', at);
    return text.substr(begin == std::string::npos ? 0 : begin + 1,
                       (end == std::string::npos ? text.size() : end) -
                           (begin == std::string::npos ? 0 : begin + 1));
}

// The open popup that isn't a tooltip or a modal: a menu.
ImGuiWindow* openMenu()
{
    for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
        if (window->Active && (window->Flags & ImGuiWindowFlags_Popup) != 0 &&
            (window->Flags & (ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_Modal)) == 0) {
            return window;
        }
    }
    return nullptr;
}

TEST_CASE("ui: the status bar: an item per active output, and the HardSID's Play on menu (#333)")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1600.0f, 900.0f);
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    PlayerSnapshot snapshot = playingSnapshot();
    snapshot.tuneHeard = true;
    snapshot.engine.sound = defaultSound(Engine::ReSid);
    ProfilesView profiles;
    profiles.playing.id = "6bf9a649-0ee7-4561-a08f-94079cf2a893";
    profiles.playing.name = "My 6581";
    DeviceRows rows;
    rows.ultimates[0].active = true;
    // Only a device the tune plays on has an item.
    rows.ultimateItems[0].state = "Playing";
    rows.ultimateItems[0].message = {};
    const std::vector<OutputView::UsbSidDevice::PlayOnChoice> choices = {
        {0, "Automatic", "Auto", "Automatic.", true},
        {1, "Socket 1: 6581, R4AR 3789", "6581 (Socket 1)", "R4AR 3789", false},
        {2, "Socket 2: 6581", "6581 (Socket 2)", "Socket 2", false},
    };
    rows.usbSidItems[0].statusText = "6581 on 4U socket 1 (R4AR 3789)";
    rows.usbSidItems[0].statusPlays = true;
    rows.usbSidItems[0].statusTooltip = "6581 in socket 1, R4AR 3789\nClick to choose the SID "
                                        "that plays.";
    rows.usbSidItems[0].playOnChoices = choices;
    OutputView output = rows.view();

    std::optional<Commands::UsbSidPlayOn> playOn;
    std::string text; // the last frame's
    const auto frame = [&] {
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
        const Commands commands = window.draw(snapshot, output, {}, {}, profiles);
        text = loggedText();
        ImGui::LogFinish();
        ImGui::Render();
        if (commands.usbSidPlayOn) {
            playOn = commands.usbSidPlayOn;
        }
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            CHECK(frame() == 0);
        }
    };
    const auto click = [&](ImVec2 at) {
        io.AddMousePosEvent(at.x, at.y);
        frames(2);
        io.AddMouseButtonEvent(0, true);
        frames(1);
        io.AddMouseButtonEvent(0, false);
        frames(2);
    };
    frames(4);
    const std::string dot = " \xC2\xB7 ";

    // The emulation's profile, the Ultimate's name, the HardSID's chip and socket;
    // no chip, clock, engine or sample rate of the emulation, and the underruns stay.
    std::string line = statusLineOf(text);
    CAPTURE(line);
    CHECK(line.find("Playing" + dot + "My 6581" + dot + "Party C64" + dot +
                    "6581 on 4U socket 1 (R4AR 3789)" + dot + "Underruns 0") != std::string::npos);
    CHECK(line.find("kHz") == std::string::npos);
    CHECK(line.find("PAL") == std::string::npos);
    CHECK(line.find("reSID") == std::string::npos);
    CHECK(line.find("Load") != std::string::npos);

    // The bar's items, by sweeping the mouse along it.
    ImGuiWindow* bar = ImGui::FindWindowByName("##StatusBar");
    REQUIRE(bar != nullptr);
    const float y = bar->Pos.y + bar->Size.y * 0.5f;
    const ImVec2 empty(bar->Pos.x + bar->Size.x - 4.0f, y);
    std::vector<Hoverable> items;
    for (float x = bar->Pos.x + 2.0f; x < bar->Pos.x + bar->Size.x; x += 4.0f) {
        io.AddMousePosEvent(x, y);
        frames(1);
        const ImGuiID id = ImGui::GetCurrentContext()->HoveredId;
        if (id != 0 && std::ranges::find(items, id, &Hoverable::id) == items.end()) {
            items.push_back({id, ImVec2(x + 4.0f, y)});
        }
    }
    // The profile, the Ultimate and the HardSID. (Texts have no id.)
    REQUIRE(items.size() == 3);
    for (const Hoverable& item : items) {
        CAPTURE(item.at.x);
        CHECK(tooltipShows(item, empty, frame));
    }
    // What the tooltips say: the emulation's has what left the bar.
    CHECK(tooltipShows(items[0], empty, frame));
    CHECK(text.find("Profile: My 6581") != std::string::npos);
    CHECK(text.find("Clock: PAL") != std::string::npos);
    CHECK(text.find("Sample rate: 48 kHz (the device runs at 44.1 kHz") != std::string::npos);
    CHECK(tooltipShows(items[1], empty, frame));
    CHECK(text.find("Plays the tune itself.\nWhich of its SIDs play") != std::string::npos);
    CHECK(tooltipShows(items[2], empty, frame));
    CHECK(text.find("6581 in socket 1, R4AR 3789\nClick to choose the SID that plays.") !=
          std::string::npos);

    // A click on the Ultimate selects its row on the Output panel.
    click(items[1].at);
    CHECK(window.selectedOutputDevice() == "a");
    CHECK(openMenu() == nullptr);

    // A click on the HardSID opens the menu: Automatic and each fitted socket.
    click(items[2].at);
    ImGuiWindow* menu = openMenu();
    REQUIRE(menu != nullptr);
    CHECK(text.find("Play on") != std::string::npos);
    CHECK(text.find("Socket 1: 6581, R4AR 3789") != std::string::npos);
    // Above the bar, inside the window.
    CHECK(menu->Pos.y + menu->Size.y <= bar->Pos.y + 1.0f);
    CHECK(menu->Pos.y >= 0.0f);
    // Automatic, the two sockets, and Save for (#315: off until a switch).
    CHECK(text.find("Save for") != std::string::npos);
    std::vector<Hoverable> menuRows = byRow(sweepHoverables(*menu, frame));
    REQUIRE(menuRows.size() == 4);
    CHECK_FALSE(playOn);
    // The one that is set asks for nothing, and closes the menu.
    click(menuRows[0].at);
    CHECK_FALSE(playOn);
    CHECK(openMenu() == nullptr);

    // Socket 2: asked of the app, for this entry.
    click(items[2].at);
    menu = openMenu();
    REQUIRE(menu != nullptr);
    menuRows = byRow(sweepHoverables(*menu, frame));
    REQUIRE(menuRows.size() == 4);
    click(menuRows[2].at);
    REQUIRE(playOn);
    CHECK(playOn->id == "c");
    CHECK(playOn->playOn == 2);
    CHECK(openMenu() == nullptr);
    playOn.reset();

    // The debug action's way in, and the keyboard in the menu: Down and Enter.
    window.openUsbSidPlayOnMenu("c");
    frames(3);
    REQUIRE(openMenu() != nullptr);
    for (const ImGuiKey k : {ImGuiKey_DownArrow, ImGuiKey_DownArrow, ImGuiKey_Enter}) {
        io.AddKeyEvent(k, true);
        frames(1);
        io.AddKeyEvent(k, false);
        frames(1);
    }
    frames(2);
    REQUIRE(playOn);
    CHECK(playOn->id == "c");
    CHECK(playOn->playOn == 1);
    CHECK(openMenu() == nullptr);
    io.AddMousePosEvent(empty.x, empty.y);

    // A SID on the other model keeps its item; an entry the tune isn't on has none while
    // the tune plays.
    rows.usbSidItems[0].statusWarning = true;
    rows.usbSidItems[1].statusText = "HardSID 4U: waiting";
    rows.usbSidItems[1].statusTooltip = "Plays the tunes set to its SIDs; 4U 6581 plays now.";
    frames(3);
    line = statusLineOf(text);
    CHECK(line.find("6581 on 4U socket 1 (R4AR 3789)" + dot + "Underruns") != std::string::npos);
    CHECK(line.find("waiting") == std::string::npos);

    // Stopped, nothing plays: every ticked output has its item, and the figures are gone.
    snapshot.state = PlayState::Stopped;
    rows.ultimateItems[0].state = "Idle";
    frames(3);
    line = statusLineOf(text, "Stopped");
    CAPTURE(line);
    CHECK(line.find("My 6581") == std::string::npos);
    CHECK(line.find("Stopped" + dot + "Emulation" + dot + "Party C64" + dot +
                    "6581 on 4U socket 1 (R4AR 3789)" + dot + "HardSID 4U: waiting") !=
          std::string::npos);
    CHECK(line.find("Underruns") == std::string::npos);
    CHECK(line.find("Load") == std::string::npos);
    // Paused is a tune that plays: where it plays, and no figures either.
    snapshot.state = PlayState::Paused;
    frames(3);
    line = statusLineOf(text, "Paused");
    CHECK(line.find("Party C64") == std::string::npos);
    CHECK(line.find("waiting") == std::string::npos);
    CHECK(line.find("6581 on 4U socket 1") != std::string::npos);
    CHECK(line.find("Underruns") == std::string::npos);
    snapshot.state = PlayState::Playing;
    rows.ultimateItems[0].state = "Playing";
    rows.usbSidItems[1].statusText = {};

    // "Play through this computer" off: the emulation has no item.
    output.localOutput = false;
    frames(3);
    line = statusLineOf(text);
    CAPTURE(line);
    CHECK(line.find("My 6581") == std::string::npos);
    CHECK(line.find("Playing" + dot + "Party C64" + dot + "6581 on 4U") != std::string::npos);
    // Nor with the null device: its own item says why.
    output.localOutput = true;
    output.silent = true;
    frames(3);
    line = statusLineOf(text);
    CHECK(line.find("My 6581") == std::string::npos);
    CHECK(line.find("(R4AR 3789)" + dot + "No audio device" + dot + "Underruns") != std::string::npos);
    output.silent = false;

    // The emulation alone, as without any device.
    rows.ultimates[0].active = false;
    rows.usbSidItems[0].statusText = {};
    frames(3);
    line = statusLineOf(text);
    CHECK(line.find("Playing" + dot + "My 6581" + dot + "Underruns 0") != std::string::npos);
    // A draft, and a Compare.
    profiles.playing.modified = true;
    frames(2);
    CHECK(statusLineOf(text).find("My 6581 (modified)" + dot + "Underruns") != std::string::npos);
    profiles.playing.modified = false;
    profiles.playing.comparingId = "3a3403c9-1a2a-47dc-a7a5-c9ded24f207f";
    profiles.playing.comparingName = "SOASC 6581R3";
    frames(2);
    CHECK(statusLineOf(text).find("Playing" + dot + "SOASC 6581R3" + dot + "Underruns") !=
          std::string::npos);
    profiles.playing.comparingId = {};

    // A ticked Ultimate that doesn't play the tune has no item.
    rows.ultimateItems[0].state = "Failed";
    frames(3);
    CHECK(statusLineOf(text).find("Party C64") == std::string::npos);
    rows.ultimateItems[0].state = "Playing";

    // Nothing plays the tune at all.
    output.localOutput = false;
    frames(3);
    CHECK(statusLineOf(text).find("Playing" + dot + "No output active" + dot + "Underruns") !=
          std::string::npos);
    output.localOutput = true;

    // Nothing loaded: no tune says which profile or engine, so the outputs that are on
    // are just named, and there are no figures.
    PlayerSnapshot idle;
    idle.requestedEngine.sound = defaultSound(Engine::ReSidFp);
    snapshot = idle;
    profiles = {};
    rows.ultimates[0].active = true;
    rows.ultimateItems[0].state = "Idle";
    rows.usbSidItems[0].statusText = "4U: ready";
    rows.usbSidItems[0].statusPlays = false;
    frames(3);
    line = statusLineOf(text, "Nothing loaded");
    CAPTURE(line);
    CHECK(line.find("Nothing loaded" + dot + "Emulation" + dot + "Party C64" + dot + "4U: ready") !=
          std::string::npos);
    CHECK(line.find("resample") == std::string::npos);
    CHECK(line.find("Underruns") == std::string::npos);
    CHECK(line.find("Load") == std::string::npos);
    // Nothing ticked: the emulation alone.
    rows.ultimates[0].active = false;
    rows.usbSidItems[0].statusText = {};
    frames(3);
    line = statusLineOf(text, "Nothing loaded");
    CHECK(line == "Nothing loaded" + dot + "Emulation");
}

TEST_CASE("ui: the Output panel's device list: the keys, and the selection after a change")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f);
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;

    // What the frames asked for since the last look.
    std::optional<std::vector<UsbSidDeviceSettings>> usbSids;
    std::optional<std::vector<UltimateDeviceSettings>> ultimates;
    bool commandsSeen = false; // a test of a socket or a unit
    const auto frame = [&] {
        const Commands commands = imgui.frame(window, snapshot, rows.view(), ProfilesView{});
        commandsSeen = commandsSeen || commands.testUsbSidSocket || commands.checkUsbSid ||
                       commands.calibrateUsbSid || commands.cancelUsbSidCalibration;
        if (commands.usbSidDevices) {
            usbSids = commands.usbSidDevices;
        }
        if (commands.ultimateDevices) {
            ultimates = commands.ultimateDevices;
        }
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    const auto key = [&](ImGuiKey k) {
        io.AddKeyEvent(k, true);
        CHECK(frame() == 0);
        io.AddKeyEvent(k, false);
        CHECK(frame() == 0);
    };
    const auto click = [&](ImVec2 at) {
        io.AddMousePosEvent(at.x, at.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    };
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    ImGuiWindow* panel = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(panel != nullptr);
    ImGui::FocusWindow(panel);
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    ImGuiWindow* list = deviceListOf(*panel);
    REQUIRE(list != nullptr);
    CHECK(window.selectedOutputDevice().empty());

    // The keys are the list's only while it has the focus: the panel's other controls
    // keep theirs.
    key(ImGuiKey_DownArrow);
    key(ImGuiKey_End);
    CHECK(window.selectedOutputDevice().empty());

    // A click on a row selects it and gives the list the focus. The last row's text line,
    // clear of its buttons: the right half of the list, just above its bottom.
    click(ImVec2(list->InnerRect.Max.x - 40.0f, list->InnerRect.Max.y - 12.0f));
    CHECK(window.selectedOutputDevice() == "d");
    CHECK(ImGui::IsWindowChildOf(ImGui::GetCurrentContext()->NavWindow, list, false, false));

    // Both kinds are one list: Ultimates first.
    key(ImGuiKey_Home);
    CHECK(window.selectedOutputDevice() == "a");
    key(ImGuiKey_UpArrow);
    CHECK(window.selectedOutputDevice() == "a");
    key(ImGuiKey_DownArrow);
    CHECK(window.selectedOutputDevice() == "b");
    key(ImGuiKey_DownArrow);
    CHECK(window.selectedOutputDevice() == "c");
    key(ImGuiKey_DownArrow);
    key(ImGuiKey_DownArrow);
    CHECK(window.selectedOutputDevice() == "d");
    key(ImGuiKey_PageUp); // the whole list fits in a page
    CHECK(window.selectedOutputDevice() == "a");
    key(ImGuiKey_PageDown);
    CHECK(window.selectedOutputDevice() == "d");
    key(ImGuiKey_Home);
    key(ImGuiKey_End);
    CHECK(window.selectedOutputDevice() == "d");
    // The keys asked for no change of the devices.
    CHECK_FALSE(usbSids);
    CHECK_FALSE(ultimates);

    // Enter edits the selected row; Escape leaves it as it was.
    key(ImGuiKey_Enter);
    ImGuiWindow* editor = ImGui::FindWindowByName("HardSID device");
    REQUIRE(editor != nullptr);
    CHECK(editor->Active);
    key(ImGuiKey_Escape);
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    CHECK_FALSE(editor->Active);
    CHECK_FALSE(usbSids);
    CHECK(window.selectedOutputDevice() == "d");

    // Delete asks first. The last row removed: the one before it is selected.
    click(ImVec2(list->InnerRect.Max.x - 40.0f, list->InnerRect.Max.y - 12.0f));
    key(ImGuiKey_Delete);
    CHECK_FALSE(usbSids);
    ImGuiWindow* popup = ImGui::GetCurrentContext()->NavWindow;
    REQUIRE(popup != nullptr);
    REQUIRE((popup->Flags & ImGuiWindowFlags_Popup) != 0);
    {
        const std::vector<Hoverable> buttons = byRow(sweepHoverables(*popup, frame));
        REQUIRE(buttons.size() == 2); // Remove, Cancel
        click(buttons[0].at);
    }
    REQUIRE(usbSids);
    REQUIRE(usbSids->size() == 1);
    CHECK(usbSids->front().id == "c");
    CHECK(window.selectedOutputDevice() == "c");
    rows.usbSids = *std::exchange(usbSids, std::nullopt);
    rows.refresh();
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    CHECK(window.selectedOutputDevice() == "c");

    // A row in the middle removed: the next one is selected.
    key(ImGuiKey_UpArrow);
    CHECK(window.selectedOutputDevice() == "b");
    key(ImGuiKey_Backspace);
    popup = ImGui::GetCurrentContext()->NavWindow;
    REQUIRE(popup != nullptr);
    REQUIRE((popup->Flags & ImGuiWindowFlags_Popup) != 0);
    {
        const std::vector<Hoverable> buttons = byRow(sweepHoverables(*popup, frame));
        REQUIRE(buttons.size() == 2);
        click(buttons[0].at);
    }
    REQUIRE(ultimates);
    REQUIRE(ultimates->size() == 1);
    CHECK(ultimates->front().id == "a");
    CHECK(window.selectedOutputDevice() == "c");
    rows.ultimates = *std::exchange(ultimates, std::nullopt);
    rows.refresh();
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    CHECK(window.selectedOutputDevice() == "c");

    // A device added is the selected one, once the app has given it its id.
    window.addUsbSidDevice();
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    editor = ImGui::FindWindowByName("HardSID device");
    REQUIRE(editor != nullptr);
    REQUIRE(editor->Active);
    {
        // Name; four sockets, each a chip, the SID's name and a Test (off for a device not
        // added yet); the pitch; the clock offset and Measure (off too); Add and Cancel on
        // the bottom row. The defaults are SID Chips' since #315.
        const std::vector<Hoverable> items = byRow(sweepHoverables(*editor, frame));
        REQUIRE(items.size() == 18);
        commandsSeen = false;
        click(items[3].at); // socket 1's Test: off
        click(items[15].at); // Measure: off
        CHECK_FALSE(commandsSeen);
        click(items[16].at);
    }
    REQUIRE(usbSids);
    REQUIRE(usbSids->size() == 2);
    CHECK(usbSids->front().id == "c");
    CHECK(usbSids->back().id.empty()); // the app's to give
    CHECK_FALSE(usbSids->back().active);
    CHECK(usbSids->back().sockets == std::array<UsbSidChip, usbSidSockets>{});
    rows.usbSids = *std::exchange(usbSids, std::nullopt);
    rows.usbSids.back().id = "e";
    rows.refresh();
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    CHECK(window.selectedOutputDevice() == "e");

    // The only row removed leaves no selection.
    rows.ultimates.clear();
    rows.usbSids.erase(rows.usbSids.begin());
    rows.refresh();
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    CHECK(window.selectedOutputDevice() == "e");
    rows.usbSids.clear();
    rows.refresh();
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    CHECK(window.selectedOutputDevice().empty());
}

TEST_CASE("ui: the HardSID editor: the sockets, their Test buttons and the tooltips")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    rows.usbSidItems[0].state = "Ready";

    std::optional<Commands::SocketTest> test;
    std::optional<std::vector<UsbSidDeviceSettings>> usbSids;
    const auto frame = [&] {
        const Commands commands = imgui.frame(window, snapshot, rows.view(), ProfilesView{});
        if (commands.testUsbSidSocket) {
            test = commands.testUsbSidSocket;
        }
        if (commands.usbSidDevices) {
            usbSids = commands.usbSidDevices;
        }
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    const auto click = [&](ImVec2 at) {
        io.AddMousePosEvent(at.x, at.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    };
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }

    // A tab beside Engine: to the front, as a click on its tab would.
    ImGuiWindow* panel = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(panel != nullptr);
    ImGui::FocusWindow(panel);
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }

    // A saved entry with sockets 1 and 2 set: Name; a chip, the SID's name and a Test for
    // each socket (off for 3 and 4, which say why); the pitch, the clock offset and
    // Measure; the Defaults header; Save and Cancel.
    rows.usbSids[0].sids[0] = {"51d00001", "R4AR 3789"};
    rows.usbSids[0].sids[1] = {"51d00002", ""};
    window.editUsbSidDevice(rows.usbSids[0]);
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    ImGuiWindow* editor = ImGui::FindWindowByName("HardSID device");
    REQUIRE(editor != nullptr);
    REQUIRE(editor->Active);
    const ImVec2 empty(editor->InnerRect.Min.x + 3.0f, editor->InnerRect.Min.y + 3.0f);
    std::vector<Hoverable> items = byRow(sweepHoverables(*editor, frame));
    REQUIRE(items.size() == 18);
    for (const Hoverable& item : items) {
        CAPTURE(item.at.x);
        CAPTURE(item.at.y);
        CHECK(tooltipShows(item, empty, frame));
    }
    CHECK_FALSE(test);
    click(items[6].at); // socket 2's Test
    REQUIRE(test);
    CHECK(test->id == "c");
    CHECK(test->socket == 1);
    test.reset();
    CHECK_FALSE(usbSids); // a test saves nothing

    // While the unit plays, and while a test runs, no socket can be tested.
    rows.usbSidItems[0].playing = true;
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    click(items[6].at);
    click(items[3].at);
    click(items[9].at); // socket 3 is Not used: off whatever plays
    CHECK_FALSE(test);
    rows.usbSidItems[0].playing = false;
    rows.usbSidItems[1].testRunning = true;
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    click(items[6].at);
    CHECK_FALSE(test);
    rows.usbSidItems[1].testRunning = false;
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }

    // Save keeps what the editor doesn't show, and what it shows and nobody touched.
    rows.usbSids[0].port = "0-1.2";
    rows.usbSids[0].clockPpm = -282;
    rows.usbSids[0].pitch = UsbSidPitch::Raw;
    window.editUsbSidDevice(rows.usbSids[0]);
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    // With a port, the editor has its Any button (#315, part 2) under the name.
    items = byRow(sweepHoverables(*editor, frame));
    REQUIRE(items.size() == 19);
    // Socket 2's SID gets a name, typed with spaces around it.
    click(items[6].at);
    io.AddInputCharactersUTF8(" 6581R3 dark ");
    frame();
    click(items[17].at); // Save
    REQUIRE(usbSids);
    REQUIRE(usbSids->size() == 2);
    // The ids, the port, the pitch and the clock offset stay; the first SID's name too.
    UsbSidDeviceSettings expected = rows.usbSids[0];
    expected.sids[1].name = "6581R3 dark";
    CHECK((*usbSids)[0] == expected);
    CHECK((*usbSids)[0].sids[0] == UsbSidInstalled{"51d00001", "R4AR 3789"});
    CHECK((*usbSids)[1] == rows.usbSids[1]);
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    CHECK_FALSE(editor->Active);
}

// The buttons in `list` that are drawn held down: the `points` (one inside each button) that
// a shape in the pressed colour covers. The mouse must be off the buttons.
std::vector<std::size_t> heldDown(const ImGuiWindow& list, const std::vector<Hoverable>& points)
{
    const ImU32 held = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const ImVec2 at = points[i].at;
        float left = FLT_MAX;
        float right = -FLT_MAX;
        for (const ImDrawVert& v : list.DrawList->VtxBuffer) {
            if (v.col == held && std::fabs(v.pos.y - at.y) < ImGui::GetFontSize()) {
                left = std::min(left, v.pos.x);
                right = std::max(right, v.pos.x);
            }
        }
        // Buttons side by side: the one held down is the one whose point is inside.
        // Inclusive: the sweep's point can sit on a button's very edge (it did, at x =
        // 1152.5, once FreeType's advances changed the labels' widths).
        bool inside = left <= at.x && at.x <= right;
        for (std::size_t other = 0; other < points.size() && inside; ++other) {
            // (The shape is one button's: no other button's point is under it too.)
            inside = other == i || std::fabs(points[other].at.y - at.y) > 1.0f
                     || points[other].at.x < left || points[other].at.x > right;
        }
        if (inside) {
            found.push_back(i);
        }
    }
    return found;
}

TEST_CASE("ui: a HardSID row's Play on buttons: Auto and each fitted socket (#334)")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f); // nothing scrolls
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    // "c" is ticked and plays; "d" isn't ticked. Both have their buttons: it is a setting.
    using Choice = OutputView::UsbSidDevice::PlayOnChoice;
    std::vector<Choice> first = {
        {0, "Automatic", "Auto", "Automatic: each SID of a tune plays on a chip of its own model.", true},
        {1, "Socket 1: 6581, R4AR 3789", "6581 (Socket 1)", "R4AR 3789\nEvery tune plays on the 6581 in socket 1.", false},
        {2, "Socket 2: 6581", "6581 (Socket 2)", "Every tune plays on the 6581 in socket 2.", false},
    };
    std::vector<Choice> second = {
        {0, "Automatic", "Auto", "Automatic: each SID of a tune plays on a chip of its own model.", false},
        {3, "Socket 3: 6581", "6581 (Socket 3)", "Every tune plays on the 6581 in socket 3.", false},
        {4, "Socket 4: 8580", "8580 (Socket 4)", "Every tune plays on the 8580 in socket 4.", true},
    };
    bool withButtons = false;
    std::optional<Commands::UsbSidPlayOn> playOn;
    std::optional<std::vector<UsbSidDeviceSettings>> usbSids;
    std::string text; // the last frame's
    const auto frame = [&] {
        OutputView output = rows.view();
        std::vector<OutputView::UsbSidDevice> items(output.usbSidDevices.begin(), output.usbSidDevices.end());
        if (withButtons) {
            items[0].playOnChoices = first;
            items[1].playOnChoices = second;
        }
        output.usbSidDevices = items;
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
        const Commands commands = window.draw(snapshot, output, {}, {}, ProfilesView{});
        text = loggedText();
        ImGui::LogFinish();
        ImGui::Render();
        if (commands.usbSidPlayOn) {
            playOn = commands.usbSidPlayOn;
        }
        if (commands.usbSidDevices) {
            usbSids = commands.usbSidDevices;
        }
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            CHECK(frame() == 0);
        }
    };
    const auto click = [&](ImVec2 at) {
        io.AddMousePosEvent(at.x, at.y);
        frames(2);
        io.AddMouseButtonEvent(0, true);
        frames(1);
        io.AddMouseButtonEvent(0, false);
        frames(2);
    };
    frames(3);
    ImGuiWindow* panel = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(panel != nullptr);
    ImGui::FocusWindow(panel);
    frames(3);
    ImGuiWindow* list = deviceListOf(*panel);
    REQUIRE(list != nullptr);

    // Without choices (no socket fitted) a row has no "Play on" line.
    const std::vector<Hoverable> plain = sweepHoverables(*panel, frame);
    CHECK(text.find("Play on") == std::string::npos);
    withButtons = true;
    frames(3);
    CHECK(text.find("Play on") != std::string::npos);
    for (const char* label : {"Auto", "6581 (Socket 1)", "6581 (Socket 2)", "6581 (Socket 3)", "8580 (Socket 4)"}) {
        CAPTURE(label);
        CHECK(text.find(label) != std::string::npos);
    }
    // The buttons are what the sweep finds now and didn't before: three a row.
    std::vector<Hoverable> buttons;
    for (const Hoverable& item : sweepHoverables(*panel, frame)) {
        if (std::ranges::find(plain, item.id, &Hoverable::id) == plain.end()) {
            buttons.push_back(item);
        }
    }
    buttons = byRow(buttons);
    REQUIRE(buttons.size() == 6);
    CHECK(buttons[0].at.y == buttons[2].at.y);
    CHECK(buttons[3].at.y == buttons[5].at.y);
    CHECK(buttons[3].at.y > buttons[0].at.y);

    // Each says what it does; a named SID's button says the name.
    const ImVec2 empty(panel->InnerRect.Min.x + 8.0f, panel->InnerRect.Min.y + 6.0f);
    for (const Hoverable& button : buttons) {
        CAPTURE(button.at.x);
        CAPTURE(button.at.y);
        CHECK(tooltipShows(button, empty, frame));
    }
    CHECK(tooltipShows(buttons[1], empty, frame));
    CHECK(text.find("R4AR 3789\nEvery tune plays on the 6581 in socket 1.") != std::string::npos);
    CHECK(text.find("Applies at once") != std::string::npos);
    CHECK(tooltipShows(buttons[5], empty, frame));
    CHECK(text.find("Every tune plays on the 8580 in socket 4.") != std::string::npos);

    // The current choice of each row is drawn held down: Auto, and socket 4.
    io.AddMousePosEvent(empty.x, empty.y);
    frames(3);
    CHECK(heldDown(*list, buttons) == std::vector<std::size_t>{0, 5});

    // A press asks the app for that socket, for that entry; it changes no other setting.
    CHECK_FALSE(playOn);
    click(buttons[2].at);
    REQUIRE(playOn);
    CHECK(playOn->id == "c");
    CHECK(playOn->playOn == 2);
    playOn.reset();
    // The one that is set asks for nothing.
    click(buttons[0].at);
    CHECK_FALSE(playOn);
    // The entry that isn't ticked: the same, and back to Auto.
    click(buttons[4].at);
    REQUIRE(playOn);
    CHECK(playOn->id == "d");
    CHECK(playOn->playOn == 3);
    playOn.reset();
    click(buttons[3].at);
    REQUIRE(playOn);
    CHECK(playOn->id == "d");
    CHECK(playOn->playOn == 0);
    playOn.reset();
    click(buttons[5].at);
    CHECK_FALSE(playOn);
    CHECK_FALSE(usbSids);

    // The app took a choice: the next frame shows that one held down.
    first[0].current = false;
    first[2].current = true;
    io.AddMousePosEvent(empty.x, empty.y);
    frames(3);
    CHECK(heldDown(*list, buttons) == std::vector<std::size_t>{2, 5});

    // The keyboard: the player has Space and the arrows, so the list has the keys, as it
    // has Enter for Edit. A click on a button selected its row; 0 is Auto, 1 to 4 a socket.
    click(buttons[5].at);
    CHECK(window.selectedOutputDevice() == "d");
    CHECK_FALSE(playOn);
    io.AddMousePosEvent(empty.x, empty.y);
    frames(2);
    const auto key = [&](ImGuiKey k) {
        io.AddKeyEvent(k, true);
        frames(1);
        io.AddKeyEvent(k, false);
        frames(2);
    };
    key(ImGuiKey_3);
    REQUIRE(playOn);
    CHECK(playOn->id == "d");
    CHECK(playOn->playOn == 3);
    playOn.reset();
    key(ImGuiKey_Keypad0);
    REQUIRE(playOn);
    CHECK(playOn->playOn == 0);
    playOn.reset();
    // The one that is set, and a socket with no button: nothing.
    key(ImGuiKey_4);
    key(ImGuiKey_1);
    CHECK_FALSE(playOn);
    // Another row selected: its sockets.
    click(buttons[2].at);
    CHECK(window.selectedOutputDevice() == "c");
    playOn.reset();
    io.AddMousePosEvent(empty.x, empty.y);
    frames(2);
    key(ImGuiKey_1);
    REQUIRE(playOn);
    CHECK(playOn->id == "c");
    CHECK(playOn->playOn == 1);
    playOn.reset();
    key(ImGuiKey_3);
    CHECK_FALSE(playOn);
    CHECK_FALSE(usbSids);
}

TEST_CASE("ui: SID Chips: the collection's defaults per kind of tune (#334, #315)")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1600.0f, 1400.0f);
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    rows.usbSidItems[0].state = "Ready";
    rows.usbSids[0].sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::Mos6581,
                               UsbSidChip::Mos8580};
    rows.usbSids[0].sids = {{{"51d00001", "R4AR 3789", ""}, {"51d00002", "", ""}, {"51d00003", "", ""},
                             {"51d00004", "R5 3691", ""}}};
    std::array<UsbSidDefault, usbSidDefaultCases> defaults{};

    std::optional<std::array<UsbSidDefault, usbSidDefaultCases>> picked;
    std::string text; // the last frame's
    const auto frame = [&] {
        OutputView output = rows.view();
        output.usbSidDefaults = &defaults;
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
        const Commands commands = window.draw(snapshot, output, {}, {}, ProfilesView{});
        text = loggedText();
        ImGui::LogFinish();
        ImGui::Render();
        if (commands.usbSidDefaults) {
            picked = commands.usbSidDefaults;
        }
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            CHECK(frame() == 0);
        }
    };
    const auto click = [&](ImVec2 at) {
        io.AddMousePosEvent(at.x, at.y);
        frames(2);
        io.AddMouseButtonEvent(0, true);
        frames(1);
        io.AddMouseButtonEvent(0, false);
        frames(2);
    };
    window.openSidChips();
    frames(4);
    ImGuiWindow* chips = ImGui::FindWindowByName("SID Chips");
    REQUIRE(chips != nullptr);
    for (const char* label : {"Defaults", "6581 tunes", "2SID 6581 tunes", "3SID 8580 tunes", "SID 1", "SID 3"}) {
        CAPTURE(label);
        CHECK(text.find(label) != std::string::npos);
    }
    // A combo per SID of each kind, 1 + 2 + 3 for each model, right after the header,
    // which is the last item at the window's left edge before them.
    std::vector<Hoverable> items = byRow(sweepHoverables(*chips, frame));
    std::size_t first = 0;
    const float left = chips->InnerRect.Min.x + ImGui::GetFontSize() * 4.0f;
    for (std::size_t i = 0; i + 1 < items.size(); ++i) {
        if (items[i].at.x < left && items[i + 1].at.x >= left) {
            first = i + 1;
        }
    }
    REQUIRE(first + 12 <= items.size());
    const auto choose = [&](std::size_t combo, std::size_t expected, std::size_t row) {
        CAPTURE(combo);
        click(items[first + combo].at);
        frames(2);
        ImGuiWindow* choices = ImGui::GetCurrentContext()->NavWindow;
        REQUIRE(choices != nullptr);
        REQUIRE(choices != chips);
        const std::vector<Hoverable> names = byRow(sweepHoverables(*choices, frame));
        REQUIRE(names.size() == expected);
        click(names[row].at);
        frames(2);
    };
    // 6581 tunes: Automatic and every fitted SID, whatever its model.
    choose(0, 5, 1);
    REQUIRE(picked);
    CHECK((*picked)[static_cast<std::size_t>(UsbSidDefaultCase::Sid6581)] == UsbSidDefault{"51d00001", "", ""});
    defaults = *picked;
    frames(2);
    CHECK(text.find("R4AR 3789 (6581, ") != std::string::npos);
    CHECK(text.find("Defaults (1 set)") != std::string::npos);

    // 2SID 6581 with SID 1 chosen: SID 2 offers Automatic and the three others.
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Dual6581)] = {"51d00002", "", ""};
    picked.reset();
    frames(2);
    CHECK(text.find("2SID 6581 tunes: SID 2 has no choice yet, so the automatic choice plays.") != std::string::npos);
    items = byRow(sweepHoverables(*chips, frame));
    choose(2, 4, 1);
    REQUIRE(picked);
    CHECK((*picked)[static_cast<std::size_t>(UsbSidDefaultCase::Dual6581)] == UsbSidDefault{"51d00002", "51d00001", ""});

    // A SID that isn't fitted: the automatic choice plays, and the combo says "Auto" as
    // before it was chosen (#420), with no note under the table.
    const auto autos = [&] {
        std::size_t n = 0;
        for (std::size_t at = text.find("Auto"); at != std::string::npos; at = text.find("Auto", at + 1)) {
            ++n;
        }
        return n;
    };
    const std::size_t autosBefore = autos();
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Sid8580)] = {"51d0ffff", "", ""};
    frames(2);
    CHECK(autos() == autosBefore);
    CHECK(text.find("Not fitted") == std::string::npos);
    CHECK(text.find("8580 tunes: the chosen SID isn't fitted") == std::string::npos);
}

TEST_CASE("ui: the HardSID editor: the pitch option, the clock offset and its measurement")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    const PlayerSnapshot snapshot = playingSnapshot();
    DeviceRows rows;
    rows.usbSidItems[0].state = "Ready";

    std::optional<std::string> measure;
    int cancels = 0;
    std::optional<std::vector<UsbSidDeviceSettings>> usbSids;
    const auto frame = [&] {
        const Commands commands = imgui.frame(window, snapshot, rows.view(), ProfilesView{});
        if (commands.calibrateUsbSid) {
            measure = commands.calibrateUsbSid;
        }
        cancels += commands.cancelUsbSidCalibration ? 1 : 0;
        if (commands.usbSidDevices) {
            usbSids = commands.usbSidDevices;
        }
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            CHECK(frame() == 0);
        }
    };
    const auto click = [&](ImVec2 at) {
        io.AddMousePosEvent(at.x, at.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    };
    frames(3);
    ImGuiWindow* panel = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(panel != nullptr);
    ImGui::FocusWindow(panel);
    frames(3);

    // Index 13 is the pitch, 14 the clock offset, 15 Measure, 16 the Defaults header, 17 Save,
    // 18 Cancel.
    window.editUsbSidDevice(rows.usbSids[0]);
    frames(3);
    ImGuiWindow* editor = ImGui::FindWindowByName("HardSID device");
    REQUIRE(editor != nullptr);
    REQUIRE(editor->Active);
    std::vector<Hoverable> items = byRow(sweepHoverables(*editor, frame));
    REQUIRE(items.size() == 18);

    // Measure asks for a measurement of this entry, and saves nothing.
    click(items[15].at);
    REQUIRE(measure);
    CHECK(*measure == "c");
    measure.reset();
    CHECK(cancels == 0);
    CHECK_FALSE(usbSids);

    // While it runs: its text and a bar, and the button cancels. No second run.
    rows.usbSidItems[0].calibrating = true;
    rows.usbSidItems[0].testRunning = true;
    rows.usbSidItems[0].calibration = "Measuring the clock: 45 of 180 s. So far: 46 ppm slow (±"
                                      "72 ppm).";
    rows.usbSidItems[0].calibrationProgress = 0.25f;
    frames(3);
    items = byRow(sweepHoverables(*editor, frame));
    REQUIRE(items.size() == 18);
    {
        const ImVec2 empty(editor->InnerRect.Min.x + 3.0f, editor->InnerRect.Min.y + 3.0f);
        CHECK(tooltipShows(items[15], empty, frame));
    }
    click(items[15].at);
    CHECK(cancels == 1);
    CHECK_FALSE(measure);
    click(items[3].at); // a socket's Test: off while the measurement has the unit
    CHECK_FALSE(usbSids);

    // Off while the unit plays a tune.
    rows.usbSidItems[0].calibrating = false;
    rows.usbSidItems[0].testRunning = false;
    rows.usbSidItems[0].calibration = {};
    rows.usbSidItems[0].playing = true;
    frames(3);
    click(items[15].at);
    CHECK_FALSE(measure);
    CHECK(cancels == 1);
    rows.usbSidItems[0].playing = false;

    // Too rough a result is shown and offers nothing.
    rows.usbSidItems[0].calibration = "The unit's clock measured 560 ppm fast, but only to ±130 ppm: "
                                      "too rough to store (±50 ppm or better is). Measure again.";
    frames(3);
    CHECK(byRow(sweepHoverables(*editor, frame)).size() == 18);

    // A good one offers its figure: a button between the fields and Save. It fills the
    // field; Save stores it.
    rows.usbSidItems[0].calibration = "The unit's clock runs 46 ppm slow (±18 ppm), timed over 180 s "
                                      "against this computer's clock.";
    rows.usbSidItems[0].calibrationOffer = -46;
    frames(3);
    items = byRow(sweepHoverables(*editor, frame));
    REQUIRE(items.size() == 19);
    {
        const ImVec2 empty(editor->InnerRect.Min.x + 3.0f, editor->InnerRect.Min.y + 3.0f);
        CHECK(tooltipShows(items[16], empty, frame));
    }
    click(items[16].at); // Use -46 ppm
    CHECK_FALSE(usbSids);
    frames(3);
    // The field has the value now, so there is nothing left to offer.
    items = byRow(sweepHoverables(*editor, frame));
    REQUIRE(items.size() == 18);

    // The pitch: the second of the combo's two choices.
    click(items[13].at);
    frames(2);
    ImGuiWindow* choices = ImGui::GetCurrentContext()->NavWindow;
    REQUIRE(choices != nullptr);
    REQUIRE(choices != editor);
    {
        const std::vector<Hoverable> names = byRow(sweepHoverables(*choices, frame));
        REQUIRE(names.size() == 2); // Corrected, Raw registers
        click(names[1].at);
    }
    frames(2);
    click(items[16].at); // Save
    REQUIRE(usbSids);
    UsbSidDeviceSettings expected = rows.usbSids[0];
    expected.clockPpm = -46;
    expected.pitch = UsbSidPitch::Raw;
    CHECK((*usbSids)[0] == expected);
    CHECK((*usbSids)[1] == rows.usbSids[1]);
    CHECK(cancels == 1);
    rows.usbSids = *std::exchange(usbSids, std::nullopt);
    rows.refresh();
    rows.usbSidItems[0].state = "Ready";
    frames(3);
    CHECK_FALSE(editor->Active);

    // The offset by hand: a click selects the old value, typing replaces it, and it is
    // kept inside its range.
    window.editUsbSidDevice(rows.usbSids[0]);
    frames(3);
    REQUIRE(editor->Active);
    items = byRow(sweepHoverables(*editor, frame));
    REQUIRE(items.size() == 18);
    click(items[14].at);
    io.AddInputCharactersUTF8("120");
    frames(2);
    click(items[16].at); // Save
    REQUIRE(usbSids);
    CHECK((*usbSids)[0].clockPpm == 120);
    CHECK((*usbSids)[0].pitch == UsbSidPitch::Raw);
    rows.usbSids = *std::exchange(usbSids, std::nullopt);
    rows.refresh();
    rows.usbSidItems[0].state = "Ready";
    frames(3);

    window.editUsbSidDevice(rows.usbSids[0]);
    frames(3);
    items = byRow(sweepHoverables(*editor, frame));
    REQUIRE(items.size() == 18);
    click(items[14].at);
    io.AddInputCharactersUTF8("-99999");
    frames(2);
    // Closing the dialog ends a measurement that runs: it is the dialog's.
    rows.usbSidItems[0].calibrating = true;
    rows.usbSidItems[0].calibration = "Measuring the clock: 1 of 180 s.";
    frames(2);
    items = byRow(sweepHoverables(*editor, frame)); // the text and the bar moved the buttons
    REQUIRE(items.size() == 18);
    click(items[16].at); // Save
    REQUIRE(usbSids);
    CHECK((*usbSids)[0].clockPpm == -maxUsbSidClockPpm);
    CHECK(cancels == 2);
    usbSids.reset();
    frames(3);
    window.editUsbSidDevice(rows.usbSids[0]);
    frames(3);
    items = byRow(sweepHoverables(*editor, frame));
    click(items[17].at); // Cancel
    CHECK(cancels == 3);
    CHECK_FALSE(usbSids);
    frames(3);
    CHECK_FALSE(editor->Active);
}

TEST_CASE("ui: the Ultimate question asks, answers and has tooltips")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    const PlayerSnapshot snapshot = playingSnapshot();
    const OutputView::UltimateQuestion question{true, "U64 Elite and Party C64", {"a", "b"}};
    OutputView output = openOutput();
    output.ultimateQuestion = &question;

    std::optional<Commands> last;
    const auto frame = [&] {
        last = imgui.frame(window, snapshot, output, ProfilesView{});
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    ImGuiWindow* popup = ImGui::FindWindowByName("Ultimate devices");
    REQUIRE(popup != nullptr);
    CHECK(popup->Active);
    const ImVec2 empty(popup->InnerRect.Min.x + 4.0f, popup->InnerRect.Min.y + 4.0f);
    const std::vector<Hoverable> found = sweepHoverables(*popup, frame);
    CHECK(found.size() == 4); // Remember this choice; Stop it, Keep playing, Don't quit
    for (const Hoverable& item : found) {
        CAPTURE(item.at.x);
        CHECK(tooltipShows(item, empty, frame));
    }

    // Remember ticked, then the first button (on the bottom row, leftmost): stop them.
    REQUIRE(found.size() == 4);
    const auto byRow = [](const Hoverable& l, const Hoverable& r) {
        return l.at.y != r.at.y ? l.at.y < r.at.y : l.at.x < r.at.x;
    };
    std::vector<Hoverable> sorted = found;
    std::sort(sorted.begin(), sorted.end(), byRow);
    const auto click = [&](const Hoverable& item) {
        io.AddMousePosEvent(item.at.x, item.at.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    };
    click(sorted[0]); // the checkbox, alone on its row
    CHECK_FALSE(last->ultimateAnswer);
    click(sorted[1]);
    REQUIRE(last->ultimateAnswer);
    CHECK(*last->ultimateAnswer == UltimateAnswer::Stop);
    CHECK(last->ultimateRemember);

    // Asked again, Escape cancels; without a question it closes.
    for (int i = 0; i < 3; ++i) {
        frame();
    }
    io.AddKeyEvent(ImGuiKey_Escape, true);
    frame();
    io.AddKeyEvent(ImGuiKey_Escape, false);
    REQUIRE(last->ultimateAnswer);
    CHECK(*last->ultimateAnswer == UltimateAnswer::Cancel);
    CHECK_FALSE(last->ultimateRemember); // a new question starts unticked, and Cancel isn't saved
    output.ultimateQuestion = nullptr;
    for (int i = 0; i < 3; ++i) {
        CHECK(frame() == 0);
    }
    CHECK_FALSE(popup->Active); // not drawn any more
}

TEST_CASE("ui: the Filter curves panel draws every chip's and engine's case")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    const PlayerSnapshot snapshot = playingSnapshot();

    // Lankila on Grue's preset (a measured chip), Lankila 8580, and reSIDfp (no engine
    // curves yet).
    ProfileSet set;
    Profile grue;
    grue.name = "Grue";
    grue.sound = defaultSound(Engine::Lankila);
    applyLankilaPreset(std::get<LankilaSettings>(grue.sound.values), ChipModel::Mos6581,
                       *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    Profile lankila8580;
    lankila8580.name = "Lankila 8580";
    lankila8580.model = ChipModel::Mos8580;
    lankila8580.sound = defaultSound(Engine::Lankila);
    Profile residFp;
    residFp.name = "reSIDfp";
    const std::string ids[] = {set.add(grue), set.add(lankila8580), set.add(residFp)};

    ProfilesView view;
    view.profiles = &set;
    const auto frame = [&] {
        imgui.frame(window, snapshot, openOutput(), view);
        return ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
    };
    CHECK(!window.panelVisibility().at(filterCurvesPanelName)); // hidden at first
    window.openFilterCurves();
    CHECK(window.panelVisibility().at(filterCurvesPanelName));
    for (const std::string& id : ids) {
        CAPTURE(set.find(id)->name);
        view.playing.id = id;
        for (int i = 0; i < 3; ++i) {
            CHECK(frame() == 0);
        }
        ImGuiWindow* panel = ImGui::FindWindowByName(filterCurvesPanelName);
        REQUIRE(panel != nullptr);
        CHECK(panel->Active);
        // The cutoff graph is under the panel's two lines of controls and name: rest the
        // mouse on it until its read-out shows.
        const ImVec2 at(panel->InnerRect.GetCenter().x,
                        panel->InnerRect.Min.y + panel->InnerRect.GetHeight() * 0.3f);
        io.AddMousePosEvent(at.x, at.y);
        for (int i = 0; i < 10; ++i) {
            CHECK(frame() == 0);
        }
        const ImGuiWindow* tooltip = ImGui::FindWindowByName("##Tooltip_00");
        CHECK((tooltip != nullptr && tooltip->Active));
        io.AddMousePosEvent(-1.0f, -1.0f);
        CHECK(frame() == 0);
    }
}

TEST_CASE("ui: closing panels gives their room to the others, not a hole")
{
    HeadlessImGui imgui;
    MainWindow window;
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playingSnapshot(), openOutput());
    }
    const ImGuiWindow* tuneInfo = ImGui::FindWindowByName(tuneInfoPanelName);
    const ImGuiWindow* playlist = ImGui::FindWindowByName(playlistPanelName);
    REQUIRE(tuneInfo != nullptr);
    REQUIRE(playlist != nullptr);
    REQUIRE(playlist->DockNode != nullptr);
    // The default layout's central node (fillCentralNode() moves the flag when it empties).
    CHECK(playlist->DockNode->IsCentralNode());
    const float tall = tuneInfo->Size.y;
    window.setPanelVisibility({{enginePanelName, false}, {outputPanelName, false}});
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playingSnapshot(), openOutput());
    }
    // Tabs beside Tune Info: it keeps the whole column, now without their tabs.
    CHECK(tuneInfo->DockIsActive);
    CHECK(tuneInfo->Size.y == doctest::Approx(tall));

    // The View menu's groups (#471): the three columns, left to right.
    {
        const std::vector<MainWindow::TabGroup> groups = window.tabGroups();
        REQUIRE(groups.size() == 5);
        CHECK(groups[0].tabs == std::vector<std::string>{browserPanelName, searchPanelName});
        CHECK(groups[1].tabs == std::vector<std::string>{playlistPanelName});
        CHECK(groups[1].labels == std::vector<std::string>{"Playlists"});
        CHECK(groups[2].tabs == std::vector<std::string>{tuneInfoPanelName, enginePanelName, outputPanelName});
        CHECK(groups[2].shown == std::vector<bool>{true, false, false});
        // Filter curves and SID Chips, never opened: without a place, each its own item, last.
        CHECK(groups[3].tabs == std::vector<std::string>{filterCurvesPanelName});
        CHECK(groups[3].node == 0);
        CHECK(groups[4].tabs == std::vector<std::string>{sidChipsWindowName});
        CHECK(groups[4].node == 0);
        CHECK(groups[4].shown == std::vector<bool>{false});
    }
    // The side columns hidden: the playlist gets the window's width; shown, they come back.
    const float narrow = playlist->Size.x;
    showGroupOf(window, browserPanelName, false);
    showGroupOf(window, tuneInfoPanelName, false);
    CHECK_FALSE(groupOf(window, browserPanelName).anyShown());
    CHECK_FALSE(groupOf(window, tuneInfoPanelName).anyShown());
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playingSnapshot(), openOutput());
    }
    CHECK(playlist->Size.x > ImGui::GetIO().DisplaySize.x * 0.95f);
    showGroupOf(window, tuneInfoPanelName, true);
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playingSnapshot(), openOutput());
    }
    // Tune Info alone, as it was when hidden.
    const auto shown = window.panelVisibility();
    CHECK(shown.at(tuneInfoPanelName));
    CHECK_FALSE(shown.at(enginePanelName));
    CHECK_FALSE(shown.at(browserPanelName));
    CHECK(playlist->Size.x < ImGui::GetIO().DisplaySize.x * 0.8f);
    CHECK(playlist->Size.x > narrow);
}

TEST_CASE("ui: the Playlists panel hides like the others, and its empty node gives its room away (#471)")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGui::GetIO().DisplaySize = ImVec2(1280.0f, 800.0f);
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            imgui.frame(window, playingSnapshot(), openOutput());
        }
    };
    frames(3);
    ImGuiWindow* browser = ImGui::FindWindowByName(browserPanelName);
    ImGuiWindow* playlist = ImGui::FindWindowByName(playlistPanelName);
    ImGuiWindow* tuneInfo = ImGui::FindWindowByName(tuneInfoPanelName);
    REQUIRE(browser != nullptr);
    REQUIRE(playlist != nullptr);
    REQUIRE(tuneInfo != nullptr);
    REQUIRE(playlist->DockNode != nullptr);
    const ImGuiID playlistNode = playlist->DockId;
    REQUIRE(playlist->DockNode->IsCentralNode());
    // Alone in its node: no dock tab row (its own tab bar has the grip and the X).
    CHECK(playlist->DockNode->IsNoTabBar());
    CHECK((playlist->Flags & ImGuiWindowFlags_NoTitleBar) != 0);
    const float browserWidth = browser->Size.x;
    const float playlistWidth = playlist->Size.x;
    const float infoWidth = tuneInfo->Size.x;
    CHECK(window.panelVisibility().at(playlistPanelTitle));

    // Hidden: the flag leaves its node for one that has windows, and its neighbour in
    // the split (the info column) takes its room, as when any other panel closes.
    window.showTab(playlistPanelName, false);
    frames(4);
    CHECK_FALSE(playlist->Active);
    CHECK_FALSE(window.panelVisibility().at(playlistPanelTitle));
    CHECK(playlist->DockId == playlistNode); // it remembers its place
    const ImGuiDockNode* empty = ImGui::DockBuilderGetNode(playlistNode);
    REQUIRE(empty != nullptr);
    CHECK_FALSE(empty->IsCentralNode());
    CHECK(browser->Size.x + tuneInfo->Size.x == doctest::Approx(1280.0f).epsilon(0.02));
    CHECK(browser->Size.x == doctest::Approx(browserWidth).epsilon(0.02));
    CHECK(tuneInfo->Size.x > infoWidth * 1.5f);
    // The View menu lists it still, as a group of its own.
    const MainWindow::TabGroup group = groupOf(window, playlistPanelName);
    CHECK(group.node == playlistNode);
    CHECK(group.shown == std::vector<bool>{false});

    // Shown again: back in its node, the columns as they were.
    window.showTab(playlistPanelName, true);
    frames(4);
    CHECK(playlist->Active);
    CHECK(playlist->DockId == playlistNode);
    CHECK(playlist->DockIsActive);
    CHECK(playlist->Size.x == doctest::Approx(playlistWidth).epsilon(0.02));
    CHECK(browser->Size.x == doctest::Approx(browserWidth).epsilon(0.02));
    CHECK(tuneInfo->Size.x == doctest::Approx(infoWidth).epsilon(0.02));

    // Another panel docked over it: a dock tab row for both, as for any window, and the
    // View menu has them as one group.
    ImGui::DockBuilderDockWindow(tuneInfoPanelName, playlistNode);
    frames(4);
    REQUIRE(tuneInfo->DockId == playlistNode);
    REQUIRE(playlist->DockNode != nullptr);
    CHECK(playlist->DockNode->Windows.Size == 2);
    CHECK_FALSE(playlist->DockNode->IsNoTabBar());
    CHECK(playlist->DockNode->TabBar != nullptr);
    CHECK(groupOf(window, playlistPanelName).tabs.size() == 2);
    CHECK(groupOf(window, tuneInfoPanelName).node == playlistNode);
    // Every panel of a column hidden: the group is still listed, by the node remembered.
    window.showGroup(playlistNode, false);
    frames(4);
    CHECK_FALSE(playlist->Active);
    CHECK_FALSE(tuneInfo->Active);
    CHECK(groupOf(window, playlistPanelName).tabs.size() == 2);
    CHECK_FALSE(groupOf(window, playlistPanelName).anyShown());
    window.showGroup(playlistNode, true);
    frames(4);
    CHECK(playlist->Active);
    CHECK(tuneInfo->Active);
    CHECK(playlist->DockId == playlistNode);
}

TEST_CASE("ui: the grip in the Playlists tab bar drags the window out, to a tab of another column (#471)")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 800.0f);
    io.ConfigErrorRecoveryEnableAssert = false;
    const auto frame = [&] {
        imgui.frame(window, playingSnapshot(), openOutput());
        CHECK(ImGui::GetCurrentContext()->ErrorCountCurrentFrame == 0);
    };
    for (int i = 0; i < 3; ++i) {
        frame();
    }
    ImGuiWindow* browser = ImGui::FindWindowByName(browserPanelName);
    ImGuiWindow* playlist = ImGui::FindWindowByName(playlistPanelName);
    REQUIRE(browser != nullptr);
    REQUIRE(playlist != nullptr);
    REQUIRE(playlist->DockIsActive);
    const ImGuiID playlistNode = playlist->DockId;
    const ImGuiID browserNode = browser->DockId;
    const ImGuiID grip = playlist->GetID("##grip");
    // The grip is at the window's top left corner.
    const ImVec2 at(playlist->Pos.x + ImGui::GetStyle().WindowPadding.x + 6.0f,
                    playlist->Pos.y + ImGui::GetFrameHeight() * 0.5f);
    io.AddMousePosEvent(at.x, at.y);
    frame();
    frame();
    REQUIRE(ImGui::GetCurrentContext()->HoveredId == grip);
    // Pressed and dragged well away: the window leaves its node and follows the mouse.
    io.AddMouseButtonEvent(0, true);
    frame();
    for (int i = 1; i <= 10; ++i) {
        io.AddMousePosEvent(at.x - 30.0f * i, at.y + 30.0f * i);
        frame();
    }
    CHECK_FALSE(playlist->DockIsActive);
    CHECK(ImGui::GetCurrentContext()->MovingWindow == playlist);
    // Let go over the middle of the Browser's column: docked there, as its tab.
    const ImVec2 middle(browser->Pos.x + browser->Size.x * 0.5f, browser->Pos.y + browser->Size.y * 0.5f);
    for (int i = 1; i <= 10; ++i) {
        io.AddMousePosEvent(at.x + (middle.x - at.x) * i / 10.0f, at.y + (middle.y - at.y) * i / 10.0f);
        frame();
    }
    frame();
    io.AddMouseButtonEvent(0, false);
    for (int i = 0; i < 4; ++i) {
        frame();
    }
    CHECK(playlist->DockIsActive);
    CHECK(playlist->DockId == browserNode);
    REQUIRE(playlist->DockNode != nullptr);
    CHECK(playlist->DockNode->Windows.Size == 3);
    CHECK_FALSE(playlist->DockNode->IsNoTabBar()); // the column's tab row has it now
    CHECK(groupOf(window, playlistPanelName).node == browserNode);
    // Its old node, now empty, isn't the central one any more (no hole).
    if (const ImGuiDockNode* old = ImGui::DockBuilderGetNode(playlistNode)) {
        CHECK_FALSE(old->IsCentralNode());
    }
}

TEST_CASE("ui: the panels keep their proportions when the window is resized")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGui::GetIO().DisplaySize = ImVec2(1100.0f, 720.0f);
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playingSnapshot(), openOutput());
    }
    const auto widthOf = [](const char* name) {
        const ImGuiWindow* panel = ImGui::FindWindowByName(name);
        REQUIRE(panel != nullptr);
        return panel->Size.x;
    };
    const auto heightOf = [](const char* name) { return ImGui::FindWindowByName(name)->Size.y; };
    const float nowPlaying = widthOf(tuneInfoPanelName) / 1100.0f;
    const float engine = widthOf(enginePanelName) / 1100.0f;

    for (const ImVec2 size : {ImVec2(480.0f, 320.0f), ImVec2(1900.0f, 1000.0f), ImVec2(1100.0f, 720.0f)}) {
        CAPTURE(size.x);
        ImGui::GetIO().DisplaySize = size;
        for (int i = 0; i < 3; ++i) {
            imgui.frame(window, playingSnapshot(), openOutput());
        }
        // Each column keeps its share of the width (the separator takes a few points).
        CHECK(widthOf(tuneInfoPanelName) / size.x == doctest::Approx(nowPlaying).epsilon(0.03));
        CHECK(widthOf(enginePanelName) / size.x == doctest::Approx(engine).epsilon(0.03));
        CHECK(widthOf(outputPanelName) == doctest::Approx(widthOf(enginePanelName)));
        // No panel collapses to a sliver, even at the smallest window.
        for (const char* name : {tuneInfoPanelName, enginePanelName, outputPanelName}) {
            CAPTURE(name);
            CHECK(widthOf(name) > size.x / 4.0f);
            // Tabs in the info column, which is the whole height.
            CHECK(heightOf(name) > size.y / 2.0f);
        }
    }
}

TEST_CASE("ui: the player's keys")
{
    HeadlessImGui imgui;
    MainWindow window;
    const PlayerSnapshot playing = playingSnapshot();
    // Shortcut routes register a frame before they fire.
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playing);
    }

    CHECK(press(imgui, window, playing, ImGuiKey_Space).playPause);
    CHECK(press(imgui, window, playing, ImGuiKey_Escape).stop);
    CHECK(press(imgui, window, playing, ImGuiKey_F).playForever == std::optional<bool>(true));
    PlayerSnapshot forever = playing;
    forever.songEnd.playForever = true;
    CHECK(press(imgui, window, forever, ImGuiKey_F).playForever == std::optional<bool>(false));
    CHECK(press(imgui, window, playing, ImGuiKey_LeftArrow).previousSubtune);
    CHECK(press(imgui, window, playing, ImGuiKey_RightArrow).nextSubtune);

    // Tab doesn't compare the engines any more: it goes round the lists (library panels test).
    CHECK_FALSE(press(imgui, window, playing, ImGuiKey_Tab).compareProfile.has_value());

    // A seek makes the player busy at once (it holds the output) until the new position
    // is heard. Before that, a second press adds up.
    PlayerSnapshot seeking = playing;
    seeking.busy = true;
    const Commands forward = press(imgui, window, seeking, ImGuiMod_Shift | ImGuiKey_RightArrow);
    REQUIRE(forward.seekMs.has_value());
    CHECK(*forward.seekMs == 93'500u);
    const Commands again = press(imgui, window, seeking, ImGuiMod_Shift | ImGuiKey_RightArrow);
    REQUIRE(again.seekMs.has_value());
    CHECK(*again.seekMs == 103'500u);
    // Heard: from the audible position again.
    imgui.frame(window, playing);
    const Commands back10 = press(imgui, window, playing, ImGuiMod_Shift | ImGuiKey_LeftArrow);
    REQUIRE(back10.seekMs.has_value());
    CHECK(*back10.seekMs == 73'500u);
}

TEST_CASE("ui: without a tune, only the modes work")
{
    HeadlessImGui imgui;
    MainWindow window;
    const PlayerSnapshot empty;
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, empty);
    }
    CHECK_FALSE(press(imgui, window, empty, ImGuiKey_Space).playPause);
    CHECK_FALSE(press(imgui, window, empty, ImGuiKey_Escape).stop);
    CHECK_FALSE(press(imgui, window, empty, ImGuiMod_Shift | ImGuiKey_RightArrow).seekMs);
    // A mode, like the engine.
    CHECK(press(imgui, window, empty, ImGuiKey_F).playForever.has_value());
}

TEST_CASE("ui: the seek bar seeks where it's let go")
{
    HeadlessImGui imgui;
    MainWindow window;
    const PlayerSnapshot playing = playingSnapshot();
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playing, openOutput());
    }
    ImGuiWindow* transport = ImGui::FindWindowByName(topBarName);
    REQUIRE(transport != nullptr);
    const ImGuiID bar = ImHashStr("##bar", 0, ImHashStr("seekbar", 0, transport->ID));

    // Find it: down the bar, under the buttons, until the mouse is over it.
    ImGuiIO& io = ImGui::GetIO();
    const ImRect inner = transport->InnerRect;
    const float barX = inner.Min.x + 100.0f;
    std::optional<float> barY;
    for (float y = inner.Min.y; y < inner.Max.y && !barY; y += 2.0f) {
        io.AddMousePosEvent(barX, y);
        imgui.frame(window, playing, openOutput());
        if (ImGui::GetCurrentContext()->HoveredId == bar) {
            barY = y;
        }
    }
    REQUIRE(barY);

    // Its far end: it's as wide as the buttons above it, not the window.
    float barRight = barX;
    for (float x = barX; x < inner.Max.x; x += 4.0f) {
        io.AddMousePosEvent(x, *barY);
        imgui.frame(window, playing, openOutput());
        if (ImGui::GetCurrentContext()->HoveredId == bar) {
            barRight = x;
        }
    }
    CHECK(barRight < inner.Min.x + inner.GetWidth() * 0.5f);

    // A click in the middle: about half the length. Nothing until it's let go.
    io.AddMousePosEvent((inner.Min.x + barRight) * 0.5f, *barY);
    imgui.frame(window, playing, openOutput());
    io.AddMouseButtonEvent(0, true);
    CHECK_FALSE(imgui.frame(window, playing, openOutput()).seekMs);
    io.AddMouseButtonEvent(0, false);
    const Commands clicked = imgui.frame(window, playing, openOutput());
    REQUIRE(clicked.seekMs);
    CHECK(*clicked.seekMs > playing.lengthMs * 4 / 10);
    CHECK(*clicked.seekMs < playing.lengthMs * 6 / 10);

    // Dragged to the far left, and let go there: the start.
    io.AddMouseButtonEvent(0, true);
    imgui.frame(window, playing, openOutput());
    io.AddMousePosEvent(inner.Min.x - 50.0f, *barY);
    CHECK_FALSE(imgui.frame(window, playing, openOutput()).seekMs);
    io.AddMouseButtonEvent(0, false);
    const Commands dragged = imgui.frame(window, playing, openOutput());
    REQUIRE(dragged.seekMs);
    CHECK(*dragged.seekMs == 0);

    // Without a tune there's nothing to seek.
    io.AddMousePosEvent(barX, *barY);
    imgui.frame(window, PlayerSnapshot{}, openOutput());
    io.AddMouseButtonEvent(0, true);
    imgui.frame(window, PlayerSnapshot{}, openOutput());
    io.AddMouseButtonEvent(0, false);
    CHECK_FALSE(imgui.frame(window, PlayerSnapshot{}, openOutput()).seekMs);
}

TEST_CASE("ui: a layout saved before the player panels existed is replaced")
{
    HeadlessImGui imgui;
    // An ini from the first version of the window: only Now Playing, docked.
    const char* oldIni = "[Window][Now Playing]\nPos=0,19\nSize=1280,781\nCollapsed=0\n"
                         "DockId=0x8B93E3BD,0\n\n"
                         "[Docking][Data]\nDockSpace ID=0x8B93E3BD Window=0xA787BDB4 Pos=0,19 "
                         "Size=1280,781 CentralNode=1 Selected=0x6ED1E4F2\n";
    ImGui::LoadIniSettingsFromMemory(oldIni);
    MainWindow window;
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playingSnapshot());
    }
    for (const char* name : {tuneInfoPanelName, enginePanelName, outputPanelName}) {
        CAPTURE(name);
        ImGuiWindow* panel = ImGui::FindWindowByName(name);
        REQUIRE(panel != nullptr);
        CHECK(panel->DockIsActive);
    }
}

TEST_CASE("ui: a layout with the old Transport panel gets the default layout once")
{
    HeadlessImGui imgui;
    // Tune Info over Transport in the middle, as before the top bar.
    const char* oldIni = "[Window][Tune Info]\nPos=0,19\nSize=640,500\nCollapsed=0\n"
                         "DockId=0x00000001,0\n\n"
                         "[Window][Transport]\nPos=0,519\nSize=640,281\nCollapsed=0\n"
                         "DockId=0x00000002,0\n\n"
                         "[Docking][Data]\nDockSpace ID=0x8B93E3BD Pos=0,19 Size=1280,781 "
                         "Split=Y\n  DockNode ID=0x00000001 Parent=0x8B93E3BD SizeRef=1280,500 "
                         "CentralNode=1\n  DockNode ID=0x00000002 Parent=0x8B93E3BD "
                         "SizeRef=1280,281\n";
    ImGui::LoadIniSettingsFromMemory(oldIni);
    MainWindow window;
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playingSnapshot(), openOutput());
    }
    CHECK(ImGui::FindWindowSettingsByID(ImHashStr("Transport")) == nullptr);
    // The default layout: Tune Info, Engine and Output as tabs in that order in the right
    // column, Tune Info in front.
    const ImGuiWindow* tuneInfo = ImGui::FindWindowByName(tuneInfoPanelName);
    const ImGuiWindow* engine = ImGui::FindWindowByName(enginePanelName);
    REQUIRE(tuneInfo != nullptr);
    REQUIRE(engine != nullptr);
    CHECK(tuneInfo->DockIsActive);
    REQUIRE(tuneInfo->DockNode != nullptr);
    CHECK(tuneInfo->DockNode == engine->DockNode);
    const ImGuiTabBar* tabs = tuneInfo->DockNode->TabBar;
    REQUIRE(tabs != nullptr);
    REQUIRE(tabs->Tabs.Size == 3);
    CHECK(std::string_view(tabs->Tabs[0].Window->Name) == tuneInfoPanelName);
    CHECK(std::string_view(tabs->Tabs[1].Window->Name) == enginePanelName);
    CHECK(std::string_view(tabs->Tabs[2].Window->Name) == outputPanelName);
    CHECK(tabs->SelectedTabId == tuneInfo->TabId);

    // Saved and loaded again, the layout stays the user's.
    const std::string saved = ImGui::SaveIniSettingsToMemory();
    CHECK(saved.find("[Window][Transport]") == std::string::npos);
}

TEST_CASE("ui: the top bar draws in every state, and drawing it asks for nothing")
{
    HeadlessImGui imgui;
    MainWindow window;
    PlayerSnapshot snapshot = playingSnapshot();
    snapshot.tuneHeard = true;
    auto longTune = std::make_shared<TuneInfo>(*snapshot.tune);
    longTune->title = std::string(200, 'W');
    longTune->subtunes = 120;
    longTune->startSubtune = 7;
    for (const ImVec2 size : {ImVec2(1280.0f, 800.0f), ImVec2(480.0f, 320.0f)}) {
        ImGui::GetIO().DisplaySize = size;
        for (int state = 0; state < 4; ++state) {
            PlayerSnapshot shown = state == 0 ? PlayerSnapshot{} : snapshot;
            if (state == 2) {
                shown.tune = longTune;
                shown.subtune = 99;
                shown.songEnd.playForever = true;
            } else if (state == 3) {
                shown.activity = PlayerActivity::Seeking;
                shown.seekTargetMs = 120'000;
            }
            for (int i = 0; i < 2; ++i) {
                const Commands c = imgui.frame(window, shown, openOutput());
                CHECK_FALSE(c.playPause);
                CHECK_FALSE(c.subtune);
                CHECK_FALSE(c.seekMs);
                CHECK_FALSE(c.volume);
                CHECK_FALSE(c.muted);
                CHECK_FALSE(c.playModes);
                CHECK_FALSE(c.playForever);
            }
        }
    }
    const ImGuiWindow* bar = ImGui::FindWindowByName(topBarName);
    REQUIRE(bar != nullptr);
    CHECK(bar->Active);
}

TEST_CASE("ui: a long tooltip wraps (#451: the Just songs button's spanned a 1080p window)")
{
    HeadlessImGui imgui;
    MainWindow window;
    const PlayerSnapshot playing = playingSnapshot();
    LibraryView library;
    library.playModes.allSubtunes = true;
    library.playModes.justSongs = true;
    library.skipShorterMs = 15000;
    const auto frame = [&] {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        window.draw(playing, openOutput(), {}, library);
        ImGui::Render();
    };
    for (int i = 0; i < 3; ++i) {
        frame();
    }
    ImGuiWindow* bar = ImGui::FindWindowByName(topBarName);
    REQUIRE(bar != nullptr);
    const ImGuiID button = ImHashStr("##allsubtunes", 0, bar->ID);
    ImGuiIO& io = ImGui::GetIO();
    std::optional<ImVec2> over;
    for (float y = bar->InnerRect.Min.y + 2.0f; y < bar->InnerRect.Max.y && !over; y += 6.0f) {
        for (float x = bar->InnerRect.Min.x; x < bar->InnerRect.Max.x && !over; x += 4.0f) {
            io.AddMousePosEvent(x, y);
            frame();
            if (ImGui::GetCurrentContext()->HoveredId == button) {
                over = ImVec2(x, y);
            }
        }
    }
    REQUIRE(over);
    for (int i = 0; i < 90; ++i) {
        frame();
    }
    ImGuiWindow* tooltip = ImGui::FindWindowByName("##Tooltip_00");
    REQUIRE(tooltip != nullptr);
    CHECK(tooltip->Active);
    // The text is about 150 characters: one line would be some 900 px at this size.
    const float limit = ImGui::GetFontSize() * widgets::tooltipWrapEm + 2.0f * ImGui::GetStyle().WindowPadding.x;
    CHECK(tooltip->Size.x <= limit);
    CHECK(tooltip->Size.y > 2.5f * ImGui::GetFontSize()); // more than one line of it
}

TEST_CASE("ui: the top bar's buttons are hovered where they're drawn")
{
    HeadlessImGui imgui;
    MainWindow window;
    const PlayerSnapshot playing = playingSnapshot();
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playing, openOutput());
    }
    ImGuiWindow* bar = ImGui::FindWindowByName(topBarName);
    REQUIRE(bar != nullptr);
    const ImGuiID previous = ImHashStr("##previous", 0, bar->ID);
    ImGuiIO& io = ImGui::GetIO();
    const float x = bar->InnerRect.Min.x + 10.0f;
    std::optional<float> first;
    std::optional<float> last;
    for (float y = 0.0f; y < 300.0f; y += 1.0f) {
        io.AddMousePosEvent(x, y);
        imgui.frame(window, playing, openOutput());
        if (ImGui::GetCurrentContext()->HoveredId == previous) {
            first = first.value_or(y);
            last = y;
        }
    }
    REQUIRE(first);
    CHECK(*first >= bar->Pos.y);
    CHECK(*last <= bar->Pos.y + bar->Size.y);

    // Its tooltip comes up by the mouse, not under the bar: ImGui keeps windows inside
    // the viewport's work area, so a bar that took its room out of it had them pushed
    // below it.
    const float y = *first + 3.0f;
    io.AddMousePosEvent(x, y);
    for (int i = 0; i < 90; ++i) {
        imgui.frame(window, playing, openOutput());
    }
    ImGuiWindow* tooltip = ImGui::FindWindowByName("##Tooltip_00");
    REQUIRE(tooltip != nullptr);
    CHECK(tooltip->Active);
    CHECK(tooltip->Pos.y > y);
    CHECK(tooltip->Pos.y < y + 30.0f);
}

TEST_CASE("ui: idle frames ask for no follow-up frames")
{
    HeadlessImGui imgui;
    MainWindow window;
    FrameScheduler scheduler;
    const auto now = FrameScheduler::Clock::now();
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playingSnapshot(), openOutput());
    }
    // Save the ini state change of the first frames out of the way.
    ImGui::GetCurrentContext()->SettingsDirtyTimer = 0.0f;
    scheduleImGuiFrames(scheduler, now);
    CHECK_FALSE(scheduler.timeUntilNextFrame(now).has_value());
}

TEST_CASE("ui: trickled input and a held mouse button keep frames coming")
{
    HeadlessImGui imgui;
    MainWindow window;
    imgui.frame(window);
    ImGui::GetCurrentContext()->SettingsDirtyTimer = 0.0f;

    FrameScheduler scheduler;
    const auto now = FrameScheduler::Clock::now();
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(5.0f, 400.0f);
    io.AddMouseButtonEvent(0, true);
    io.AddMouseButtonEvent(0, false); // trickled: the release waits for the next frame
    imgui.frame(window);
    scheduleImGuiFrames(scheduler, now);
    CHECK(scheduler.timeUntilNextFrame(now) == FrameScheduler::Duration::zero());
}

} // namespace
} // namespace flipsid::ui
