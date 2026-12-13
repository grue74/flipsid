// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Settings window and what the main window does for the settings (File > Settings,
// Cmd/Ctrl+,, which panels are open), drawn by ImGui without a window.

#include <flipsid/ui/context.h>
#include <flipsid/ui/floating_windows.h>
#include <flipsid/ui/theme.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/settings_window.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <map>
#include <memory>
#include <optional>
#include <string>

namespace flipsid::ui {
namespace {

// Like ui_test.cpp's: textures are marked uploaded, nothing is drawn.
class Headless {
public:
    Headless()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
        io.DisplaySize = ImVec2(1280.0f, 800.0f);
        setupContext(nullptr, 1.0f);
    }
    ~Headless() { destroyContext(); }
    Headless(const Headless&) = delete;
    Headless& operator=(const Headless&) = delete;

    struct Result {
        Commands commands;
        SettingsEdits edits;
    };

    Result frame(MainWindow& main, SettingsWindow& settingsWindow, const Settings& settings,
                 const SettingsStatus& status = {}, const PlayerSnapshot& player = {})
    {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        Result result;
        result.commands = main.draw(player, OutputView{});
        result.edits = settingsWindow.draw(settings, status);
        drawFloatingWindowFrames(); // as the app does, before Render()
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
        return result;
    }
};

TEST_CASE("ui settings: the window draws only when opened, and changes nothing by itself")
{
    Headless imgui;
    MainWindow main;
    SettingsWindow window;
    Settings settings;
    settings.hvscPath = "/music/C64Music";
    settings.romDirectory = "/roms";
    C64Roms roms;
    roms.directory = "/roms";
    roms.basic.data.assign(basicRomSize, 0);
    roms.basic.description = "C64 BASIC V2";
    roms.problems = {"KERNAL: not found", "CHARGEN: skipped /roms/chargen (100 bytes, not 4096)"};
    SettingsStatus status;
    status.hvsc = {"HVSC with Songlengths.md5 and STIL.txt", false};
    status.songlengths = {"Not found", true};
    status.roms = &roms;

    for (int i = 0; i < 2; ++i) {
        const auto result = imgui.frame(main, window, settings, status);
        CHECK_FALSE(result.edits.settings.has_value());
        CHECK_FALSE(result.edits.browse.has_value());
    }
    CHECK_FALSE(window.isOpen());
    ImGuiWindow* found = ImGui::FindWindowByName(settingsWindowName);
    CHECK((found == nullptr || !found->Active));

    window.open();
    for (int i = 0; i < 3; ++i) {
        const auto result = imgui.frame(main, window, settings, status);
        CHECK_FALSE(result.edits.settings.has_value());
        CHECK_FALSE(result.edits.browse.has_value());
    }
    CHECK(window.isOpen());
    found = ImGui::FindWindowByName(settingsWindowName);
    REQUIRE(found != nullptr);
    CHECK(found->Active);
    // It floats over the panels rather than docking with them.
    CHECK_FALSE(found->DockIsActive);
}

TEST_CASE("ui settings: SID files: the button only while flipSID isn't the default")
{
    Headless imgui;
    ImGui::GetIO().ConfigErrorRecoveryEnableAssert = false;
    MainWindow main;
    SettingsWindow window;
    Settings settings;
    SettingsStatus status;
    window.openPage("System");

    std::string text;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
            main.draw({}, OutputView{});
            window.draw(settings, status);
            text = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
            ImGui::Render();
            CHECK(ImGui::GetCurrentContext()->ErrorCountCurrentFrame == 0);
        }
    };
    // Another program opens them: the offer (user test, 2026-12-13).
    status.sidFilesFlipsid = false;
    frames(3);
    CHECK(text.find("Make flipSID play .sid, .psid and .rsid files") != std::string::npos);
    CHECK(text.find("Make flipSID the Default") != std::string::npos);
    CHECK(text.find("flipSID is the default") == std::string::npos);

    // flipSID opens them: it says so, with nothing to press for it.
    status.sidFilesFlipsid = true;
    frames(2);
    CHECK(text.find("flipSID is the default") != std::string::npos);
    CHECK(text.find("Make flipSID the Default") == std::string::npos);
#ifdef _WIN32
    CHECK(text.find("Default Apps...") != std::string::npos);
#endif
}

TEST_CASE("ui settings: the HVSC line: the release, the way to the HVSC window, and the check's tick")
{
    Headless imgui;
    ImGui::GetIO().ConfigErrorRecoveryEnableAssert = false;
    MainWindow main;
    SettingsWindow window;
    Settings settings;
    settings.hvscPath = "/music/sids";
    SettingsStatus status;
    // A folder of SIDs that isn't an HVSC: a warning, not a problem.
    status.hvsc = {"No DOCUMENTS/Songlengths.md5 here", false, true};
    status.hvscRelease = "Not an HVSC collection";
    window.open();

    std::string text;
    SettingsEdits last;
    bool openHvsc = false;
    std::optional<Settings> changed;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
            main.draw({}, OutputView{});
            SettingsEdits edits = window.draw(settings, status);
            text = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
            ImGui::Render();
            CHECK(ImGui::GetCurrentContext()->ErrorCountCurrentFrame == 0);
            openHvsc = openHvsc || edits.openHvsc;
            if (edits.settings) {
                changed = std::move(edits.settings);
            }
            CHECK_FALSE(edits.browse.has_value());
        }
    };
    const auto press = [&](const char* item) {
        // The items are on the shown tab's page, a scrolling child of the window.
        ImGuiWindow* found = ImGui::FindWindowByName(settingsWindowName);
        REQUIRE(found != nullptr);
        ImGuiWindow* page = nullptr;
        for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) {
            if (w->RootWindow == found && w != found && w->Active &&
                std::string_view(w->Name).find("##page") != std::string_view::npos) {
                page = w;
            }
        }
        REQUIRE(page != nullptr);
        ImGui::ActivateItemByID(page->GetID(item));
        frames(3);
    };
    frames(3);
    CHECK(text.find("No DOCUMENTS/Songlengths.md5 here") != std::string::npos);
    CHECK(text.find("Not an HVSC collection") != std::string::npos);
    // Nothing there to update: the window it opens offers the download.
    CHECK(text.find("Download\xE2\x80\xA6") != std::string::npos);
    CHECK(text.find("Update\xE2\x80\xA6") == std::string::npos);
    CHECK(text.find("Check for new HVSC releases") != std::string::npos);
    CHECK_FALSE(openHvsc);
    CHECK_FALSE(changed.has_value());

    press("###hvscUpdate");
    CHECK(openHvsc);
    CHECK_FALSE(changed.has_value());

    // The tick is a setting like the others: it comes back in the changed settings.
    press("Check for new HVSC releases");
    REQUIRE(changed.has_value());
    CHECK(changed->hvsc.checkReleases);
    CHECK(changed->hvscPath == "/music/sids");
    settings = *changed;
    changed.reset();
    press("Check for new HVSC releases");
    REQUIRE(changed.has_value());
    CHECK_FALSE(changed->hvsc.checkReleases);

    // An HVSC, and none at all.
    status.hvsc = {"HVSC with Songlengths.md5 and STIL.txt", false, false};
    status.hvscRelease = "HVSC #85";
    frames(2);
    CHECK(text.find("HVSC #85") != std::string::npos);
    CHECK(text.find("Update\xE2\x80\xA6") != std::string::npos);
    settings.hvscPath.clear();
    status.hvsc = {};
    status.hvscRelease.clear();
    frames(2);
    CHECK(text.find("No HVSC installed") != std::string::npos);
    CHECK(text.find("Download\xE2\x80\xA6") != std::string::npos);
    openHvsc = false;
    press("###hvscUpdate");
    CHECK(openHvsc);
}

TEST_CASE("ui settings: a banner that can't be read: the status bar says so, a click opens Settings at it (#417)")
{
    Headless imgui;
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigErrorRecoveryEnableAssert = false;
    MainWindow main;
    SettingsWindow window;
    Settings settings;
    settings.bannerPath = "/Users/someone/banner.png";
    main.setBannerWarning("Banner missing", "The banner image /Users/someone/banner.png isn't there.");

    std::string text;
    std::optional<SettingsPath> openAt;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
            const Commands commands = main.draw({}, OutputView{});
            window.draw(settings, {});
            text = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
            ImGui::Render();
            if (commands.openSettingsAt) {
                openAt = commands.openSettingsAt;
            }
        }
    };
    frames(3);
    CHECK(text.find("Banner missing") != std::string::npos);

    // Its place on the bar, by sweeping the mouse along it; then a click.
    ImGuiWindow* bar = ImGui::FindWindowByName("##StatusBar");
    REQUIRE(bar != nullptr);
    const float y = bar->Pos.y + bar->Size.y * 0.5f;
    for (float x = bar->Pos.x + 2.0f; x < bar->Pos.x + bar->Size.x && !openAt; x += 4.0f) {
        io.AddMousePosEvent(x, y);
        frames(1);
        if (ImGui::GetCurrentContext()->HoveredId != 0) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            frames(1);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            frames(1);
        }
    }
    REQUIRE(openAt.has_value());
    CHECK(*openAt == SettingsPath::Banner);

    // The Display page in front, where the banner is, not the first one.
    window.open(*openAt);
    frames(3);
    CHECK(text.find("Show a banner in the top bar") != std::string::npos);
    CHECK(text.find("HVSC folder") == std::string::npos);

    // Mended: the bar says nothing more.
    main.setBannerWarning({}, {});
    frames(2);
    CHECK(text.find("Banner missing") == std::string::npos);
}

TEST_CASE("ui settings: File > Settings' shortcut")
{
    Headless imgui;
    MainWindow main;
    SettingsWindow window;
    const Settings settings;
    for (int i = 0; i < 3; ++i) {
        imgui.frame(main, window, settings);
    }
    ImGuiIO& io = ImGui::GetIO();
    // ImGui swaps Cmd and Ctrl on macOS as the events come in, so Cmd is what the
    // shortcut's ImGuiMod_Ctrl means there.
    const ImGuiKey command = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
    io.AddKeyEvent(command, true);
    io.AddKeyEvent(ImGuiKey_Comma, true);
    bool opened = imgui.frame(main, window, settings).commands.openSettings;
    io.AddKeyEvent(ImGuiKey_Comma, false);
    io.AddKeyEvent(command, false);
    opened |= imgui.frame(main, window, settings).commands.openSettings;
    CHECK(opened);
}

TEST_CASE("ui settings: its keys are its own, and Escape closes it")
{
    Headless imgui;
    MainWindow main;
    SettingsWindow window;
    const Settings settings;
    PlayerSnapshot playing;
    auto tune = std::make_shared<TuneInfo>();
    tune->path = "/x/Commando.sid";
    tune->subtunes = 3;
    tune->startSubtune = 1;
    playing.tune = tune;
    playing.state = PlayState::Playing;
    playing.subtune = 1;
    window.open();
    for (int i = 0; i < 3; ++i) {
        imgui.frame(main, window, settings, {}, playing);
    }
    REQUIRE(window.isOpen());

    // Space and Escape don't reach the player while it has the focus.
    bool playerGotOne = false;
    for (const ImGuiKey key : {ImGuiKey_Space, ImGuiKey_Escape}) {
        ImGui::GetIO().AddKeyEvent(key, true);
        ImGui::GetIO().AddKeyEvent(key, false);
        for (int i = 0; i < 3; ++i) {
            const Commands c = imgui.frame(main, window, settings, {}, playing).commands;
            playerGotOne = playerGotOne || c.playPause || c.stop;
        }
    }
    CHECK_FALSE(playerGotOne);
    CHECK_FALSE(window.isOpen());

    // Closed, Escape stops the music again.
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    bool stopped = false;
    for (int i = 0; i < 3; ++i) {
        stopped = imgui.frame(main, window, settings, {}, playing).commands.stop || stopped;
    }
    CHECK(stopped);
}

TEST_CASE("ui settings: which panels are open goes to and from the settings")
{
    MainWindow main;
    const std::map<std::string, bool> all = main.panelVisibility();
    for (const char* name : {tuneInfoPanelName, enginePanelName,
                             outputPanelName, browserPanelName, searchPanelName,
                             tuneInfoPanelName}) {
        CAPTURE(name);
        CHECK(all.count(name) == 1);
    }
    for (const auto& [name, open] : all) {
        CAPTURE(name);
        // Every panel starts open but Filter curves, which waits to be asked for.
        CHECK(open == (name != filterCurvesPanelName));
    }
    main.setPanelVisibility({{outputPanelName, false}, {"A panel from the future", false}});
    const std::map<std::string, bool> after = main.panelVisibility();
    CHECK(after.at(outputPanelName) == false);
    CHECK(after.at(enginePanelName) == true);
    CHECK(after.count("A panel from the future") == 0);
}

TEST_CASE("ui settings: what the ROM folder row says")
{
    CHECK(romStatusText(nullptr, "").find("Not set") == 0);
    // Not set: ROMs beside the app (a distribution's), or none: libsidplayfp's KERNAL.
    CHECK(romStatusText(nullptr, "", "/app/roms").find("flipSID's own") != std::string::npos);
    CHECK(romStatusText(nullptr, "", "/app/roms").find("/app/roms") != std::string::npos);
    CHECK(romStatusText(nullptr, "").find("won't play") != std::string::npos);
    CHECK(romStatusText(nullptr, "/roms").find("Looking") == 0);

    C64Roms other;
    other.directory = "/old";
    CHECK(romStatusText(&other, "/roms").find("Looking") == 0); // still reading the new one

    C64Roms none;
    none.directory = "/roms";
    none.problems = {"KERNAL: not found", "BASIC: skipped /roms/basic (10 bytes, not 8192)",
                     "CHARGEN: not found"};
    const std::string noneText = romStatusText(&none, "/roms");
    CHECK(noneText.find("No C64 ROMs here") == 0);
    CHECK(noneText.find("not found") == std::string::npos);
    CHECK(noneText.find("10 bytes") != std::string::npos);

    C64Roms some;
    some.directory = "/roms";
    some.kernal.data.assign(kernalRomSize, 0);
    some.kernal.description = "C64 KERNAL third revision";
    some.chargen.data.assign(chargenRomSize, 0);
    some.chargen.description = "C64 character generator";
    some.problems = {"BASIC: not found"};
    CHECK(romStatusText(&some, "/roms") ==
          "KERNAL: C64 KERNAL third revision\nCHARGEN: C64 character generator\nBASIC: not found");
}

TEST_CASE("ui settings: pasted paths lose spaces and quotes")
{
    CHECK(pastedPath("  /music/C64Music \n") == "/music/C64Music");
    CHECK(pastedPath("\"C:\\Users\\Me\\C64Music\"") == "C:\\Users\\Me\\C64Music");
    CHECK(pastedPath("'/Volumes/My Disk/roms'") == "/Volumes/My Disk/roms");
    CHECK(pastedPath("\"") == "\"");
    CHECK(pastedPath("") == "");
}

} // namespace

TEST_CASE("ui settings: the front window's shadow is in its own draw list, under tooltips")
{
    // On the foreground list it lay over a tooltip that reached past the window's edge
    // (the user, 2026-11-16). The shadow's rings go past the window on its own list, with
    // a clip rect widened for them; the foreground list stays empty.
    Headless imgui;
    MainWindow main;
    SettingsWindow window;
    const Settings settings;
    for (int i = 0; i < 3; ++i) {
        imgui.frame(main, window, settings);
    }
    window.open();
    for (int i = 0; i < 3; ++i) {
        imgui.frame(main, window, settings);
    }
    // One frame by hand, looked at before Render() consumes the lists.
    ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    main.draw({}, OutputView{});
    window.draw(settings, {});
    drawFloatingWindowFrames();
    ImGuiWindow* settingsWindow = ImGui::FindWindowByName(settingsWindowName);
    REQUIRE(settingsWindow != nullptr);
    REQUIRE(settingsWindow->Active);
    REQUIRE(themeMetric(OwnMetric::FloatingShadow) > 0.0f);
    CHECK(ImGui::GetForegroundDrawList()->VtxBuffer.Size == 0);
    bool widened = false;
    for (const ImDrawCmd& cmd : settingsWindow->DrawList->CmdBuffer) {
        if (cmd.ClipRect.x < settingsWindow->Pos.x - 1.0f && cmd.ElemCount > 0) {
            widened = true;
        }
    }
    CHECK(widened);
    ImGui::Render();
}

} // namespace flipsid::ui
