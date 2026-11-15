// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/theme_editor.h>

#include "widgets.h"

#include <flipsid/common/file_io.h>

#include <imgui.h>
#include <implot.h>
#include <implot_internal.h> // GetStyleColorVec4(): an auto colour as ImPlot resolves it

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <system_error>

namespace flipsid::ui {
namespace {

constexpr ImGuiColorEditFlags swatchFlags = ImGuiColorEditFlags_AlphaPreviewHalf |
                                            ImGuiColorEditFlags_AlphaBar |
                                            ImGuiColorEditFlags_NoInputs |
                                            ImGuiColorEditFlags_NoLabel;

std::string lower(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool hasExtension(const std::filesystem::path& path, std::initializer_list<std::string_view> extensions)
{
    const std::string ext = lower(fileio::utf8FromPath(path.extension()));
    return std::any_of(extensions.begin(), extensions.end(),
                       [&](std::string_view e) { return ext == e; });
}

const char* fontLabel(const FontSpec& font)
{
    static std::string label;
    label = font.file.empty() ? std::string(builtinFontName(font.builtin)) : font.file;
    return label.c_str();
}

// A colour picker for one value, with its hex beside it. Returns whether it changed.
bool colorRow(const char* id, ImVec4& value)
{
    ImGui::PushID(id);
    const bool changed = ImGui::ColorEdit4("##color", &value.x, swatchFlags);
    ImGui::SameLine();
    widgets::textDim(formatHexColor(value).c_str());
    ImGui::PopID();
    return changed;
}

} // namespace

void ThemeEditor::open(const Theme& saved, const ThemeEntry& entry)
{
    setSaved(saved, entry);
    open_ = true;
    ImGui::SetWindowFocus(themeEditorName);
}

void ThemeEditor::setSaved(const Theme& saved, const ThemeEntry& entry)
{
    saved_ = saved;
    edited_ = saved;
    entry_ = entry;
    dirty_ = false;
    changed_ = false;
    fontsChanged_ = false;
    scanFolder();
}

void ThemeEditor::scanFolder()
{
    fontFiles_.clear();
    imageFiles_.clear();
    if (edited_.folder.empty()) {
        return;
    }
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(edited_.folder, ec), end; !ec && it != end;
         it.increment(ec)) {
        if (!it->is_regular_file(ec)) {
            continue;
        }
        // With '/' everywhere, as theme.json has its paths.
        std::string relative = fileio::utf8FromPath(it->path().lexically_relative(edited_.folder));
        std::replace(relative.begin(), relative.end(), '\\', '/');
        if (hasExtension(it->path(), {".ttf", ".otf"})) {
            fontFiles_.push_back(relative);
        } else if (hasExtension(it->path(), {".png", ".bmp"})) {
            imageFiles_.push_back(relative);
        }
    }
    std::sort(fontFiles_.begin(), fontFiles_.end());
    std::sort(imageFiles_.begin(), imageFiles_.end());
}

void ThemeEditor::markEdited(bool fonts)
{
    dirty_ = true;
    changed_ = true;
    fontsChanged_ = fontsChanged_ || fonts;
}

void ThemeEditor::setName(std::string name)
{
    if (name != edited_.name) {
        edited_.name = std::move(name);
        markEdited();
    }
}

void ThemeEditor::setAuthor(std::string author)
{
    if (author != edited_.author) {
        edited_.author = std::move(author);
        markEdited();
    }
}

void ThemeEditor::setBase(BaseColor color, ImVec4 value)
{
    edited_.base[static_cast<int>(color)] = value;
    markEdited();
}

void ThemeEditor::setToken(int token, std::optional<ImVec4> value)
{
    if (token < 0 || token >= colorCount) {
        return;
    }
    edited_.overrides[token] = value;
    markEdited();
}

void ThemeEditor::setFont(FontRole role, FontSpec font)
{
    FontSpec& spec = edited_.fonts[static_cast<int>(role)];
    if (spec == font) {
        return;
    }
    // A new size needs no new font: ImGui 1.92 renders any size of a loaded one. The pixel
    // flag does: it's baked into the loaded font.
    const bool source = spec.file != font.file || spec.builtin != font.builtin || spec.pixel != font.pixel;
    spec = std::move(font);
    markEdited(source);
}

void ThemeEditor::setBanner(std::string file)
{
    if (file != edited_.banner) {
        edited_.banner = std::move(file);
        markEdited();
    }
}

void ThemeEditor::setBannerEdgeToEdge(bool on)
{
    if (on != edited_.bannerEdgeToEdge) {
        edited_.bannerEdgeToEdge = on;
        markEdited();
    }
}

void ThemeEditor::setMetric(int metric, ImVec2 value)
{
    if (metric < 0 || metric >= metricCount) {
        return;
    }
    edited_.metrics[metric] = value;
    markEdited();
}

ThemeEditorCommands ThemeEditor::draw()
{
    ThemeEditorCommands commands;
    if (!open_) {
        return commands;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30.0f, ImGui::GetFontSize() * 36.0f),
                             ImGuiCond_FirstUseEver);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    // Over the right edge at first, where it covers the least of the panels it edits.
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - ImGui::GetFontSize(),
                                   viewport->WorkPos.y + ImGui::GetFontSize() * 4.0f),
                            ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
    bool keepOpen = true;
    if (ImGui::Begin(themeEditorName, &keepOpen, ImGuiWindowFlags_NoDocking)) {
        drawHeader(commands);
        const auto tabFlags = [this](Section section) {
            return showSection_ == section ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        };
        if (ImGui::BeginTabBar("##sections")) {
            if (ImGui::BeginTabItem("Easy", nullptr, tabFlags(Section::Easy))) {
                drawEasy();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Advanced", nullptr, tabFlags(Section::Advanced))) {
                drawAdvanced();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Fonts", nullptr, tabFlags(Section::Fonts))) {
                drawFonts();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Banner", nullptr, tabFlags(Section::Banner))) {
                drawBanner();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Metrics", nullptr, tabFlags(Section::Metrics))) {
                drawMetrics();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
            showSection_.reset();
        }
        drawPopups(commands);
    }
    ImGui::End();
    if (!keepOpen) {
        if (dirty_) {
            askClose_ = true; // asked in the next frame, inside the window again
        } else {
            open_ = false;
        }
    }
    if (changed_) {
        commands.preview = edited_;
        commands.fontsChanged = fontsChanged_;
        changed_ = false;
        fontsChanged_ = false;
    }
    return commands;
}

void ThemeEditor::drawHeader(ThemeEditorCommands& commands)
{
    char name[128];
    std::snprintf(name, sizeof(name), "%s", edited_.name.c_str());
    ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 5.0f);
    if (ImGui::InputText("Name", name, sizeof(name))) {
        setName(name);
    }
    char author[128];
    std::snprintf(author, sizeof(author), "%s", edited_.author.c_str());
    ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 5.0f);
    if (ImGui::InputText("Author", author, sizeof(author))) {
        setAuthor(author);
    }

    const bool inPlace = editableInPlace();
    ImGui::BeginDisabled(!dirty_);
    if (ImGui::Button(inPlace ? "Save" : "Save as New\xE2\x80\xA6")) {
        if (inPlace) {
            commands.save = true;
        } else {
            askName_ = true;
            askNameFresh_ = false;
            std::snprintf(nameText_.data(), nameText_.size(), "%s", edited_.name.c_str());
        }
    }
    ImGui::EndDisabled();
    if (!inPlace) {
        widgets::setItemTooltip("This theme is one of flipSID's: your changes go into a copy in "
                              "your themes folder");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!dirty_);
    if (ImGui::Button("Revert")) {
        commands.revert = true;
    }
    ImGui::EndDisabled();
    widgets::setItemTooltip("Back to the theme as it was saved");
    if (dirty_) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(themeColor(Color::Warning), "Modified");
    }
    if (ImGui::Button("Duplicate\xE2\x80\xA6")) {
        askName_ = true;
        askNameFresh_ = false;
        std::snprintf(nameText_.data(), nameText_.size(), "%s copy", edited_.name.c_str());
    }
    ImGui::SameLine();
    if (ImGui::Button("New\xE2\x80\xA6")) {
        askName_ = true;
        askNameFresh_ = true;
        std::snprintf(nameText_.data(), nameText_.size(), "New theme");
    }
    widgets::setItemTooltip("A new theme from flipSID's built-in one");
    ImGui::SameLine();
    if (ImGui::Button("Open Folder")) {
        commands.openFolder = true;
    }
    widgets::setItemTooltip(edited_.folder.empty() ? "Your themes folder (the built-in theme has no folder)"
                                                 : "The theme's folder, with its theme.json and files");
    ImGui::Spacing();
}

void ThemeEditor::drawEasy()
{
    ImGui::PushTextWrapPos(0.0f);
    widgets::textDim("Every other colour is made from these. Advanced sets any one of them "
                     "itself.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (!ImGui::BeginTable("##base", 2, ImGuiTableFlags_SizingStretchProp)) {
        return;
    }
    for (int i = 0; i < baseColorCount; ++i) {
        const auto which = static_cast<BaseColor>(i);
        std::string label(baseColorName(which));
        label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label.c_str());
        ImGui::TableNextColumn();
        ImVec4 value = edited_.base[i];
        ImGui::PushID(i);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::ColorEdit4("##base", &value.x,
                              ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_NoAlpha)) {
            setBase(which, value);
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void ThemeEditor::drawAdvanced()
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##filter", "Filter by name or area", filter_.data(), filter_.size());
    const std::string filter = lower(filter_.data());
    const ThemeColors derived = deriveColors(edited_.base);
    const auto tokens = colorTokens();

    ImGui::BeginChild("##tokens", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    // By area, in the order the areas first come.
    std::vector<std::string_view> areas;
    for (const ColorTokenInfo& token : tokens) {
        if (std::find(areas.begin(), areas.end(), token.area) == areas.end()) {
            areas.push_back(token.area);
        }
    }
    for (const std::string_view area : areas) {
        std::vector<int> shown;
        for (int i = 0; i < colorCount; ++i) {
            if (tokens[i].area == area &&
                (filter.empty() || lower(tokens[i].name).find(filter) != std::string::npos ||
                 lower(area).find(filter) != std::string::npos)) {
                shown.push_back(i);
            }
        }
        if (shown.empty()) {
            continue;
        }
        const std::string header(area);
        if (!ImGui::CollapsingHeader(header.c_str(),
                                     filter.empty() ? ImGuiTreeNodeFlags_None : ImGuiTreeNodeFlags_DefaultOpen)) {
            continue;
        }
        if (!ImGui::BeginTable(header.c_str(), 3, ImGuiTableFlags_SizingStretchProp)) {
            continue;
        }
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("color", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("state", ImGuiTableColumnFlags_WidthFixed);
        for (const int i : shown) {
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(tokens[i].name.data());
            ImGui::TableNextColumn();
            const std::optional<ImVec4>& set = edited_.overrides[i];
            ImVec4 value = set ? *set : derived[i];
            if (isAuto(value)) {
                // ImPlot's own, from ImGui's colours: what it draws with now.
                value = ImPlot::GetStyleColorVec4(i - plotColorToken(0));
                if (ImGui::ColorEdit4("##color", &value.x, swatchFlags)) {
                    setToken(i, value);
                }
                ImGui::SameLine();
                widgets::textDim("auto");
            } else if (colorRow("##row", value)) {
                setToken(i, value);
            }
            ImGui::TableNextColumn();
            if (set) {
                if (ImGui::SmallButton("Use default")) {
                    setToken(i, std::nullopt);
                }
                widgets::setItemTooltip("Back to the colour the base colours make");
            } else {
                widgets::textDim("derived");
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
}

void ThemeEditor::drawFonts()
{
    if (!ImGui::BeginTable("##fonts", 4, ImGuiTableFlags_SizingStretchProp)) {
        return;
    }
    ImGui::TableSetupColumn("role", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("font", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("size", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.5f);
    ImGui::TableSetupColumn("pixel", ImGuiTableColumnFlags_WidthFixed);
    for (int i = 0; i < fontRoleCount; ++i) {
        const auto role = static_cast<FontRole>(i);
        const FontSpec font = edited_.fonts[i];
        std::string label(fontRoleName(role));
        label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
        ImGui::PushID(i);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label.c_str());
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##font", fontLabel(font))) {
            for (int b = 0; b < static_cast<int>(BuiltinFont::Count); ++b) {
                const auto builtin = static_cast<BuiltinFont>(b);
                const std::string name(builtinFontName(builtin));
                if (ImGui::Selectable(name.c_str(), font.file.empty() && font.builtin == builtin)) {
                    setFont(role, FontSpec{{}, builtin, font.size});
                }
            }
            if (!fontFiles_.empty()) {
                ImGui::Separator();
            }
            for (const std::string& file : fontFiles_) {
                if (ImGui::Selectable(file.c_str(), font.file == file)) {
                    // The built-in font stays behind it, for the glyphs it lacks.
                    setFont(role, FontSpec{file, font.builtin, font.size, font.pixel});
                }
            }
            ImGui::EndCombo();
        }
        if (!font.file.empty()) {
            widgets::setItemTooltip("From the theme's folder; %s stands in for what it lacks",
                                  builtinFontName(font.builtin).data());
        }
        ImGui::TableNextColumn();
        float size = font.size;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::DragFloat("##size", &size, 0.1f, 6.0f, 96.0f, "%.1f px", ImGuiSliderFlags_AlwaysClamp)) {
            setFont(role, FontSpec{font.file, font.builtin, size, font.pixel});
        }
        ImGui::TableNextColumn();
        // The built-in fonts are outlines: only a file can be a pixel font.
        ImGui::BeginDisabled(font.file.empty());
        bool pixel = font.pixel && !font.file.empty();
        if (ImGui::Checkbox("Pixel", &pixel)) {
            setFont(role, FontSpec{font.file, font.builtin, font.size, pixel});
        }
        ImGui::EndDisabled();
        widgets::setItemTooltip("A pixel font (Silkscreen, Sixtyfour): drawn without anti-aliasing "
                              "or hinting, so its pixels stay square. Best at its own pixel size "
                              "or a multiple of it.");
        ImGui::PopID();
    }
    ImGui::EndTable();
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0.0f);
    widgets::textDim(fontFiles_.empty()
                         ? "Fonts of the theme's own (TTF or OTF) go in its folder: Open Folder, "
                           "copy them there, and open this editor again."
                         : "The fonts in the theme's folder are listed after the built-in ones.");
    ImGui::PopTextWrapPos();
}

void ThemeEditor::drawBanner()
{
    ImGui::PushTextWrapPos(0.0f);
    widgets::textDim("A PNG or BMP image in the theme's folder, shown in the top bar instead "
                     "of flipSID's banner when the user agrees. A banner set in Settings always "
                     "wins.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##banner", edited_.banner.empty() ? "None" : edited_.banner.c_str())) {
        if (ImGui::Selectable("None", edited_.banner.empty())) {
            setBanner({});
        }
        for (const std::string& file : imageFiles_) {
            if (ImGui::Selectable(file.c_str(), edited_.banner == file)) {
                setBanner(file);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(edited_.banner.empty());
    bool edgeToEdge = edited_.bannerEdgeToEdge;
    if (ImGui::Checkbox("Edge to edge", &edgeToEdge)) {
        setBannerEdgeToEdge(edgeToEdge);
    }
    widgets::setItemTooltip("The banner fills the top bar's whole height and reaches its right "
                          "edge, without its margins");
    ImGui::EndDisabled();
}

void ThemeEditor::drawMetrics()
{
    if (!ImGui::BeginTable("##metrics", 2, ImGuiTableFlags_SizingStretchProp)) {
        return;
    }
    const auto infos = metricInfos();
    for (int i = 0; i < metricCount; ++i) {
        ImGui::PushID(i);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(infos[i].name.data());
        ImGui::TableNextColumn();
        ImVec2 value = edited_.metrics[i];
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool changed =
            infos[i].pair ? ImGui::DragFloat2("##value", &value.x, 0.1f, 0.0f, 64.0f, "%.1f",
                                              ImGuiSliderFlags_AlwaysClamp)
                          : ImGui::DragFloat("##value", &value.x, 0.1f, 0.0f, 64.0f, "%.1f",
                                             ImGuiSliderFlags_AlwaysClamp);
        if (changed) {
            setMetric(i, value);
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void ThemeEditor::drawPopups(ThemeEditorCommands& commands)
{
    if (askName_) {
        ImGui::OpenPopup("Theme name");
        askName_ = false;
    }
    if (ImGui::BeginPopupModal("Theme name", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(askNameFresh_ ? "A new theme, in your themes folder:"
                                             : "A copy of this theme, in your themes folder:");
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18.0f);
        const bool entered = ImGui::InputText("##name", nameText_.data(), nameText_.size(),
                                              ImGuiInputTextFlags_EnterReturnsTrue);
        const bool valid = nameText_[0] != '\0';
        ImGui::BeginDisabled(!valid);
        if ((ImGui::Button("Save") || entered) && valid) {
            commands.saveAs = ThemeEditorCommands::SaveAs{nameText_.data(), askNameFresh_};
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (askClose_) {
        ImGui::OpenPopup("Unsaved theme");
        askClose_ = false;
    }
    if (ImGui::BeginPopupModal("Unsaved theme", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s has changes that aren't saved.", edited_.name.c_str());
        ImGui::Spacing();
        if (ImGui::Button(editableInPlace() ? "Save" : "Save as New\xE2\x80\xA6")) {
            if (editableInPlace()) {
                commands.save = true;
                open_ = false;
            } else {
                askName_ = true;
                askNameFresh_ = false;
                std::snprintf(nameText_.data(), nameText_.size(), "%s", edited_.name.c_str());
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard")) {
            commands.revert = true;
            open_ = false;
            ImGui::CloseCurrentPopup();
        }
        widgets::setItemTooltip("Back to the theme as it was saved");
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

} // namespace flipsid::ui
