// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The HVSC window and the first start's question (hvsc_window.h, DESIGN §8.1), drawn by
// ImGui without a window: what each state says, what the buttons ask of the app, and the
// ways to them (the status bar's item, the empty Browser's button). The views are made
// up: no network, no disk.

#include "fixtures/headless_imgui.h"

#include <flipsid/ui/format.h>
#include <flipsid/ui/hvsc_window.h>
#include <flipsid/ui/main_window.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <memory>
#include <string>
#include <vector>

namespace flipsid::ui {
namespace {

bool has(const std::string& text, const char* part)
{
    return text.find(part) != std::string::npos;
}

// The main window and the HVSC window drawn together, as the app draws them. Keeps the
// last frame's text (ImGui's log capture) and everything asked for since clear().
struct Fixture {
    Fixture()
    {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1600.0f, 1200.0f);
        io.ConfigErrorRecoveryEnableAssert = false;
    }

    void frame()
    {
        imgui.frame([&] {
            ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
            const Commands commands = main.draw(player, {}, {}, {}, {}, view);
            HvscCommands hvsc = window.draw(view);
            text = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
            openHvsc = openHvsc || commands.openHvsc;
            openFirstStart = openFirstStart || commands.openFirstStart;
            stopped = stopped || commands.stop || commands.playPause;
            got.check = got.check || hvsc.check;
            got.cancel = got.cancel || hvsc.cancel;
            got.chooseCollection = got.chooseCollection || hvsc.chooseCollection;
            got.skipFirstStart = got.skipFirstStart || hvsc.skipFirstStart;
            const auto take = [](auto& to, auto& from) {
                if (from) {
                    to = std::move(from);
                }
            };
            take(got.update, hvsc.update);
            take(got.setCheckReleases, hvsc.setCheckReleases);
            take(got.browse, hvsc.browse);
            take(got.useFolder, hvsc.useFolder);
            take(got.download, hvsc.download);
            take(got.documents, hvsc.documents);
            take(got.openFolder, hvsc.openFolder);
            for (HvscFolderPath& folder : hvsc.checkFolders) {
                got.checkFolders.push_back(std::move(folder));
            }
        });
        CHECK(ImGui::GetCurrentContext()->ErrorCountCurrentFrame == 0);
        // The app gives a picker's answer for one frame.
        view.pickedFolder.reset();
    }

    void frames(int count)
    {
        for (int i = 0; i < count; ++i) {
            frame();
        }
    }

    void clear()
    {
        got = {};
        openHvsc = openFirstStart = stopped = false;
    }

    static ImGuiWindow* shown(const char* name)
    {
        ImGuiWindow* found = ImGui::FindWindowByName(name);
        return found != nullptr && found->Active ? found : nullptr;
    }

    // Presses an item of a window as the keyboard would (Space on it): a button, a tick, a
    // radio button; a text field starts being typed in, with its text selected.
    void press(const char* windowName, const char* item)
    {
        ImGuiWindow* found = shown(windowName);
        REQUIRE(found != nullptr);
        ImGui::ActivateItemByID(found->GetID(item));
        frames(3);
    }

    // Types into a field, over what it had, and leaves it with Enter.
    void typeInto(const char* windowName, const char* field, const char* typed)
    {
        press(windowName, field);
        test::HeadlessImGui::type(typed);
        frames(2);
        test::HeadlessImGui::pressKey(ImGuiKey_Enter);
        frames(3);
    }

    test::HeadlessImGui imgui;
    MainWindow main;
    HvscWindow window;
    PlayerSnapshot player;
    HvscView view;

    std::string text;
    HvscCommands got;
    bool openHvsc = false;
    bool openFirstStart = false;
    bool stopped = false; // the player got a key
};

// An HVSC #85 in place, with a folder and a file of the user's at its top.
HvscView installed85()
{
    HvscView view;
    view.collection = "/music/C64Music";
    view.installed = 85;
    view.isHvsc = true;
    view.ownEntries = {"custom/", "Liked Songs1.m3u"};
    view.defaultDownloadFolder = "/home/me/flipSID/C64Music";
    return view;
}

TEST_CASE("ui hvsc: sizes as text")
{
    CHECK(byteText(0) == "0 bytes");
    CHECK(byteText(1) == "1 byte");
    CHECK(byteText(870) == "870 bytes");
    CHECK(byteText(12'345) == "12 KB");
    CHECK(byteText(3'461'265) == "3.5 MB");
    CHECK(byteText(84'827'547) == "84.8 MB"); // HVSC #85's archive, as its site says it
    CHECK(byteText(542'519'714) == "543 MB");
    CHECK(byteText(12'300'000'000) == "12.3 GB");
}

TEST_CASE("ui hvsc: what is installed, and what the check found")
{
    HvscView view;
    CHECK(hvscInstalledText(view) == "Not installed yet");
    CHECK(hvscCheckText(view).text.empty());
    CHECK(hvscUpdateLabel(view) == "Download HVSC (about 85 MB)");
    view.latest = 86;
    CHECK(hvscCheckText(view).text == "HVSC #86 is the latest release");
    CHECK(hvscUpdateLabel(view) == "Download HVSC #86 (about 85 MB)");

    // A folder of SIDs.
    view.collection = "/music/sids";
    CHECK(hvscInstalledText(view) == "Not an HVSC collection");
    CHECK(hvscUpdateLabel(view) == "Download HVSC #86 (about 85 MB)");

    // An HVSC without its hv_sids.txt.
    view.isHvsc = true;
    CHECK(hvscInstalledText(view) == "HVSC, release unknown");
    CHECK(hvscUpdateLabel(view) == "Install #86");
    view.latest.reset();
    CHECK(hvscUpdateLabel(view) == "Install the latest release");

    view = installed85();
    CHECK(hvscInstalledText(view) == "HVSC #85 installed");
    CHECK(hvscCheckText(view).text.empty());
    CHECK(hvscUpdateLabel(view) == "Install the latest release");
    view.latest = 86;
    CHECK(hvscCheckText(view).text == "HVSC #86 is available");
    CHECK_FALSE(hvscCheckText(view).problem);
    CHECK(hvscUpdateLabel(view) == "Update to #86");
    view.latest = 85;
    CHECK(hvscCheckText(view).text == "Up to date (#85)");
    CHECK(hvscUpdateLabel(view) == "Install #85 again");
    // A source that is behind the collection.
    view.latest = 84;
    CHECK(hvscCheckText(view).text == "Up to date (#85)");
    CHECK(hvscUpdateLabel(view) == "Install #84");

    // A failed check says why, whatever an earlier one found.
    view.latest = 86;
    view.checkMessage = "hvsc.brona.dk didn't answer";
    CHECK(hvscCheckText(view).text == "hvsc.brona.dk didn't answer");
    CHECK(hvscCheckText(view).problem);
    view.state = HvscView::State::Checking;
    CHECK(hvscCheckText(view).text == "Checking\xE2\x80\xA6");
    CHECK_FALSE(hvscCheckText(view).problem);
}

TEST_CASE("ui hvsc: the download's size and the space it needs")
{
    HvscView view = installed85();
    // Before the server said the archive's size: HVSC #85's, with "about".
    CHECK(hvscSpaceText(view) == "Download: about 85 MB. Free space needed: about 543 MB.");
    view.freeBytes = 12'300'000'000;
    CHECK(hvscSpaceText(view) ==
          "Download: about 85 MB. Free space needed: about 543 MB (12.3 GB available).");
    view.archiveBytes = 84'827'547;
    view.neededBytes = 542'519'714;
    CHECK(hvscSpaceText(view) ==
          "Download: 84.8 MB. Free space needed: 543 MB (12.3 GB available).");
    // With no HVSC there, the free space is of the folder typed, and has its own line.
    view.isHvsc = false;
    CHECK(hvscSpaceText(view) == "Download: 84.8 MB. Free space needed: 543 MB.");
}

TEST_CASE("ui hvsc: a job's progress, in the window and on the status bar")
{
    HvscView view = installed85();
    view.latest = 86;
    CHECK(hvscProgress(view).phase.empty());
    CHECK(hvscStatusItem(view).text == "HVSC #86 is available");
    CHECK_FALSE(hvscStatusItem(view).tooltip.empty());

    // Checking alone shows nothing new on the bar: it happens at every start.
    view.state = HvscView::State::Checking;
    CHECK(hvscProgress(view).phase.empty());
    CHECK(hvscStatusItem(view).text == "HVSC #86 is available");
    view.latest = 85;
    CHECK(hvscStatusItem(view).text.empty());

    view.state = HvscView::State::Downloading;
    view.jobRelease = 86;
    // Before the server's answer.
    CHECK(hvscProgress(view).phase == "Downloading HVSC #86");
    CHECK(hvscProgress(view).bar == "0 bytes");
    CHECK(hvscProgress(view).fraction == 0.0f);
    CHECK(hvscStatusItem(view).text == "HVSC #86: downloading");
    view.done = 31'200'000;
    view.total = 84'827'547;
    CHECK(hvscProgress(view).bar == "31.2 of 84.8 MB");
    CHECK(hvscProgress(view).fraction == doctest::Approx(0.3678).epsilon(0.01));
    CHECK(hvscStatusItem(view).text == "HVSC #86: 37 %");
    // A small file (the tests' sample archive).
    view.done = 435;
    view.total = 870;
    CHECK(hvscProgress(view).bar == "435 bytes of 870 bytes");
    CHECK(hvscStatusItem(view).text == "HVSC #86: 50 %");
    // More than all of it never overfills the bar.
    view.done = 900;
    CHECK(hvscProgress(view).fraction == 1.0f);

    view.state = HvscView::State::Unpacking;
    view.done = 42'000'000;
    view.total = 84'827'547;
    view.files = 12'340;
    CHECK(hvscProgress(view).phase == "Unpacking HVSC #86");
    CHECK(hvscProgress(view).bar == "12,340 files unpacked");
    CHECK(hvscProgress(view).fraction == doctest::Approx(0.495).epsilon(0.01));
    CHECK(hvscStatusItem(view).text == "HVSC #86: unpacking");
    view.files = 1;
    CHECK(hvscProgress(view).bar == "1 file unpacked");

    view.state = HvscView::State::Installing;
    CHECK(hvscProgress(view).phase == "Installing HVSC #86");
    CHECK(hvscProgress(view).bar == "Installing\xE2\x80\xA6");
    CHECK(hvscProgress(view).fraction == 1.0f);
    CHECK(hvscStatusItem(view).text == "HVSC #86: installing");

    view.state = HvscView::State::Cancelling;
    CHECK(hvscProgress(view).phase == "Cancelling\xE2\x80\xA6");
    CHECK(hvscStatusItem(view).text == "HVSC #86: cancelling");

    // The release isn't known while an update's own check runs into the download.
    view.state = HvscView::State::Unpacking;
    view.jobRelease = 0;
    CHECK(hvscProgress(view).phase == "Unpacking HVSC");
    CHECK(hvscStatusItem(view).text == "HVSC: unpacking");
}

TEST_CASE("ui hvsc: the window draws only when opened, floats, and asks for nothing by itself")
{
    Fixture f;
    f.view = installed85();
    f.frames(3);
    CHECK_FALSE(f.window.isOpen());
    CHECK(Fixture::shown(hvscWindowName) == nullptr);
    CHECK(Fixture::shown(firstStartName) == nullptr);

    f.window.open();
    f.frames(3);
    CHECK(f.window.isOpen());
    ImGuiWindow* found = Fixture::shown(hvscWindowName);
    REQUIRE(found != nullptr);
    CHECK_FALSE(found->DockIsActive);
    CHECK(has(f.text, "HVSC #85 installed"));
    CHECK(has(f.text, "/music/C64Music"));
    CHECK(has(f.text, "Check now"));
    CHECK(has(f.text, "Check for new HVSC releases about weekly"));
    // An in-place update has no folder to look at.
    CHECK_FALSE(f.got.check);
    CHECK_FALSE(f.got.cancel);
    CHECK_FALSE(f.got.update);
    CHECK_FALSE(f.got.setCheckReleases);
    CHECK_FALSE(f.got.browse);
    CHECK(f.got.checkFolders.empty());
    CHECK_FALSE(f.got.skipFirstStart);
    CHECK_FALSE(f.openHvsc);
}

TEST_CASE("ui hvsc: its keys are its own, and Escape closes it")
{
    Fixture f;
    f.view = installed85();
    auto tune = std::make_shared<TuneInfo>();
    tune->path = "/x/Commando.sid";
    tune->subtunes = 3;
    tune->startSubtune = 1;
    f.player.tune = tune;
    f.player.state = PlayState::Playing;
    f.player.subtune = 1;
    f.window.open();
    f.frames(3);
    REQUIRE(f.window.isOpen());

    for (const ImGuiKey key : {ImGuiKey_Space, ImGuiKey_Escape}) {
        test::HeadlessImGui::pressKey(key);
        f.frames(3);
    }
    CHECK_FALSE(f.stopped);
    CHECK_FALSE(f.window.isOpen());

    // Closed, Escape stops the music again.
    test::HeadlessImGui::pressKey(ImGuiKey_Escape);
    f.frames(3);
    CHECK(f.stopped);
}

TEST_CASE("ui hvsc: a new release: what the update does, and its button")
{
    Fixture f;
    f.view = installed85();
    f.view.latest = 86;
    f.view.lastCheckText = "Last checked 2026-10-12 14:03";
    f.view.archiveBytes = 84'827'547;
    f.view.neededBytes = 542'519'714;
    f.view.freeBytes = 12'300'000'000;
    f.window.open();
    f.frames(3);

    CHECK(has(f.text, "HVSC #86 is available"));
    CHECK(has(f.text, "Last checked 2026-10-12 14:03"));
    // Decision 6's words: what is replaced, what is kept, and the file inside a folder.
    CHECK(has(f.text, "DEMOS, GAMES, MUSICIANS, DOCUMENTS, update"));
    CHECK(has(f.text, "files of yours inside them included"));
    CHECK(has(f.text, "keeps everything else in the folder"));
    CHECK(has(f.text, "Yours, kept (2): custom/, Liked Songs1.m3u"));
    CHECK(has(f.text, "Download: 84.8 MB. Free space needed: 543 MB (12.3 GB available)."));
    CHECK(has(f.text, "Update to #86"));
    CHECK_FALSE(has(f.text, "Cancel"));

    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->release == 86);
    CHECK(f.got.update->folder.empty()); // over the collection
    CHECK_FALSE(f.got.check);

    f.clear();
    f.press(hvscWindowName, "Check now");
    CHECK(f.got.check);
    CHECK_FALSE(f.got.update);

    // The tick is the setting's: the app changes it.
    f.clear();
    f.press(hvscWindowName, "Check for new HVSC releases about weekly");
    REQUIRE(f.got.setCheckReleases);
    CHECK(*f.got.setCheckReleases);
    f.view.checkReleases = true;
    f.clear();
    f.press(hvscWindowName, "Check for new HVSC releases about weekly");
    REQUIRE(f.got.setCheckReleases);
    CHECK_FALSE(*f.got.setCheckReleases);

    // Without the space for it there's no update.
    f.clear();
    f.view.spaceShort = true;
    f.view.freeBytes = 100'000'000;
    f.frames(2);
    CHECK(has(f.text, "isn't enough free space"));
    f.press(hvscWindowName, "###update");
    CHECK_FALSE(f.got.update);

    // Nor with something in its way, which the window names.
    f.view.spaceShort = false;
    f.view.updateProblem = "/music/C64Music.new is in the way.";
    f.frames(2);
    CHECK(has(f.text, "/music/C64Music.new is in the way."));
    f.press(hvscWindowName, "###update");
    CHECK_FALSE(f.got.update);
    f.view.updateProblem.clear();
    f.frames(2);
    f.press(hvscWindowName, "###update");
    CHECK(f.got.update);
}

TEST_CASE("ui hvsc: before the collection's folder was looked at, neither an update nor a download")
{
    Fixture f;
    // An HVSC on a drive that takes its time: not "not an HVSC", and no Download button
    // into the default folder that would take its place in the settings.
    f.view.collection = "/Volumes/NAS/C64Music";
    f.view.defaultDownloadFolder = "/home/me/flipSID/C64Music";
    f.view.factsPending = true;
    f.view.latest = 86;
    f.window.open();
    f.frames(3);
    CHECK(has(f.text, "Looking at the folder\xE2\x80\xA6"));
    CHECK(has(f.text, "/Volumes/NAS/C64Music"));
    CHECK_FALSE(has(f.text, "Not an HVSC collection"));
    CHECK_FALSE(has(f.text, "Download HVSC"));
    CHECK_FALSE(has(f.text, "Update to"));
    ImGuiWindow* window = Fixture::shown(hvscWindowName);
    REQUIRE(window != nullptr);
    ImGui::ActivateItemByID(window->GetID("###update"));
    f.frames(3);
    CHECK_FALSE(f.got.update);
    // The check doesn't need the folder.
    f.press(hvscWindowName, "Check now");
    CHECK(f.got.check);

    // The facts are in.
    f.clear();
    f.view.factsPending = false;
    f.view.installed = 85;
    f.view.isHvsc = true;
    f.frames(2);
    CHECK(has(f.text, "HVSC #85 installed"));
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->folder.empty());
}

TEST_CASE("ui hvsc: up to date, the same release can be installed again; a failed check")
{
    Fixture f;
    f.view = installed85();
    f.view.latest = 85;
    f.window.open();
    f.frames(3);
    CHECK(has(f.text, "Up to date (#85)"));
    CHECK(has(f.text, "Install #85 again"));
    CHECK(has(f.text, "about 85 MB"));
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->release == 85);
    CHECK(f.got.update->folder.empty());

    // Never checked: the update finds the latest itself.
    f.clear();
    f.view.latest.reset();
    f.frames(2);
    CHECK(has(f.text, "Install the latest release"));
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->release == 0);

    f.clear();
    f.view.checkMessage = "Couldn't reach hvsc.brona.dk: no route to host";
    f.frames(2);
    CHECK(has(f.text, "Couldn't reach hvsc.brona.dk: no route to host"));

    // While a check runs, nothing else starts.
    f.view.checkMessage.clear();
    f.view.state = HvscView::State::Checking;
    f.frames(2);
    CHECK(has(f.text, "Checking\xE2\x80\xA6"));
    f.press(hvscWindowName, "Check now");
    f.press(hvscWindowName, "###update");
    CHECK_FALSE(f.got.check);
    CHECK_FALSE(f.got.update);
}

TEST_CASE("ui hvsc: the download's folder follows the collection's")
{
    Fixture f;
    // An HVSC, then another folder chosen as the collection (Change Folder…) that has none:
    // the download goes there, not to where the old one was.
    f.view = installed85();
    f.window.open();
    f.frames(3);
    f.view.collection = "/music/empty";
    f.view.installed.reset();
    f.view.isHvsc = false;
    f.clear();
    f.frames(2);
    CHECK(has(f.text, "Download HVSC"));
    REQUIRE_FALSE(f.got.checkFolders.empty());
    CHECK(f.got.checkFolders.back() == HvscFolderPath{HvscFolder::Download, "/music/empty"});
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->folder == "/music/empty");

    // A folder typed stays while the collection does.
    f.clear();
    f.typeInto(hvscWindowName, "##download", "/big/disk/HVSC");
    f.frames(2);
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->folder == "/big/disk/HVSC");

    // No collection: the app's default again.
    f.view.collection.clear();
    f.clear();
    f.frames(2);
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->folder == "/home/me/flipSID/C64Music");
}

TEST_CASE("ui hvsc: with no HVSC, a folder to download it into")
{
    Fixture f;
    f.view.defaultDownloadFolder = "/home/me/flipSID/C64Music";
    f.window.open();
    f.frames(3);
    CHECK(has(f.text, "Not installed yet"));
    CHECK(has(f.text, "Download HVSC"));
    CHECK(has(f.text, "About 85 MB to download, 543 MB of free space needed."));
    CHECK_FALSE(has(f.text, "keeps everything else in the folder"));
    // What it is, for a new user; the release check last, under the download (#471's
    // follow-up, user request 2026-11-13).
    CHECK(has(f.text, "flipSID works best with the latest High Voltage SID Collection"));
    CHECK(f.text.find("Download HVSC (recommended)") < f.text.find("Check for new HVSC releases"));
    // The other ways are one line until chosen (user decision 2026-11-14).
    CHECK(has(f.text, "I have SID files already"));
    CHECK_FALSE(has(f.text, "An HVSC folder"));
    // The field starts with the app's folder, and the app is asked to look at it.
    REQUIRE_FALSE(f.got.checkFolders.empty());
    CHECK(f.got.checkFolders.front() == HvscFolderPath{HvscFolder::Download, "/home/me/flipSID/C64Music"});

    f.view.downloadFolderCheck = {"12.3 GB free", false, false};
    f.clear();
    f.frames(2);
    CHECK(has(f.text, "12.3 GB free"));
    CHECK(f.got.checkFolders.empty()); // asked once, not every frame
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->release == 0);
    CHECK(f.got.update->folder == "/home/me/flipSID/C64Music");

    // Another folder typed (with the quotes Windows' "Copy as path" adds).
    f.clear();
    f.typeInto(hvscWindowName, "##download", "\"/big/disk/HVSC\"");
    REQUIRE(f.got.checkFolders.size() == 1);
    CHECK(f.got.checkFolders.front() == HvscFolderPath{HvscFolder::Download, "/big/disk/HVSC"});
    f.view.latest = 86;
    f.clear();
    f.frames(2);
    CHECK(has(f.text, "Download HVSC #86"));
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->release == 86);
    CHECK(f.got.update->folder == "/big/disk/HVSC");

    // Browse, and the picker's answer.
    f.clear();
    f.press(hvscWindowName, "###browseDownload");
    REQUIRE(f.got.browse);
    CHECK(*f.got.browse == HvscFolder::Download);
    f.clear();
    f.view.pickedFolder = HvscFolderPath{HvscFolder::Download, "/picked/C64Music"};
    f.frames(2);
    REQUIRE(f.got.checkFolders.size() == 1);
    CHECK(f.got.checkFolders.front() == HvscFolderPath{HvscFolder::Download, "/picked/C64Music"});
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->folder == "/picked/C64Music");

    // A folder that can't take it keeps the button off.
    f.clear();
    f.view.downloadFolderCheck = {"Not enough free space here: 120 MB of 543 MB", true, false};
    f.frames(2);
    CHECK(has(f.text, "Not enough free space here"));
    f.press(hvscWindowName, "###update");
    CHECK_FALSE(f.got.update);

    // A folder of SIDs as the collection: the same offer, into that folder (its SIDs at
    // the top are kept, decision 6).
    f.view.downloadFolderCheck = {};
    f.view.collection = "/music/sids";
    f.clear();
    f.frames(2);
    CHECK(has(f.text, "Not an HVSC collection"));
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->folder == "/music/sids");
}

TEST_CASE("ui hvsc: a running update: progress, Cancel, and closing the window")
{
    Fixture f;
    f.view = installed85();
    f.view.latest = 86;
    f.view.jobRelease = 86;
    f.view.state = HvscView::State::Downloading;
    f.view.done = 31'200'000;
    f.view.total = 84'827'547;
    f.window.open();
    f.frames(3);
    CHECK(has(f.text, "Downloading HVSC #86"));
    CHECK(has(f.text, "31.2 of 84.8 MB"));
    CHECK(has(f.text, "Cancel"));
    CHECK_FALSE(has(f.text, "Update to #86")); // no second one
    f.press(hvscWindowName, "Check now");
    CHECK_FALSE(f.got.check);
    f.press(hvscWindowName, "Cancel");
    CHECK(f.got.cancel);

    f.clear();
    f.view.state = HvscView::State::Cancelling;
    f.frames(2);
    CHECK(has(f.text, "Cancelling\xE2\x80\xA6"));
    f.press(hvscWindowName, "Cancel");
    CHECK_FALSE(f.got.cancel);

    f.view.state = HvscView::State::Unpacking;
    f.view.done = 42'000'000;
    f.view.files = 12'340;
    f.frames(2);
    CHECK(has(f.text, "Unpacking HVSC #86"));
    CHECK(has(f.text, "12,340 files unpacked"));
    f.press(hvscWindowName, "Cancel");
    CHECK(f.got.cancel);

    // Installing can't be stopped.
    f.clear();
    f.view.state = HvscView::State::Installing;
    f.frames(2);
    CHECK(has(f.text, "Installing HVSC #86"));
    CHECK(has(f.text, "Installing\xE2\x80\xA6"));
    f.press(hvscWindowName, "Cancel");
    CHECK_FALSE(f.got.cancel);

    // Closing the window stops nothing: the status bar goes on showing the job.
    f.view.state = HvscView::State::Unpacking;
    f.frames(2);
    test::HeadlessImGui::pressKey(ImGuiKey_Escape);
    f.frames(3);
    CHECK_FALSE(f.window.isOpen());
    CHECK_FALSE(f.got.cancel);
    CHECK(has(f.text, "HVSC #86: unpacking"));
}

TEST_CASE("ui hvsc: how the last update ended")
{
    Fixture f;
    f.view = installed85();
    f.view.installed = 86;
    f.view.latest = 86;
    f.view.resultOk = true;
    f.view.resultText = "HVSC #86 is installed.";
    f.view.added = {"NEW/"};
    f.view.replaced = {"DEMOS/", "DOCUMENTS/", "GAMES/", "MUSICIANS/", "readme.1st", "update/"};
    f.view.kept = {"custom/", "Liked Songs1.m3u"};
    f.view.noteText = "Song lengths still come from /music/Songlengths.md5.";
    f.window.open();
    f.frames(3);
    CHECK(has(f.text, "HVSC #86 is installed."));
    CHECK(has(f.text, "Added (1): NEW/"));
    CHECK(has(f.text, "Replaced (6): DEMOS/, DOCUMENTS/, GAMES/, MUSICIANS/, readme.1st, update/"));
    CHECK(has(f.text, "Kept (2): custom/, Liked Songs1.m3u"));
    CHECK(has(f.text, "Song lengths still come from /music/Songlengths.md5."));
    CHECK_FALSE(has(f.text, "HTTPS"));
    // And the way to do it again.
    CHECK(has(f.text, "Up to date (#86)"));
    CHECK(has(f.text, "Install #86 again"));

    // A long list is folded away until asked for.
    f.view.kept.clear();
    for (int i = 0; i < 12; ++i) {
        f.view.kept.push_back("mine" + std::to_string(i) + "/");
    }
    f.frames(2);
    CHECK(has(f.text, "Kept (12)"));
    CHECK_FALSE(has(f.text, "mine11/"));
    f.press(hvscWindowName, "###kept");
    CHECK(has(f.text, "mine0/, mine1/"));
    CHECK(has(f.text, "mine11/"));

    // A failure, and the day the server moves to HTTPS.
    f.view.installed = 85;
    f.view.resultOk = false;
    f.view.resultText = "The download failed: the server now sends this download to HTTPS";
    f.view.httpsNote = true;
    f.view.added.clear();
    f.view.replaced.clear();
    f.view.kept.clear();
    f.view.noteText.clear();
    f.frames(2);
    CHECK(has(f.text, "The download failed: the server now sends this download to HTTPS"));
    CHECK(has(f.text, "hvsc.c64.org"));
    CHECK_FALSE(has(f.text, "Kept ("));
    CHECK(has(f.text, "Update to #86")); // to try again

    // An update that first asks which release is the latest: an update already, with
    // Cancel, not the idle form with a button that is off.
    f.clear();
    f.view.state = HvscView::State::Starting;
    f.view.jobRelease = 0;
    f.frames(2);
    CHECK(has(f.text, "Looking for the latest release\xE2\x80\xA6"));
    CHECK(has(f.text, "HVSC: starting")); // the status bar's item
    CHECK_FALSE(has(f.text, "Checking\xE2\x80\xA6"));
    CHECK_FALSE(has(f.text, "The download failed"));
    f.press(hvscWindowName, "Cancel");
    CHECK(f.got.cancel);
    f.clear();
    f.press(hvscWindowName, "Check now");
    CHECK_FALSE(f.got.check);

    // A running job shows itself, not the last one's end.
    f.view.state = HvscView::State::Downloading;
    f.view.jobRelease = 86;
    f.frames(2);
    CHECK_FALSE(has(f.text, "The download failed"));
}

TEST_CASE("ui hvsc: the first start's question appears when asked, and Skip and Escape skip it")
{
    Fixture f;
    f.view.defaultDownloadFolder = "/home/me/flipSID/C64Music";
    f.frames(3);
    CHECK(Fixture::shown(firstStartName) == nullptr);

    f.view.askFirstStart = true;
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);
    CHECK_FALSE(f.window.isOpen()); // the question isn't the window
    // The recommendation first, then two ways; the second opens only when chosen (user
    // decisions 2026-11-13 and -14).
    CHECK(has(f.text, "flipSID works best with the latest High Voltage SID Collection"));
    CHECK(has(f.text, "Download HVSC (recommended)"));
    CHECK(has(f.text, "About 85 MB to download, 543 MB of free space needed."));
    CHECK(has(f.text, "I have SID files already"));
    CHECK_FALSE(has(f.text, "An HVSC folder"));
    CHECK_FALSE(has(f.text, "song lengths and tune info, for every tune"));
    CHECK(has(f.text, "Check for new HVSC releases"));
    CHECK(has(f.text, "without a SID collection too"));
    CHECK_FALSE(f.got.skipFirstStart);

    // The download is chosen from the start, into the app's folder: Continue works at once;
    // with no folder known it doesn't.
    f.press(firstStartName, "Continue");
    CHECK_FALSE(f.got.useFolder);
    REQUIRE(f.got.download);
    CHECK(*f.got.download == "/home/me/flipSID/C64Music");
    f.view.askFirstStart = false;
    f.frames(3);
    f.clear();
    f.view.askFirstStart = true;
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);
    f.window.choose(HvscChoice::Existing); // no folder typed there: no Continue
    f.frames(2);
    f.press(firstStartName, "Continue");
    CHECK_FALSE(f.got.useFolder);
    CHECK_FALSE(f.got.download);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);

    f.press(firstStartName, "Skip");
    CHECK(f.got.skipFirstStart);
    CHECK_FALSE(f.got.setCheckReleases); // not answered: the setting stays
    CHECK_FALSE(f.got.useFolder);
    CHECK_FALSE(f.got.download);
    // The app takes the question back.
    f.view.askFirstStart = false;
    f.frames(3);
    CHECK(Fixture::shown(firstStartName) == nullptr);

    // Asked again (the empty Browser's button), and left with Escape.
    f.clear();
    f.view.askFirstStart = true;
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);
    test::HeadlessImGui::pressKey(ImGuiKey_Escape);
    f.frames(3);
    CHECK(f.got.skipFirstStart);
    CHECK_FALSE(f.stopped);

    // Answered some other way while it is up: it goes.
    f.clear();
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);
    f.view.askFirstStart = false;
    f.frames(3);
    CHECK(Fixture::shown(firstStartName) == nullptr);
    CHECK_FALSE(f.got.skipFirstStart);
}

TEST_CASE("ui hvsc: the question asked again starts its tick as the setting is")
{
    Fixture f;
    f.view.defaultDownloadFolder = "/home/me/flipSID/C64Music";
    // Answered before, with the weekly check turned off since: Continue leaves it off.
    f.view.asked = true;
    f.view.checkReleases = false;
    f.view.askFirstStart = true;
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);
    f.press(firstStartName, "Download HVSC (recommended)");
    f.press(firstStartName, "Continue");
    REQUIRE(f.got.download);
    REQUIRE(f.got.setCheckReleases);
    CHECK_FALSE(*f.got.setCheckReleases);

    // And on for a user who has it on.
    f.view.askFirstStart = false;
    f.frames(3);
    f.clear();
    f.view.checkReleases = true;
    f.view.askFirstStart = true;
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);
    f.press(firstStartName, "Continue");
    REQUIRE(f.got.setCheckReleases);
    CHECK(*f.got.setCheckReleases);
}

TEST_CASE("ui hvsc: the first start: a folder I have, with its warning")
{
    Fixture f;
    f.view.defaultDownloadFolder = "/home/me/flipSID/C64Music";
    f.view.askFirstStart = true;
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);

    // Under "I have SID files already", the HVSC folder is the first way, and opens.
    f.press(firstStartName, "I have SID files already");
    f.frames(2);
    CHECK(has(f.text, "An HVSC folder"));
    CHECK(has(f.text, "Other SID files: fetch only HVSC's song lengths and tune info"));
    f.typeInto(firstStartName, "##existing", " /music/sids ");
    const auto asked = std::ranges::find(f.got.checkFolders,
                                         HvscFolderPath{HvscFolder::Existing, "/music/sids"});
    CHECK(asked != f.got.checkFolders.end());

    // A folder of SIDs: a warning, and it can be used.
    f.view.folderCheck = {plainSidFolderWarning, false, true};
    f.clear();
    f.frames(2);
    CHECK(has(f.text, "song lengths, STIL texts and HVSC paths will be missing"));
    CHECK(has(f.text, "It can be used anyway"));
    f.press(firstStartName, "Continue");
    REQUIRE(f.got.useFolder);
    CHECK(*f.got.useFolder == "/music/sids");
    CHECK_FALSE(f.got.download);
    REQUIRE(f.got.setCheckReleases);
    CHECK(*f.got.setCheckReleases); // ticked unless unticked
    CHECK_FALSE(f.got.skipFirstStart);

    // A folder that isn't there can't.
    f.clear();
    f.view.folderCheck = {"Not found", true, false};
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);
    CHECK(has(f.text, "Not found"));
    f.press(firstStartName, "Continue");
    CHECK_FALSE(f.got.useFolder);

    // Browse, and the picker's answer.
    f.press(firstStartName, "###browseExisting");
    REQUIRE(f.got.browse);
    CHECK(*f.got.browse == HvscFolder::Existing);
    f.clear();
    f.view.pickedFolder = HvscFolderPath{HvscFolder::Existing, "/music/C64Music"};
    f.view.folderCheck = {"HVSC #85", false, false};
    f.frames(2);
    REQUIRE(f.got.checkFolders.size() == 1);
    CHECK(f.got.checkFolders.front() == HvscFolderPath{HvscFolder::Existing, "/music/C64Music"});
    CHECK(has(f.text, "HVSC #85"));
    // Without the tick.
    f.press(firstStartName, "Check for new HVSC releases");
    f.press(firstStartName, "Continue");
    REQUIRE(f.got.useFolder);
    CHECK(*f.got.useFolder == "/music/C64Music");
    REQUIRE(f.got.setCheckReleases);
    CHECK_FALSE(*f.got.setCheckReleases);
}

TEST_CASE("ui hvsc: the first start: download HVSC")
{
    Fixture f;
    f.view.defaultDownloadFolder = "/home/me/flipSID/C64Music";
    f.view.archiveBytes = 84'827'547;
    f.view.neededBytes = 542'519'714;
    f.view.askFirstStart = true;
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);
    CHECK(has(f.text, "84.8 MB to download, 543 MB of free space needed."));
    // The default folder is looked at as the question comes up.
    const auto asked =
        std::ranges::find(f.got.checkFolders,
                          HvscFolderPath{HvscFolder::Download, "/home/me/flipSID/C64Music"});
    CHECK(asked != f.got.checkFolders.end());
    f.view.downloadFolderCheck = {"12.3 GB free", false, false};

    f.press(firstStartName, "Download HVSC (recommended)");
    f.press(firstStartName, "Continue");
    REQUIRE(f.got.download);
    CHECK(*f.got.download == "/home/me/flipSID/C64Music");
    CHECK_FALSE(f.got.useFolder);
    CHECK_FALSE(f.got.update); // the app starts it, once the question is answered
    REQUIRE(f.got.setCheckReleases);
    CHECK(*f.got.setCheckReleases);

    // Another folder, which has no room.
    f.clear();
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);
    f.typeInto(firstStartName, "##download", "/small/disk");
    f.view.downloadFolderCheck = {"Not enough free space here", true, false};
    f.clear();
    f.frames(2);
    f.press(firstStartName, "Continue");
    CHECK_FALSE(f.got.download);
    f.view.downloadFolderCheck = {};
    f.frames(2);
    f.press(firstStartName, "Continue");
    REQUIRE(f.got.download);
    CHECK(*f.got.download == "/small/disk");
}

TEST_CASE("ui hvsc: the first start: only HVSC's song lengths and tune info, for SID files I have")
{
    Fixture f;
    f.view.defaultDownloadFolder = "/home/me/flipSID/C64Music";
    f.view.documentsFolder = "/home/me/flipSID/hvsc-documents";
    f.view.askFirstStart = true;
    f.frames(3);
    REQUIRE(Fixture::shown(firstStartName) != nullptr);
    f.press(firstStartName, "I have SID files already");
    f.frames(2);
    f.press(firstStartName, "Other SID files: fetch only HVSC's song lengths and tune info");
    f.frames(2);
    CHECK(has(f.text, "About 9 MB, into flipSID's settings folder"));
    CHECK(has(f.text, "Your SID files (optional):"));

    // No folder is needed: Continue asks for the documents alone.
    f.clear();
    f.press(firstStartName, "Continue");
    REQUIRE(f.got.documents);
    CHECK(f.got.documents->sidFolder.empty());
    CHECK_FALSE(f.got.download);
    CHECK_FALSE(f.got.useFolder);
    REQUIRE(f.got.setCheckReleases);

    // With a folder of SIDs, which the app looks at; one that isn't there holds Continue.
    f.view.askFirstStart = false;
    f.frames(3);
    f.clear();
    f.view.askFirstStart = true;
    f.frames(3);
    f.typeInto(firstStartName, "##sid", "/music/sids");
    CHECK(std::ranges::find(f.got.checkFolders, HvscFolderPath{HvscFolder::Sid, "/music/sids"}) !=
          f.got.checkFolders.end());
    f.view.sidFolderCheck = {"Not found", true, false};
    f.clear();
    f.frames(2);
    CHECK(has(f.text, "Not found"));
    f.press(firstStartName, "Continue");
    CHECK_FALSE(f.got.documents);
    f.view.sidFolderCheck = {};
    f.frames(2);
    f.press(firstStartName, "###browseSid");
    REQUIRE(f.got.browse);
    CHECK(*f.got.browse == HvscFolder::Sid);
    f.press(firstStartName, "Continue");
    REQUIRE(f.got.documents);
    CHECK(f.got.documents->sidFolder == "/music/sids");

    // The window offers the same, with its own button; and says what is there after.
    f.view.askFirstStart = false;
    f.frames(3);
    f.clear();
    f.window.open();
    f.window.choose(HvscChoice::Documents);
    f.frames(3);
    CHECK(has(f.text, "Download the song lengths and tune info (about 9 MB)"));
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.documents);
    f.view.documentsRelease = 85;
    f.view.latest = 86;
    f.clear();
    f.frames(2);
    CHECK(has(f.text, "HVSC #85's song lengths and tune info, no collection"));
    CHECK(has(f.text, "HVSC #86 is available"));
    CHECK(has(f.text, "Update the song lengths and tune info to #86"));
    CHECK(hvscStatusItem(f.view).text == "HVSC #86 is available");
}

TEST_CASE("ui hvsc: a release too old to use, and one older than the tested one")
{
    HvscView view;
    view.collection = "/music/C64Music";
    view.isHvsc = true;
    view.minRelease = 68;
    view.testedRelease = 85;
    view.installed = 60;
    PathStatus age = hvscAgeText(view);
    CHECK(age.problem);
    CHECK(age.text == hvscTooOldText(60, 68));
    CHECK(has(age.text, "HVSC #60 is too old for flipSID, which needs #68 or later"));
    view.installed = 80;
    age = hvscAgeText(view);
    CHECK_FALSE(age.problem);
    CHECK(age.warning);
    CHECK(has(age.text, "older than #85, which flipSID is tested with"));
    view.installed = 85;
    CHECK(hvscAgeText(view).text.empty());
    view.installed = 86;
    CHECK(hvscAgeText(view).text.empty());
    // Nothing is said before the folder was looked at, or without a release.
    view.installed = 60;
    view.factsPending = true;
    CHECK(hvscAgeText(view).text.empty());
    view.factsPending = false;
    view.installed.reset();
    CHECK(hvscAgeText(view).text.empty());

    // In the window: the problem in red, with the update under it.
    Fixture f;
    f.view = installed85();
    f.view.installed = 60;
    f.view.minRelease = 68;
    f.view.testedRelease = 85;
    f.window.open();
    f.frames(3);
    CHECK(has(f.text, "HVSC #60 installed"));
    CHECK(has(f.text, "too old for flipSID"));
    CHECK(has(f.text, "Install the latest release"));
}

TEST_CASE("ui hvsc: the first start's question waits for another question's answer")
{
    Fixture f;
    f.main.askThemeBanner("Midnight");
    f.view.askFirstStart = true;
    f.frames(4);
    REQUIRE(Fixture::shown("Theme banner") != nullptr);
    CHECK(Fixture::shown(firstStartName) == nullptr);
    f.press("Theme banner", "Keep flipSID's");
    f.frames(3);
    CHECK(Fixture::shown("Theme banner") == nullptr);
    CHECK(Fixture::shown(firstStartName) != nullptr);
}

TEST_CASE("ui hvsc: the status bar's item, and its click")
{
    Fixture f;
    // Without news there is none.
    f.view = installed85();
    f.view.latest = 85;
    f.frames(3);
    CHECK_FALSE(has(f.text, "is available"));

    f.view.latest = 86;
    f.frames(3);
    // After the outputs, on the bar's line (the underruns that follow it are there only
    // while a tune plays).
    const std::size_t item = f.text.find("HVSC #86 is available");
    const std::size_t output = f.text.find("No audio output");
    REQUIRE(item != std::string::npos);
    REQUIRE(output != std::string::npos);
    CHECK(output < item);
    CHECK(f.text.substr(output, item - output).find('\n') == std::string::npos); // one line

    // The one thing on the bar the mouse finds here; a click asks for the window.
    ImGuiWindow* bar = ImGui::FindWindowByName("##StatusBar");
    REQUIRE(bar != nullptr);
    ImGuiIO& io = ImGui::GetIO();
    const float y = bar->Pos.y + bar->Size.y * 0.5f;
    std::vector<ImGuiID> found;
    float at = 0.0f;
    for (float x = bar->Pos.x + 2.0f; x < bar->Pos.x + bar->Size.x; x += 4.0f) {
        io.AddMousePosEvent(x, y);
        f.frame();
        const ImGuiID id = ImGui::GetCurrentContext()->HoveredId;
        if (id != 0 && std::ranges::find(found, id) == found.end()) {
            found.push_back(id);
            at = x + 4.0f;
        }
    }
    REQUIRE(found.size() == 1);
    CHECK_FALSE(f.openHvsc);
    io.AddMousePosEvent(at, y);
    f.frames(2);
    io.AddMouseButtonEvent(0, true);
    f.frame();
    io.AddMouseButtonEvent(0, false);
    f.frames(2);
    CHECK(f.openHvsc);
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);

    // While an update runs the item is its progress, the window open or not.
    f.clear();
    f.view.state = HvscView::State::Downloading;
    f.view.jobRelease = 86;
    f.view.done = 42;
    f.view.total = 100;
    f.frames(2);
    CHECK(has(f.text, "HVSC #86: 42 %"));
    CHECK_FALSE(has(f.text, "is available"));

    // A click that sees the percentage change between its press and its release is a
    // click still: the item is the same one, whatever it says.
    f.clear();
    io.AddMousePosEvent(at, y);
    f.frames(2);
    io.AddMouseButtonEvent(0, true);
    f.frame();
    f.view.done = 43;
    f.frame();
    f.view.state = HvscView::State::Unpacking;
    io.AddMouseButtonEvent(0, false);
    f.frames(2);
    CHECK(has(f.text, "HVSC #86: unpacking"));
    CHECK(f.openHvsc);
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
}

TEST_CASE("ui hvsc: the collection's folder: open it, copy it, or change it")
{
    Fixture f;
    // Not the system's clipboard: a test mustn't touch what the user copied.
    static std::string clipboard;
    clipboard.clear();
    ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) {
        clipboard = text;
    };
    f.view = installed85();
    f.window.open();
    f.frames(3);
    ImGuiWindow* window = Fixture::shown(hvscWindowName);
    REQUIRE(window != nullptr);

    // The path is where the mouse turns into a hand.
    ImGuiIO& io = ImGui::GetIO();
    const float x = window->Pos.x + 40.0f;
    float at = -1.0f;
    for (float y = window->Pos.y + 2.0f; y < window->Pos.y + window->Size.y && at < 0.0f; y += 3.0f) {
        io.AddMousePosEvent(x, y);
        f.frame();
        if (ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand) {
            at = y;
        }
    }
    REQUIRE(at >= 0.0f);

    const auto openMenu = [&] {
        io.AddMousePosEvent(x, at);
        f.frame();
        io.AddMouseButtonEvent(0, true);
        f.frame();
        io.AddMouseButtonEvent(0, false);
        f.frames(2);
        const ImGuiContext& g = *ImGui::GetCurrentContext();
        REQUIRE_FALSE(g.OpenPopupStack.empty());
        return g.OpenPopupStack.back().Window;
    };
    ImGuiWindow* menu = openMenu();
    REQUIRE(menu != nullptr);
    f.press(menu->Name, "Copy Path");
    CHECK(clipboard == f.view.collection);
    CHECK_FALSE(f.got.openFolder);

    menu = openMenu();
    REQUIRE(menu != nullptr);
    f.press(menu->Name, openFolderLabel);
    REQUIRE(f.got.openFolder);
    CHECK(*f.got.openFolder == f.view.collection);
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    ImGui::GetPlatformIO().Platform_SetClipboardTextFn = nullptr;

    // Another folder: Settings' picker, but not while a job writes to this one.
    f.clear();
    f.press(hvscWindowName, "Change Folder\xE2\x80\xA6");
    CHECK(f.got.chooseCollection);
    f.clear();
    f.view.state = HvscView::State::Downloading;
    f.frames(2);
    f.press(hvscWindowName, "Change Folder\xE2\x80\xA6");
    CHECK_FALSE(f.got.chooseCollection);
}

TEST_CASE("ui hvsc: a collection whose folder is gone: change it, or download into it")
{
    Fixture f;
    f.view.collection = "/music/C64Music";
    f.view.collectionMissing = true;
    f.view.defaultDownloadFolder = "/home/me/flipSID/C64Music";
    f.window.open();
    f.frames(3);
    CHECK(has(f.text, "The collection's folder isn't there"));
    CHECK(has(f.text, "/music/C64Music"));
    CHECK(has(f.text, "Moved or deleted?"));

    f.press(hvscWindowName, "Change Folder\xE2\x80\xA6");
    CHECK(f.got.chooseCollection);
    // The download goes where it was, not to the default folder.
    f.clear();
    f.press(hvscWindowName, "###update");
    REQUIRE(f.got.update);
    CHECK(f.got.update->folder == "/music/C64Music");
}

TEST_CASE("ui hvsc: the empty Browser asks the first start's question again")
{
    Fixture f;
    f.frames(4);
    CHECK(has(f.text, "No tune collection yet"));
    CHECK(has(f.text, "Choose or download"));
    CHECK(has(f.text, "Open Settings"));
    CHECK_FALSE(f.openFirstStart);
    f.press(browserPanelName, "Choose or download\xE2\x80\xA6");
    CHECK(f.openFirstStart);
    CHECK_FALSE(f.openHvsc);
}

} // namespace
} // namespace flipsid::ui
