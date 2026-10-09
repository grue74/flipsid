// SPDX-License-Identifier: GPL-2.0-or-later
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

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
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
    REQUIRE(f.regular != nullptr);
    REQUIRE(f.semiBold != nullptr);
    REQUIRE(f.mono != nullptr);
    CHECK(ImGui::GetIO().Fonts->Fonts[0] == f.regular); // the default font

    // Latin-1, Latin Extended-A and UI symbols are in the subsets (DESIGN §5.5).
    for (ImFont* font : {f.regular, f.semiBold, f.mono}) {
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
    ImFontBaked* inter = f.regular->GetFontBaked(bodyFontSize);
    CHECK(inter->GetCharAdvance('1') == doctest::Approx(inter->GetCharAdvance('0')));
    CHECK(inter->GetCharAdvance('1') == doctest::Approx(inter->GetCharAdvance('8')));

    ImFontBaked* mono = f.mono->GetFontBaked(monoFontSize);
    CHECK(mono->GetCharAdvance('i') == doctest::Approx(mono->GetCharAdvance('W')));
}

TEST_CASE("ui: the theme scales sizes, not the base font size")
{
    HeadlessImGui imgui(1.5f);
    const ImGuiStyle& style = ImGui::GetStyle();
    CHECK(style.FontSizeBase == doctest::Approx(bodyFontSize));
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
    CHECK(rows.size() == 2 + 35);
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
    const std::vector<PickerRow> grue = profilePickerRows(set, "", "GRUE");
    REQUIRE(grue.size() == 2);
    CHECK(grue[0].profile == nullptr);
    CHECK(grue[1].profile->name == "Lankila \xC2\xB7 6581R4AR 3488 (Grue)");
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
    // An 8580 one compares with the next 8580 one, wrapping round.
    CHECK(compareCandidate(set, "85138aeb-da58-4313-b9d0-8704dc74f502", "") ==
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

    // The Lankila segment (widgets::segmented() pushes the control's id, then the index).
    const int index = 2;
    const ImGuiID segments = ImHashStr("engine", 0, panel->ID);
    const ImGuiID lankila = ImHashStr("Lankila", 0, ImHashData(&index, sizeof(index), segments));
    const float x = panel->InnerRect.Max.x - 20.0f;
    std::optional<float> over;
    for (float y = panel->InnerRect.Min.y; y < panel->InnerRect.Max.y && !over; y += 4.0f) {
        io.AddMousePosEvent(x, y);
        CHECK(frame() == 0);
        if (ImGui::GetCurrentContext()->HoveredId == lankila) {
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
            const ImGuiID id = g.HoveredWindow == &window ? g.HoveredId : 0;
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

    // The Output panel's last control (Add device, under the Ultimate devices). It's a tab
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

TEST_CASE("ui: the Output panel's Ultimate devices: every control has a tooltip")
{
    HeadlessImGui imgui;
    MainWindow window;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 3400.0f); // nothing scrolls
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = true;
    const PlayerSnapshot snapshot = playingSnapshot();

    std::vector<UltimateDeviceSettings> devices(2);
    devices[0].id = "a";
    devices[0].name = "Party C64";
    devices[0].host = "192.168.1.64";
    devices[0].active = true;
    devices[0].product = "Ultimate II+";
    devices[0].firmware = "3.14e";
    devices[1].id = "b";
    devices[1].host = "u64.local";
    const std::vector<std::string> warnings{"firmware 3.14e is older than 3.15a"};
    std::vector<OutputView::UltimateDevice> items(2);
    items[0].settings = &devices[0];
    items[0].state = "Failed";
    items[0].message = "HTTP 403: Forbidden (password?)";
    items[0].warnings = warnings;
    items[0].problem = true;
    items[1].settings = &devices[1];
    OutputView output = openOutput();
    output.ultimateDevices = items;
    output.ultimateActive = true;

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
    const ImVec2 empty(panel->InnerRect.Min.x + 8.0f, panel->InnerRect.Min.y + 6.0f);
    const std::vector<Hoverable> found = sweepHoverables(*panel, frame);
    // Device, Volume, Mute, Stereo, Local output; per device the switch, Edit, Test,
    // Remove; Add device.
    CHECK(found.size() >= 14);
    for (const Hoverable& item : found) {
        CAPTURE(item.at.x);
        CAPTURE(item.at.y);
        CHECK(tooltipShows(item, empty, frame));
    }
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
    // The one panel no side button hides.
    CHECK(playlist->DockNode->IsCentralNode());
    const float tall = tuneInfo->Size.y;
    window.setPanelVisibility({{enginePanelName, false}, {outputPanelName, false}});
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playingSnapshot(), openOutput());
    }
    // Tabs beside Tune Info: it keeps the whole column, now without their tabs.
    CHECK(tuneInfo->DockIsActive);
    CHECK(tuneInfo->Size.y == doctest::Approx(tall));

    // The sides hidden: the playlist gets the window's width; shown, they come back.
    const float narrow = playlist->Size.x;
    window.toggleSide(MainWindow::Side::Library);
    window.toggleSide(MainWindow::Side::Info);
    CHECK_FALSE(window.sideShown(MainWindow::Side::Library));
    CHECK_FALSE(window.sideShown(MainWindow::Side::Info));
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, playingSnapshot(), openOutput());
    }
    CHECK(playlist->Size.x > ImGui::GetIO().DisplaySize.x * 0.95f);
    window.toggleSide(MainWindow::Side::Info);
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
