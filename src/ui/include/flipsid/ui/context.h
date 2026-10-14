// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// flipSID's setup of an ImGui context, and the frames ImGui needs on its own in an
// event-driven loop.

#pragma once

#include <flipsid/ui/frame_scheduler.h>

namespace flipsid::ui {

// Configures the current ImGui context and makes an ImPlot context for it: docking, keyboard navigation, the ini file (the
// window layout; nullptr = none), the embedded fonts and the theme. iniPath must stay
// valid until the context is destroyed, which saves the layout a last time. Returns false
// if a font failed to load (ImGui falls back to its own).
bool setupContext(const char* iniPath, float contentScale);

// Destroys the current ImGui context and the ImPlot one setupContext() made with it.
void destroyContext();

// Asks the scheduler for the frames ImGui needs without new input, after a frame:
// - input events ImGui trickles over several frames (a press and release in one batch);
// - tooltips and other hover feedback, which appear after a delay with the mouse still;
// - a held mouse button (e.g. text selection scrolling at the edge of a field);
// - saving a changed layout to the ini file a few seconds later.
// Everything else changes only on input, so this keeps an idle UI at zero frames.
void scheduleImGuiFrames(FrameScheduler& scheduler, FrameScheduler::TimePoint now);

} // namespace flipsid::ui
