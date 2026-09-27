// SPDX-License-Identifier: GPL-2.0-or-later
//
// A minimal dark theme until the real one (#139).

#pragma once

#include <imgui.h>

namespace flipsid::ui {

// Replaces ImGui's style with the theme at the given content scale: the display's
// "make things bigger" factor, e.g. 1.5 at 150 % on Windows. macOS and Wayland report 1.0
// on Retina/HiDPI screens; their extra pixel density is handled by the framebuffer scale.
// Call it again when the window moves to a display with another scale.
void applyTheme(float contentScale);

// The colour behind the dockspace, for glClear().
ImVec4 backgroundColor();

} // namespace flipsid::ui
