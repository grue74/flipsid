// SPDX-License-Identifier: GPL-2.0-or-later
//
// Small widgets the panels share. Internal to the ui module.

#pragma once

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace flipsid::ui::widgets {

// A row of adjacent buttons with one selected, filling the available width. Returns
// true when the user picks another one; `selected` then holds its index. height 0 = a
// normal frame height.
bool segmented(const char* id, int& selected, std::span<const char* const> labels,
               float height = 0.0f);

enum class Icon { Play, Pause, Stop, Previous, Next, Forever };

// A button with a drawn icon (the UI fonts have no media symbols) and a tooltip. `on`
// shows it pressed, for a toggle.
bool iconButton(const char* id, Icon icon, ImVec2 size, const char* tooltip, bool on = false);

// A seek bar over [0, lengthMs] as wide as the space left, showing positionMs, or
// shownTargetMs (a seek on its way) when there is one. Dragged, it follows the mouse and
// shows the time there; returns where to seek when the mouse is let go (a click too).
// Hovered, a tooltip says the time under the mouse.
std::optional<std::uint64_t> seekBar(const char* id, std::uint64_t positionMs,
                                     std::uint64_t lengthMs,
                                     std::optional<std::uint64_t> shownTargetMs, bool enabled);

// Text in the theme's secondary colour.
void textDim(std::string_view text);

// Text that copies itself to the clipboard when clicked.
void copyableText(const char* id, std::string_view text);

// The first column of a two-column "label: value" table, and moves to the second. With
// widgets (frames) in the value column, the label moves down to line up with their text.
void rowLabel(const char* label, bool widgetRow = false);

// "Cmd+O" on macOS, "Ctrl+O" elsewhere. ImGui swaps Cmd and Ctrl on macOS
// (io.ConfigMacOSXBehaviors), so ImGuiMod_Ctrl is Cmd there, but GetKeyChordName() still
// says "Ctrl". The returned text lives until the next call.
const char* shortcutLabel(char key);

// "Cmd" on macOS, "Ctrl" elsewhere: the modifier ImGui's Ctrl shortcuts and Ctrl+click use.
const char* commandKeyName();

// The theme's colour for errors.
ImVec4 errorColor();

} // namespace flipsid::ui::widgets
