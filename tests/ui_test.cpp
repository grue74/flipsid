// SPDX-License-Identifier: GPL-2.0-or-later
//
// The ui module without a window: embedded fonts, the theme, and whole frames of the main
// window drawn by ImGui with a stand-in renderer.

#include <flipsid/ui/context.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/theme.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <chrono>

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

    ~HeadlessImGui() { ImGui::DestroyContext(); }

    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;

    Commands frame(MainWindow& window, const NowPlaying& nowPlaying)
    {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        const Commands commands = window.draw(nowPlaying);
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

TEST_CASE("ui: the main window draws with and without a file, and docks Now Playing")
{
    HeadlessImGui imgui;
    MainWindow window;
    for (int i = 0; i < 3; ++i) {
        const Commands commands = imgui.frame(window, {});
        CHECK_FALSE(commands.openFile);
        CHECK_FALSE(commands.quit);
    }

    NowPlaying nowPlaying;
    nowPlaying.path = "/music/C64Music/MUSICIANS/H/Hubbard_Rob/Commando.sid";
    nowPlaying.subtune = 2;
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, nowPlaying);
    }

    ImGuiWindow* panel = ImGui::FindWindowByName(nowPlayingPanelName);
    REQUIRE(panel != nullptr);
    CHECK(panel->DockIsActive);
    CHECK(panel->Active);
}

TEST_CASE("ui: idle frames ask for no follow-up frames")
{
    HeadlessImGui imgui;
    MainWindow window;
    FrameScheduler scheduler;
    const auto now = FrameScheduler::Clock::now();
    for (int i = 0; i < 3; ++i) {
        imgui.frame(window, {});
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
    imgui.frame(window, {});
    ImGui::GetCurrentContext()->SettingsDirtyTimer = 0.0f;

    FrameScheduler scheduler;
    const auto now = FrameScheduler::Clock::now();
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(5.0f, 400.0f);
    io.AddMouseButtonEvent(0, true);
    io.AddMouseButtonEvent(0, false); // trickled: the release waits for the next frame
    imgui.frame(window, {});
    scheduleImGuiFrames(scheduler, now);
    CHECK(scheduler.timeUntilNextFrame(now) == FrameScheduler::Duration::zero());
}

} // namespace
} // namespace flipsid::ui
