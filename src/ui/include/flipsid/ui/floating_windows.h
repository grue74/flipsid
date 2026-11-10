// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#pragma once

namespace flipsid::ui {

// Borders and a shadow for the floating windows, in the theme's colours
// (window.floating.*, DESIGN §5.8). Once a frame, after every window was drawn and before
// ImGui::Render().
void drawFloatingWindowFrames();

} // namespace flipsid::ui
