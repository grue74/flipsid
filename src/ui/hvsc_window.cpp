// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "widgets.h"

#include <flipsid/ui/hvsc_window.h>
#include <flipsid/ui/search_format.h> // countText
#include <flipsid/ui/theme.h>

#include <imgui.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>

namespace flipsid::ui {
namespace {

// Both the window and the question size themselves to their content
// (ImGuiWindowFlags_AlwaysAutoResize), so the texts wrap at a fixed width, in font sizes,
// and the fields fill it.
constexpr float textWidthEm = 30.0f;
// A list of top entries longer than this is folded away until asked for.
constexpr std::size_t longList = 8;

// HVSC #85's sizes, said with "about" while the server hasn't given the archive's: 84.8 MB
// to download, and 6 times that plus 32 MB of free space (DESIGN §8.1, decision 6).
constexpr const char* usualArchive = "85 MB";
constexpr const char* usualNeeded = "540 MB";

float textWidth()
{
    return ImGui::GetFontSize() * textWidthEm;
}

ImVec4 dimColor()
{
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

ImVec4 textColor()
{
    return ImGui::GetStyleColorVec4(ImGuiCol_Text);
}

void statusText(const PathStatus& status, float width)
{
    if (status.text.empty()) {
        return;
    }
    widgets::wrappedText(status.text, width,
                         status.problem   ? widgets::errorColor()
                         : status.warning ? themeColor(Color::Warning)
                                          : dimColor());
}

std::string releaseName(int release)
{
    return release > 0 ? "HVSC #" + std::to_string(release) : std::string("HVSC");
}

bool running(HvscView::State state)
{
    return state != HvscView::State::Idle && state != HvscView::State::Checking;
}

// "Kept (3): custom/, Liked Songs1.m3u, VICE-roms.zip", wrapped; a long list is a closed
// tree node with the names inside.
void entryList(const char* label, const char* id, const std::vector<std::string>& entries, float width)
{
    if (entries.empty()) {
        return;
    }
    std::string names;
    for (const std::string& entry : entries) {
        names += (names.empty() ? "" : ", ") + entry;
    }
    const std::string heading = std::string(label) + " (" + countText(entries.size()) + ")";
    if (entries.size() <= longList) {
        widgets::wrappedText(heading + ": " + names, width, dimColor());
        return;
    }
    if (ImGui::TreeNodeEx((heading + "###" + id).c_str(),
                          ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_NoAutoOpenOnLog)) {
        ImGui::Indent();
        widgets::wrappedText(names, width - ImGui::GetStyle().IndentSpacing, dimColor());
        ImGui::Unindent();
    }
}

} // namespace

std::string byteText(std::uint64_t bytes)
{
    char text[48];
    const double value = static_cast<double>(bytes);
    if (bytes < 1000) {
        std::snprintf(text, sizeof(text), "%llu %s", static_cast<unsigned long long>(bytes),
                      bytes == 1 ? "byte" : "bytes");
    } else if (value < 999.5e3) {
        std::snprintf(text, sizeof(text), "%.0f KB", value / 1e3);
    } else if (value < 99.95e6) {
        std::snprintf(text, sizeof(text), "%.1f MB", value / 1e6);
    } else if (value < 999.5e6) {
        std::snprintf(text, sizeof(text), "%.0f MB", value / 1e6);
    } else {
        std::snprintf(text, sizeof(text), "%.1f GB", value / 1e9);
    }
    return text;
}

std::string hvscInstalledText(const HvscView& view)
{
    if (view.factsPending) {
        return "Looking at the folder\xE2\x80\xA6";
    }
    if (view.installed) {
        return releaseName(*view.installed) + " installed";
    }
    if (view.isHvsc) {
        return "HVSC, release unknown";
    }
    if (view.collectionMissing) {
        return "The collection's folder isn't there";
    }
    return view.collection.empty() ? "No HVSC installed" : "Not an HVSC collection";
}

HvscCheckText hvscCheckText(const HvscView& view)
{
    if (view.state == HvscView::State::Checking) {
        return {"Checking\xE2\x80\xA6", false};
    }
    if (!view.checkMessage.empty()) {
        return {view.checkMessage, true};
    }
    if (!view.latest) {
        return {};
    }
    if (!view.installed) {
        return {releaseName(*view.latest) + " is the latest release", false};
    }
    if (*view.latest > *view.installed) {
        return {releaseName(*view.latest) + " is available", false};
    }
    return {"Up to date (#" + std::to_string(*view.installed) + ")", false};
}

std::string hvscSpaceText(const HvscView& view)
{
    std::string text = "Download: " + (view.archiveBytes ? byteText(*view.archiveBytes)
                                                         : std::string("about ") + usualArchive) +
                       ". Free space needed: " +
                       (view.neededBytes ? byteText(*view.neededBytes)
                                         : std::string("about ") + usualNeeded);
    // The free space is the collection's volume's: a folder typed for a download has its
    // own line (HvscView::downloadFolderCheck).
    if (view.isHvsc && view.freeBytes) {
        text += " (" + byteText(*view.freeBytes) + " available)";
    }
    return text + ".";
}

std::string hvscUpdateLabel(const HvscView& view)
{
    if (!view.isHvsc) {
        return view.latest ? "Download " + releaseName(*view.latest) : "Download HVSC";
    }
    if (!view.latest) {
        return "Install the latest release";
    }
    const std::string number = "#" + std::to_string(*view.latest);
    if (view.installed && *view.latest > *view.installed) {
        return "Update to " + number;
    }
    if (view.installed && *view.latest == *view.installed) {
        return "Install " + number + " again";
    }
    return "Install " + number;
}

HvscProgress hvscProgress(const HvscView& view)
{
    HvscProgress progress;
    const std::string name = releaseName(view.jobRelease);
    const float part = view.total > 0 ? std::clamp(static_cast<float>(static_cast<double>(view.done) /
                                                                      static_cast<double>(view.total)),
                                                   0.0f, 1.0f)
                                      : 0.0f;
    switch (view.state) {
    case HvscView::State::Idle:
    case HvscView::State::Checking:
        break;
    case HvscView::State::Starting:
        progress.phase = "Looking for the latest release\xE2\x80\xA6";
        break;
    case HvscView::State::Downloading:
        progress.phase = "Downloading " + name;
        progress.fraction = part;
        if (view.total >= 1'000'000) {
            // One unit for both, as a download's progress reads: "31.2 of 84.8 MB".
            char text[64];
            std::snprintf(text, sizeof(text), "%.1f of %.1f MB", static_cast<double>(view.done) / 1e6,
                          static_cast<double>(view.total) / 1e6);
            progress.bar = text;
        } else if (view.total > 0) {
            progress.bar = byteText(view.done) + " of " + byteText(view.total);
        } else {
            progress.bar = byteText(view.done);
        }
        break;
    case HvscView::State::Unpacking:
        progress.phase = "Unpacking " + name;
        progress.fraction = part;
        progress.bar = countText(view.files) + (view.files == 1 ? " file unpacked" : " files unpacked");
        break;
    case HvscView::State::Installing:
        progress.phase = "Installing " + name;
        progress.fraction = 1.0f;
        progress.bar = "Installing\xE2\x80\xA6";
        break;
    case HvscView::State::Cancelling:
        progress.phase = "Cancelling\xE2\x80\xA6";
        progress.fraction = part;
        break;
    }
    return progress;
}

HvscStatusItem hvscStatusItem(const HvscView& view)
{
    const std::string name = releaseName(view.jobRelease);
    constexpr const char* runs = "HVSC is being downloaded and installed. Click for the HVSC "
                                 "window, which has Cancel.";
    switch (view.state) {
    case HvscView::State::Starting:
        return {"HVSC: starting", runs};
    case HvscView::State::Downloading:
        if (view.total > 0) {
            char percent[16];
            std::snprintf(percent, sizeof(percent), "%.0f %%",
                          static_cast<double>(hvscProgress(view).fraction) * 100.0);
            return {name + ": " + percent, runs};
        }
        return {name + ": downloading", runs};
    case HvscView::State::Unpacking:
        return {name + ": unpacking", runs};
    case HvscView::State::Installing:
        return {name + ": installing", "HVSC is being installed. Click for the HVSC window."};
    case HvscView::State::Cancelling:
        return {name + ": cancelling", "Click for the HVSC window."};
    case HvscView::State::Idle:
    case HvscView::State::Checking:
        break;
    }
    if (view.latest && view.installed && *view.latest > *view.installed) {
        return {releaseName(*view.latest) + " is available",
                "A new release of the High Voltage SID Collection. Click for the HVSC window, "
                "which downloads and installs it."};
    }
    return {};
}

void HvscWindow::open()
{
    open_ = true;
    focus_ = true;
}

bool HvscWindow::folderField(const char* id, const char* browseId, HvscFolder which, const char* hint,
                             HvscCommands& commands)
{
    std::string& text = draft(which);
    const ImGuiStyle& style = ImGui::GetStyle();
    const std::string browse = std::string("Browse\xE2\x80\xA6###") + browseId;
    const float browseWidth = ImGui::CalcTextSize(browse.c_str(), nullptr, true).x + style.FramePadding.x * 2.0f;
    // To the texts' right edge, wherever the field starts (the question indents it).
    const float right = style.WindowPadding.x + textWidth();
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 8.0f,
                                     right - ImGui::GetCursorPosX() - browseWidth - style.ItemSpacing.x));
    widgets::inputString(id, hint, text);
    bool changed = false;
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        text = pastedPath(text);
        changed = true;
    }
    if (!text.empty()) {
        ImGui::SetItemTooltip("%s", text.c_str());
    }
    ImGui::SameLine();
    if (ImGui::Button(browse.c_str(), ImVec2(browseWidth, 0.0f))) {
        commands.browse = which;
    }
    // The app looks at what's in the field when it changes, and when the field comes up
    // (the free space isn't what it was). Not at every key: a folder on a network drive
    // that has gone away takes its time to say so.
    bool& recheck = recheck_[static_cast<std::size_t>(which)];
    if (changed || recheck || ImGui::IsWindowAppearing()) {
        recheck = false;
        commands.checkFolders.push_back({which, text});
    }
    return changed;
}

HvscCommands HvscWindow::draw(const HvscView& view)
{
    HvscCommands commands;
    // The Download field: the collection's folder when one is set (a folder chosen as the
    // collection without HVSC in it is where HVSC goes), else the default; set again
    // whenever the collection changes, or it would still point at the old one.
    const std::string& downloadTo = view.collection.empty() ? view.defaultDownloadFolder : view.collection;
    if (!downloadTo.empty() && downloadFor_ != view.collection) {
        downloadFor_ = view.collection;
        draft(HvscFolder::Download) = downloadTo;
        recheck_[static_cast<std::size_t>(HvscFolder::Download)] = true;
    }
    if (view.pickedFolder) {
        draft(view.pickedFolder->which) = view.pickedFolder->path;
        recheck_[static_cast<std::size_t>(view.pickedFolder->which)] = true;
    }
    drawWindow(view, commands);
    drawFirstStart(view, commands);
    return commands;
}

void HvscWindow::drawWindow(const HvscView& view, HvscCommands& commands)
{
    if (!open_) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (focus_) {
        ImGui::SetNextWindowFocus();
        focus_ = false;
    }
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize;
    if (!ImGui::Begin(hvscWindowName, &open_, flags)) {
        ImGui::End();
        return;
    }
    // Escape closes it, as Settings' does. The job goes on: the window only shows it.
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
        ImGui::Shortcut(ImGuiKey_Escape)) {
        open_ = false;
    }
    const float width = textWidth();
    const bool idle = view.state == HvscView::State::Idle;

    // What is here.
    if (view.collectionMissing) {
        ImGui::TextColored(widgets::errorColor(), "%s", hvscInstalledText(view).c_str());
    } else {
        ImGui::TextUnformatted(hvscInstalledText(view).c_str());
    }
    if (view.collectionMissing) {
        // Nothing to open there; the path is still worth copying, or finding again.
        widgets::wrappedText(view.collection, width, dimColor());
        widgets::wrappedText("Moved or deleted? Change Folder\xE2\x80\xA6 to where it is now, or "
                             "download HVSC into it again below.",
                             width, ImGui::GetStyleColorVec4(ImGuiCol_Text));
    } else if (!view.collection.empty() &&
               widgets::pathText("collection", view.collection, widgets::PathKind::Folder, width, dimColor())) {
        commands.openFolder = view.collection;
    }
    if (!view.collection.empty()) {
        // Not while a job runs: it writes to the folder it started with.
        ImGui::BeginDisabled(!idle);
        if (ImGui::Button("Change Folder\xE2\x80\xA6")) {
            commands.chooseCollection = true;
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Picks another folder as the collection, as Settings' HVSC folder "
                              "does. Nothing is moved or deleted.");
    }

    // The check.
    ImGui::Spacing();
    ImGui::BeginDisabled(!idle);
    if (ImGui::Button("Check now")) {
        commands.check = true;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Asks the HVSC server which release is the latest. Nothing is "
                          "downloaded.");
    if (!view.lastCheckText.empty()) {
        ImGui::SameLine();
        widgets::textDim(view.lastCheckText);
    }
    if (const HvscCheckText check = hvscCheckText(view); !check.text.empty()) {
        widgets::wrappedText(check.text, width, check.problem ? widgets::errorColor() : textColor());
    }
    bool checkReleases = view.checkReleases;
    if (ImGui::Checkbox("Check for new HVSC releases about weekly", &checkReleases)) {
        commands.setCheckReleases = checkReleases;
    }
    ImGui::SetItemTooltip("%s", checkReleasesTooltip);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (running(view.state)) {
        const HvscProgress progress = hvscProgress(view);
        ImGui::TextUnformatted(progress.phase.c_str());
        ImGui::ProgressBar(progress.fraction, ImVec2(width, 0.0f), progress.bar.c_str());
        // Installing only renames, and has to finish: the collection is the old one or
        // the new one.
        const bool stoppable = view.state == HvscView::State::Starting ||
                               view.state == HvscView::State::Downloading ||
                               view.state == HvscView::State::Unpacking;
        ImGui::BeginDisabled(!stoppable);
        if (ImGui::Button("Cancel")) {
            commands.cancel = true;
        }
        ImGui::EndDisabled();
        if (view.state == HvscView::State::Installing) {
            ImGui::SetItemTooltip("The new release is being put in place, which can't be stopped half-way");
        } else {
            ImGui::SetItemTooltip("What is downloaded stays, and the next try goes on from there");
        }
        widgets::wrappedText("Playing goes on meanwhile, and this window can be closed: the "
                             "status bar shows how far it is.",
                             width, dimColor());
        ImGui::End();
        return;
    }

    // How the last one ended.
    if (view.resultOk) {
        widgets::wrappedText(view.resultText, width,
                             *view.resultOk || view.resultCancelled ? textColor() : widgets::errorColor());
        if (view.httpsNote) {
            widgets::wrappedText("The server sends this download to HTTPS now, which flipSID "
                                 "doesn't do. Get HVSC from hvsc.c64.org with a browser, unpack "
                                 "it and choose its C64Music folder in Settings; or give "
                                 "another plain HTTP source in settings.json (hvsc, source).",
                                 width, dimColor());
        }
        entryList("Added", "added", view.added, width);
        entryList("Replaced", "replaced", view.replaced, width);
        entryList("Kept", "kept", view.kept, width);
        if (!view.noteText.empty()) {
            widgets::wrappedText(view.noteText, width, dimColor());
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
    }

    if (view.factsPending) {
        // Neither button: whether this is an HVSC to update or a folder to leave alone
        // isn't known yet, and a download would go somewhere else and take its place.
        ImGui::End();
        return;
    }
    const int release = view.latest.value_or(0);
    const std::string label = hvscUpdateLabel(view) + "###update";
    if (view.isHvsc) {
        // What an update does to the collection, before the click (decision 6).
        widgets::wrappedText("An update downloads the whole release and puts it in place of "
                             "the old one: what the release has at its top (HVSC's folders "
                             "DEMOS, GAMES, MUSICIANS, DOCUMENTS and update, and its files "
                             "there) replaces what the collection has under the same name. "
                             "A file of yours inside one of those folders goes with the "
                             "folder. Every other folder and file at the collection's top is "
                             "kept as it is.",
                             width, dimColor());
        entryList("Yours, kept", "own", view.ownEntries, width);
        ImGui::Spacing();
        ImGui::TextUnformatted(hvscSpaceText(view).c_str());
        if (view.spaceShort) {
            widgets::wrappedText("There isn't enough free space on the collection's disk for "
                                 "the update.",
                                 width, widgets::errorColor());
        }
        if (!view.updateProblem.empty()) {
            widgets::wrappedText(view.updateProblem, width, widgets::errorColor());
        }
        ImGui::Spacing();
        // A new release is what the window is for; installing the same one again (a
        // repair) is there, but doesn't ask to be clicked.
        const bool primary = view.latest && view.installed && *view.latest > *view.installed;
        ImGui::BeginDisabled(!idle || view.spaceShort || !view.updateProblem.empty());
        if (primary) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
        }
        if (ImGui::Button(label.c_str())) {
            commands.update = HvscCommands::Update{release, {}};
        }
        if (primary) {
            ImGui::PopStyleColor();
        }
        ImGui::EndDisabled();
    } else {
        // No HVSC here: one is downloaded into a folder, as at the first start.
        widgets::wrappedText("The High Voltage SID Collection, over 60,000 tunes with their "
                             "song lengths and notes, is downloaded into this folder, which "
                             "becomes the collection:",
                             width, dimColor());
        folderField("##folder", "browse", HvscFolder::Download, "A folder for the collection", commands);
        statusText(view.downloadFolderCheck, width);
        ImGui::Spacing();
        ImGui::TextUnformatted(hvscSpaceText(view).c_str());
        ImGui::Spacing();
        const std::string& folder = draft(HvscFolder::Download);
        ImGui::BeginDisabled(!idle || folder.empty() || view.downloadFolderCheck.problem);
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
        if (ImGui::Button(label.c_str())) {
            commands.update = HvscCommands::Update{release, folder};
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
    }
    ImGui::End();
}

void HvscWindow::drawFirstStart(const HvscView& view, HvscCommands& commands)
{
    // After the other questions (an Ultimate's, a theme's banner), as they wait for theirs.
    if (view.askFirstStart && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        ImGui::OpenPopup(firstStartName);
        // On at the first start; asked again, as the user has it.
        firstStartCheck_ = view.asked ? view.checkReleases : true;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(firstStartName, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    if (!view.askFirstStart) {
        // Answered some other way (a folder set in Settings meanwhile).
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    // Escape in a field gives up the typing, not the question.
    const bool typing = ImGui::IsAnyItemActive();
    const float width = textWidth();
    widgets::wrappedText("flipSID plays the SID files of a collection: best the High Voltage "
                         "SID Collection (HVSC), over 60,000 tunes with their song lengths and "
                         "notes, or any folder of SIDs.",
                         width, textColor());
    ImGui::Spacing();

    const float indent = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
    if (ImGui::RadioButton("Use a folder I have", choice_ == HvscFolder::Existing)) {
        choice_ = HvscFolder::Existing;
    }
    ImGui::Indent(indent);
    ImGui::BeginDisabled(choice_ != HvscFolder::Existing);
    folderField("##existing", "browseExisting", HvscFolder::Existing,
                "HVSC's C64Music folder, or a folder of SIDs", commands);
    if (!draft(HvscFolder::Existing).empty()) {
        statusText(view.folderCheck, width - indent);
    }
    ImGui::EndDisabled();
    ImGui::Unindent(indent);

    ImGui::Spacing();
    if (ImGui::RadioButton("Download HVSC", choice_ == HvscFolder::Download)) {
        choice_ = HvscFolder::Download;
    }
    ImGui::Indent(indent);
    ImGui::BeginDisabled(choice_ != HvscFolder::Download);
    folderField("##download", "browseDownload", HvscFolder::Download, "A folder for the collection",
                commands);
    widgets::wrappedText((view.archiveBytes ? byteText(*view.archiveBytes)
                                            : std::string("About ") + usualArchive) +
                             " to download, " +
                             (view.neededBytes ? byteText(*view.neededBytes) : std::string(usualNeeded)) +
                             " of free space needed.",
                         width - indent, dimColor());
    statusText(view.downloadFolderCheck, width - indent);
    ImGui::EndDisabled();
    ImGui::Unindent(indent);

    ImGui::Spacing();
    ImGui::Checkbox("Check for new HVSC releases", &firstStartCheck_);
    ImGui::SetItemTooltip("%s", checkReleasesTooltip);
    ImGui::Spacing();
    widgets::wrappedText("flipSID works without a collection too: tunes can be opened and "
                         "dropped on the window. The empty Browser asks this again; File > "
                         "HVSC\xE2\x80\xA6 downloads and updates HVSC, and Settings has the "
                         "folder.",
                         width, dimColor());
    ImGui::Spacing();

    const std::string& folder = draft(choice_);
    const PathStatus& check = choice_ == HvscFolder::Existing ? view.folderCheck
                                                              : view.downloadFolderCheck;
    ImGui::BeginDisabled(folder.empty() || check.problem);
    if (ImGui::Button("Continue")) {
        if (choice_ == HvscFolder::Existing) {
            commands.useFolder = folder;
        } else {
            commands.download = folder;
        }
        commands.setCheckReleases = firstStartCheck_;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Skip") || (!typing && ImGui::IsKeyPressed(ImGuiKey_Escape))) {
        commands.skipFirstStart = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SetItemTooltip("Decide later");
    ImGui::EndPopup();
}

} // namespace flipsid::ui
