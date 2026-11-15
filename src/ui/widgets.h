// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Small widgets the panels share. Internal to the ui module.

#pragma once

#include <flipsid/ui/theme.h> // Color

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace flipsid::ui::widgets {

// A row of adjacent buttons with one selected, filling the available width. Returns
// true when the user picks another one; `selected` then holds its index. height 0 = a
// normal frame height. tooltips: one per segment (null for none), or empty; technical: a
// second, dim part for each, as tooltipText() draws it (null or empty for none).
bool segmented(const char* id, int& selected, std::span<const char* const> labels,
               float height = 0.0f, std::span<const char* const> tooltips = {},
               std::span<const char* const> technical = {});

// Every tooltip wraps at this many font sizes (#451: a long one was a single line across
// most of a 1080p window). The ImGui calls below are the only way the UI opens a tooltip:
// ImGui::SetTooltip() and its kin aren't called outside widgets.cpp.
inline constexpr float tooltipWrapEm = 35.0f;
// ImGui::SetTooltip() / SetItemTooltip(), wrapped.
void setTooltip(const char* fmt, ...) IM_FMTARGS(1);
void setItemTooltip(const char* fmt, ...) IM_FMTARGS(1);
// ImGui::BeginTooltip() / BeginItemTooltip() with the wrap pushed; endTooltip() pops it.
// Everything drawn between them wraps, so a caller that lays out columns or graphs
// should pop and push around them (ImGui::PopTextWrapPos / PushTextWrapPos).
bool beginTooltip();
bool beginItemTooltip();
void endTooltip();

// A tooltip's text, in a tooltip already begun: `text`, then `technical` (if not empty) in
// the theme's secondary colour after a gap, both wrapped at tooltipWrapEm. The
// Engine panel's tooltips say what a control does to the sound first, and leave the names
// other players and the libraries use (VICE's settings, sidplay2.ini's keys, setters) to
// the dim part, for those who know them.
void tooltipText(std::string_view text, std::string_view technical = {});
// The last item's tooltip in that layout, when it's hovered (as SetItemTooltip()).
void itemTooltip(std::string_view text, std::string_view technical = {});

enum class Icon {
    Play, Pause, Stop, Previous, Next, Forever, Shuffle, Repeat, RepeatOne, StopAfter,
    AllSubtunes, JustSongs, StartSubtune, Speaker, SpeakerMuted, LeftSide, RightSide, Gear,
    Grip, Close
};

// A button with a drawn icon (the UI fonts have no media symbols) and a tooltip. `on`
// shows it pressed, for a toggle.
bool iconButton(const char* id, Icon icon, ImVec2 size, const char* tooltip, bool on = false);

// The theme's colours for a group of buttons (the transport, the play modes, Mute, the
// side toggles, the gear), pushed as ImGui's button and text colours for the scope, so
// ImGui's disabled dimming still applies. The four tokens: at rest, hovered, active (or
// pressed), and the icon or text. Themes recolour the groups through these (DESIGN §5.8).
class ScopedButtonColors {
public:
    ScopedButtonColors(Color bg, Color bgHovered, Color bgActive, Color fg);
    ~ScopedButtonColors();
    ScopedButtonColors(const ScopedButtonColors&) = delete;
    ScopedButtonColors& operator=(const ScopedButtonColors&) = delete;
};
// Likewise for the volume sliders (the top bar's, Output's, a mixer's fader): the frame at
// rest, hovered and active, and the grab at rest and active, from the volume.* tokens.
class ScopedVolumeColors {
public:
    ScopedVolumeColors();
    ~ScopedVolumeColors();
    ScopedVolumeColors(const ScopedVolumeColors&) = delete;
    ScopedVolumeColors& operator=(const ScopedVolumeColors&) = delete;
};
// The icon alone, centred in [min, max].
void drawIcon(Icon icon, ImVec2 min, ImVec2 max, ImU32 color);

// A seek bar over [0, lengthMs], `width` wide (0 = the space left) and `height` high (0 = a
// frame height), showing positionMs, or shownTargetMs (a seek on its way) when there is one.
// Dragged, it follows the mouse and shows the time there; returns where to seek when the
// mouse is let go (a click too). Hovered, a tooltip says the time under the mouse.
std::optional<std::uint64_t> seekBar(const char* id, std::uint64_t positionMs,
                                     std::uint64_t lengthMs,
                                     std::optional<std::uint64_t> shownTargetMs, bool enabled,
                                     float height = 0.0f, float width = 0.0f);

// The volume as a bar, 0–100 % (#452): filled like the seek bar, no knob, no text. Shows
// `percent`, or empty while `muted`. A click sets it there, a drag follows the mouse, the
// wheel steps 5 %; returns the new percent when it changes (which unmutes: the caller's
// job). Hovered, a tooltip says the percent and the decibels.
std::optional<int> volumeBar(const char* id, int percent, bool muted, float width = 0.0f,
                             float height = 0.0f);

// An X at the right end of the text field just drawn, while it has text; a click empties
// `text` and returns true. Call it right after the field, which needs
// ImGui::SetNextItemAllowOverlap() before it so the X gets the mouse. The field stays the
// last item (IsItemActive() and the like still ask about it), and the layout carries on
// after it, SameLine() too.
bool clearButton(const char* id, char* text);

// A list's status line under it ("62,277 tunes", "305 entries"): the height to leave under
// the list for it (a line of text, or a progress bar's frame), and the move to its place,
// to call right after the list. The line sits a little closer to the list than items
// usually do, and reaches into the window's bottom padding, so the list gets that room.
float statusLineHeight(bool frame = false);
void statusLineStart();
// After the line: what reaches into the padding doesn't count as content, or the window
// would get a scrollbar for it.
void statusLineEnd();

// Text in the theme's secondary colour.
void textDim(std::string_view text);
// A chip column's cell (chipColumnText()): an unknown chip as "?", dim when that's all it
// says, with the whole text in a tooltip.
void chipCell(std::string_view chip);

// The colour of a line's dim part: the secondary colour, fainter on a line that's in the
// secondary colour itself.
ImVec4 dimPartColor();

// One line of a list row drawn at `at` (screen): `text`, then `after` in the secondary
// colour (a cover's "by Rossini"), cut with an ellipsis at maxX. Draws only, adding no
// item. Returns whether anything was cut, for a tooltip with the whole line; `end` gets
// the x where the drawn text ends.
bool cutLine(ImVec2 at, float maxX, std::string_view text, std::string_view after = {}, float* end = nullptr);
// The same as an item at the cursor, as wide as the room left on the line.
bool cutText(std::string_view text, std::string_view after = {});

// A label with a dim part in the middle, for menus and selectables, which colour a label
// all one way: `text`, then spaces as wide as " " + dim, then `rest`. drawDimPart() draws
// `dim` into those spaces once the item is in, its label starting at `labelPos`.
std::string labelWithRoom(std::string_view text, std::string_view dim, std::string_view rest = {});
void drawDimPart(ImVec2 labelPos, std::string_view text, std::string_view dim, bool enabled = true);
// MenuItem() and BeginMenu() with such a label ("#3 Overture", "by Rossini", "  (start)").
bool menuItemWithDim(std::string_view text, std::string_view dim, std::string_view rest = {},
                     const char* shortcut = nullptr, bool selected = false, bool enabled = true);
bool beginMenuWithDim(std::string_view text, std::string_view dim, std::string_view rest, std::string_view id);

// A cover (#376): a filled star, a line high from `at` (its top left). Returns its width,
// coverIconWidth().
float drawCoverIcon(ImVec2 at, ImU32 color);
float coverIconWidth();

// Text in `color`, wrapped `width` wide from where the cursor is: for a window that sizes
// itself to its content, where nothing may wrap at the window's own width.
void wrappedText(std::string_view text, float width, const ImVec4& color);

// A text field on a std::string, which grows as needed (as imgui_stdlib's does).
bool inputString(const char* id, const char* hint, std::string& text);

// Text that copies itself to the clipboard when clicked.
void copyableText(const char* id, std::string_view text);

// A paragraph wrapped `width` wide in `color` whose `copy` parts are links in the running
// text: a click copies that part to the clipboard, and its tooltip says "Copied" for a
// while after. Wrapped by hand, word by word, since ImGui wraps only whole text items; a
// copyable part never breaks. `copied` and `copiedAt` as commandField()'s, which they
// may share.
struct TextPart {
    std::string_view text;
    bool copy = false;
};
void textWithCopies(std::span<const TextPart> parts, float width, const ImVec4& color, std::string& copied,
                    double& copiedAt);

// The Help windows (About, HardSID USB Help, Playback Priority Help) are modal: the rest
// of flipSID dims behind them and takes no input until they close (user request,
// 2026-11-09). beginModal() opens the popup while `open` is set and says whether to draw its
// contents; a click on its title bar's close button clears `open`. Each that returns true
// needs its endModal(), which closes the popup once `open` was cleared (Close, Escape).
bool beginModal(const char* name, bool& open, ImGuiWindowFlags flags);
void endModal(bool open);
// Escape, for a modal: only while nothing in it is being edited and no popup of its own is
// open over it.
bool modalEscape();

// A terminal command for the Help windows: in a read-only field that can be selected from,
// with Copy beside it, which says "Copied" for a while after. One command per call, as a
// terminal takes them. The caller keeps which one was copied and when (ImGui's time),
// across frames.
void commandField(int id, const std::string& line, std::string& copied, double& copiedAt);

// A path on disk, wrapped as wrappedText(), that offers a menu when clicked (either
// button): for a folder openFolderLabel (format.h), for a file revealLabel (its folder,
// with it selected), then Copy Path. Copying is done here; true when the path is to go to
// the file manager, which is the app's to do.
enum class PathKind : std::uint8_t { File, Folder };
bool pathText(const char* id, std::string_view path, PathKind kind, float width, const ImVec4& color);

// The first column of a two-column "label: value" table, and moves to the second. With
// widgets (frames) in the value column, the label moves down to line up with their text.
void rowLabel(const char* label, bool widgetRow = false);

// "Cmd+O" on macOS, "Ctrl+O" elsewhere. ImGui swaps Cmd and Ctrl on macOS
// (io.ConfigMacOSXBehaviors), so ImGuiMod_Ctrl is Cmd there, but GetKeyChordName() still
// says "Ctrl". The returned text lives until the next call.
const char* shortcutLabel(char key);

// "Cmd" on macOS, "Ctrl" elsewhere: the modifier ImGui's Ctrl shortcuts and Ctrl+click use.
const char* commandKeyName();

// A list that moves its own cursor with the arrows, Page Up/Down, Home and End calls this
// where it reads them: it claims them with Cmd/Ctrl, the other Ctrl, Shift with those, and
// Alt too unless the list uses Alt itself, so that ImGui's keyboard navigation doesn't
// move its own cursor among the rows on a modifier the list doesn't use (user report
// 2026-11-12: "a strange different kind of cursor" on Ctrl+arrows); Left and Right with
// the modifiers the player's own shortcuts don't take. Any other combination that gets
// through only moves navigation's cursor unseen: it's hidden while a list has the keys.
void claimListKeys(bool altToo);

// The theme's colour for errors.
ImVec4 errorColor();

// Liked Songs' heart (the UI fonts have none): filled for a liked song, an outline
// otherwise, `size` wide, centred on `center`.
void drawHeart(ImDrawList* draw, ImVec2 center, float size, ImU32 color, bool filled);
// The playing row's colour in the lists, every column: the theme's accent, lighter.
ImVec4 playingColor();
// Colours the current table row as the playing one: its text (dim parts too) in
// playingColor(), and the row's background in the theme's playing.row.bg when it has one.
// After TableNextRow(); popPlayingRow() after the row's items.
void pushPlayingRow();
void popPlayingRow();
// The playing row's mark, ▶, centred in the gap a list leaves before its name (a tree
// row's arrow space, Search's gutter), so the name doesn't move. `y` is the line's top.
// A marked row's mark takes its marker's colour (#368), the marker sharing the place.
void drawPlayMark(float left, float width, float y, std::optional<ImU32> color = std::nullopt);
// A colour marker's colour (#368, playlist.h's markerColors), from the theme; nullopt for a
// name this version doesn't have.
std::optional<ImU32> markerColor(std::string_view name);
// Its dot, centred in a slot `width` wide at (left, y), a text line high.
void drawMarkerDot(float left, float width, float y, ImU32 color);
// Marker ▸: the colours with their dots, and No Marker. Returns the one picked ("" for
// none); `current` is ticked, and No Marker is there when `anyMarked` (rows with
// different markers have no `current`, but they can still be cleared).
std::optional<std::string> markerMenu(std::string_view current, bool anyMarked);

// Where listening stopped in a playlist (#371): the play mark's outline, dim, or in the
// row's marker colour.
void drawStoppedMark(float left, float width, float y, std::optional<ImU32> color = std::nullopt);

// The heart's colour when filled.
ImU32 likedColor();
// A heart as a frameless toggle, a line of text high. Returns true when clicked.
bool heartToggle(const char* id, bool liked, const char* tooltip);

// The dock node a window is a tab of, by its name, shown or closed (a closed panel keeps
// its node; one not drawn yet in this run has it in the ini file); 0 when it floats or
// its node is gone.
ImGuiID dockNodeOf(const char* windowName);

} // namespace flipsid::ui::widgets
