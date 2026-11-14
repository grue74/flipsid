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
// to download, and 6 times that plus 32 MiB of free space, 542.5 MB (DESIGN §8.1,
// decision 6), the number the folder's line computes too.
constexpr const char* usualArchive = "85 MB";
constexpr const char* usualNeeded = "543 MB";
// The documents' (hvsc::usualDocumentsBytes); the server isn't asked before the download.
constexpr const char* usualDocuments = "9 MB";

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
    if (view.documentsRelease) {
        const std::string documents = releaseName(*view.documentsRelease) + "'s song lengths and tune info";
        return view.collection.empty() ? documents + ", no collection" : "A folder of SIDs, with " + documents;
    }
    return view.collection.empty() ? "Not installed yet" : "Not an HVSC collection";
}

std::string hvscTooOldText(int release, int minRelease)
{
    return "HVSC #" + std::to_string(release) + " is too old for flipSID, which needs #" +
           std::to_string(minRelease) + " or later: its song lengths (Songlengths.md5) came with #" +
           std::to_string(minRelease) + ". Update it; the update keeps your own files.";
}

std::string hvscOldText(int release, int testedRelease)
{
    return "HVSC #" + std::to_string(release) + " is older than #" + std::to_string(testedRelease) +
           ", which flipSID is tested with. Update it for the latest tunes, song lengths and tune info.";
}

PathStatus hvscAgeText(const HvscView& view)
{
    if (view.factsPending || !view.installed || view.collectionMissing) {
        return {};
    }
    if (view.minRelease > 0 && *view.installed < view.minRelease) {
        return {hvscTooOldText(*view.installed, view.minRelease), true};
    }
    if (view.testedRelease > 0 && *view.installed < view.testedRelease) {
        return {hvscOldText(*view.installed, view.testedRelease), false, true};
    }
    return {};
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
    // The documents alone have a release to be newer than too.
    const std::optional<int> have = view.installed ? view.installed : view.documentsRelease;
    if (!have) {
        return {releaseName(*view.latest) + " is the latest release", false};
    }
    if (*view.latest > *have) {
        return {releaseName(*view.latest) + " is available", false};
    }
    return {"Up to date (#" + std::to_string(*have) + ")", false};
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
        // With its size: the one number a new user weighs the choice by.
        const std::string size = view.archiveBytes ? byteText(*view.archiveBytes) : std::string("about ") + usualArchive;
        return (view.latest ? "Download " + releaseName(*view.latest) : std::string("Download HVSC")) + " (" + size + ")";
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

std::string hvscDocumentsLabel(const HvscView& view)
{
    if (view.documentsRelease && view.latest && *view.latest > *view.documentsRelease) {
        return "Update the song lengths and tune info to #" + std::to_string(*view.latest);
    }
    if (view.documentsRelease) {
        return "Download the song lengths and tune info again";
    }
    return std::string("Download the song lengths and tune info (about ") + usualDocuments + ")";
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
        progress.phase = view.documentsJob ? "Downloading HVSC's song lengths and tune info" : "Downloading " + name;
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
    constexpr const char* documentsRun = "HVSC's song lengths and tune info are being downloaded. Click "
                                         "for the HVSC window, which has Cancel.";
    switch (view.state) {
    case HvscView::State::Starting:
        return {"HVSC: starting", runs};
    case HvscView::State::Downloading: {
        const std::string what = view.documentsJob ? "HVSC documents" : name;
        const char* tooltip = view.documentsJob ? documentsRun : runs;
        if (view.total > 0) {
            char percent[16];
            std::snprintf(percent, sizeof(percent), "%.0f %%",
                          static_cast<double>(hvscProgress(view).fraction) * 100.0);
            return {what + ": " + percent, tooltip};
        }
        return {what + ": downloading", tooltip};
    }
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
    const std::optional<int> have = view.installed ? view.installed : view.documentsRelease;
    if (view.latest && have && *view.latest > *have) {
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

void HvscWindow::choose(HvscChoice choice)
{
    choice_ = choice;
    if (choice != HvscChoice::Download) {
        haveChoice_ = choice;
    }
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
        widgets::setItemTooltip("%s", text.c_str());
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

    // What it is and why here, in one sentence, for whoever opens it the first time.
    widgets::wrappedText(hvscIntroText, width, dimColor());
    ImGui::Spacing();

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
    // Too old to use, or older than the release flipSID is tested with: the update below
    // is the way out of both.
    statusText(hvscAgeText(view), width);
    if (!view.collection.empty()) {
        // Not while a job runs: it writes to the folder it started with.
        ImGui::BeginDisabled(!idle);
        if (ImGui::Button("Change Folder\xE2\x80\xA6")) {
            commands.chooseCollection = true;
        }
        ImGui::EndDisabled();
        widgets::setItemTooltip("Picks another folder as the collection, as Settings' HVSC folder "
                              "does. Nothing is moved or deleted.");
    }

    // The check: first with an HVSC, where new releases are the point; last without one,
    // under the download (a new user's order).
    const auto drawCheck = [&] {
        ImGui::BeginDisabled(!idle);
        if (ImGui::Button("Check now")) {
            commands.check = true;
        }
        ImGui::EndDisabled();
        widgets::setItemTooltip("Asks the HVSC server which release is the latest. Nothing is "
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
        widgets::setItemTooltip("%s", checkReleasesTooltip);
    };
    const auto separator = [] {
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
    };
    const bool checkFirst = view.isHvsc || view.factsPending || running(view.state);
    if (checkFirst) {
        ImGui::Spacing();
        drawCheck();
        separator();
    } else {
        ImGui::Spacing();
    }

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
            widgets::setItemTooltip("The new release is being put in place, which can't be stopped half-way");
        } else {
            widgets::setItemTooltip("What is downloaded stays, and the next try goes on from there");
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
        separator();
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
        widgets::wrappedText("An update replaces HVSC's own folders (DEMOS, GAMES, MUSICIANS, "
                             "DOCUMENTS, update) with the new release's, files of yours inside "
                             "them included, and keeps everything else in the folder.",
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
        // No HVSC here: the three ways to one, as at the first start.
        const Chosen chosen = drawChoices(view, commands, width);
        ImGui::Spacing();
        ImGui::BeginDisabled(!idle || !chosen.ready);
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
        const std::string button = (choice_ == HvscChoice::Download    ? hvscUpdateLabel(view)
                                    : choice_ == HvscChoice::Existing ? std::string("Use this folder")
                                                                      : hvscDocumentsLabel(view)) +
                                   "###update";
        if (ImGui::Button(button.c_str())) {
            chooseCommand(commands, *chosen.folder, release);
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
    }
    if (!checkFirst) {
        separator();
        drawCheck();
    }
    ImGui::End();
}

HvscWindow::Chosen HvscWindow::drawChoices(const HvscView& view, HvscCommands& commands, float width)
{
    // Two levels, and only the chosen branch opens (user decision, 2026-11-14): the dialog
    // stays three or four lines long whatever is picked, instead of a list of every field.
    const float indent = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
    const bool have = choice_ != HvscChoice::Download;

    // The recommended way first (user decision, 2026-11-13).
    if (ImGui::RadioButton("Download HVSC (recommended)", !have)) {
        choice_ = HvscChoice::Download;
    }
    if (!have) {
        ImGui::Indent(indent);
        folderField("##download", "browseDownload", HvscFolder::Download, "A folder for the collection", commands);
        widgets::wrappedText((view.archiveBytes ? byteText(*view.archiveBytes) : std::string("About ") + usualArchive) +
                                 " to download, " +
                                 (view.neededBytes ? byteText(*view.neededBytes) : std::string(usualNeeded)) +
                                 " of free space needed.",
                             width - indent, dimColor());
        statusText(view.downloadFolderCheck, width - indent);
        ImGui::Unindent(indent);
    }
    ImGui::Spacing();

    if (ImGui::RadioButton("I have SID files already", have)) {
        choice_ = haveChoice_;
    }
    if (have) {
        haveChoice_ = choice_;
        ImGui::Indent(indent);
        const float inner = width - indent * 2.0f;
        if (ImGui::RadioButton("An HVSC folder", choice_ == HvscChoice::Existing)) {
            choice_ = haveChoice_ = HvscChoice::Existing;
        }
        if (choice_ == HvscChoice::Existing) {
            ImGui::Indent(indent);
            folderField("##existing", "browseExisting", HvscFolder::Existing, "HVSC's C64Music folder", commands);
            if (!draft(HvscFolder::Existing).empty()) {
                statusText(view.folderCheck, inner);
            }
            ImGui::Unindent(indent);
        }
        if (ImGui::RadioButton("Other SID files: fetch only HVSC's song lengths and tune info",
                               choice_ == HvscChoice::Documents)) {
            choice_ = haveChoice_ = HvscChoice::Documents;
        }
        if (choice_ == HvscChoice::Documents) {
            ImGui::Indent(indent);
            widgets::wrappedText(std::string("About ") + usualDocuments +
                                     ", into flipSID's settings folder: HVSC's song lengths and tune info, for "
                                     "every tune of yours that is in HVSC.",
                                 inner, dimColor());
            ImGui::TextUnformatted("Your SID files (optional):");
            folderField("##sid", "browseSid", HvscFolder::Sid, "A folder of SIDs, or none", commands);
            if (!draft(HvscFolder::Sid).empty()) {
                statusText(view.sidFolderCheck, inner);
            }
            ImGui::Unindent(indent);
        }
        ImGui::Unindent(indent);
    }
    ImGui::Spacing();

    Chosen chosen;
    switch (choice_) {
    case HvscChoice::Download:
        chosen.folder = &draft(HvscFolder::Download);
        chosen.check = &view.downloadFolderCheck;
        break;
    case HvscChoice::Existing:
        chosen.folder = &draft(HvscFolder::Existing);
        chosen.check = &view.folderCheck;
        break;
    case HvscChoice::Documents:
        chosen.folder = &draft(HvscFolder::Sid);
        chosen.check = &view.sidFolderCheck;
        break;
    }
    // The documents need no folder; the other two do.
    chosen.ready = !chosen.check->problem && (choice_ == HvscChoice::Documents || !chosen.folder->empty());
    return chosen;
}

void HvscWindow::chooseCommand(HvscCommands& commands, const std::string& folder, std::optional<int> release) const
{
    switch (choice_) {
    case HvscChoice::Download:
        if (release) {
            commands.update = HvscCommands::Update{*release, folder};
        } else {
            commands.download = folder;
        }
        break;
    case HvscChoice::Existing:
        commands.useFolder = folder;
        break;
    case HvscChoice::Documents:
        commands.documents = HvscCommands::Documents{folder};
        break;
    }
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
    widgets::wrappedText(hvscIntroText, width, textColor());
    ImGui::Spacing();
    const Chosen chosen = drawChoices(view, commands, width);
    ImGui::Spacing();
    ImGui::Checkbox("Check for new HVSC releases", &firstStartCheck_);
    widgets::setItemTooltip("%s", checkReleasesTooltip);
    ImGui::Spacing();
    widgets::wrappedText("You can use flipSID without a SID collection too: just open tunes, or "
                         "drag and drop them on this window.",
                         width, dimColor());
    ImGui::Spacing();

    ImGui::BeginDisabled(!chosen.ready);
    if (ImGui::Button("Continue")) {
        chooseCommand(commands, *chosen.folder, std::nullopt);
        commands.setCheckReleases = firstStartCheck_;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Skip") || (!typing && ImGui::IsKeyPressed(ImGuiKey_Escape))) {
        commands.skipFirstStart = true;
        ImGui::CloseCurrentPopup();
    }
    widgets::setItemTooltip("Decide later");
    ImGui::EndPopup();
}

} // namespace flipsid::ui
