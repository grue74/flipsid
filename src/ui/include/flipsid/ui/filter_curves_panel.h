// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The filter curve graphs (DESIGN §5, "Filter curves"; #248): the Filter curves panel, with
// real chips' measured cutoff curves next to what a profile plays and the filter's
// frequency response, and the Engine panel's small cutoff graph. The engine curves are
// Lankila's so far; reSIDfp's and reSID's have no closed form and come later.

#pragma once

#include <flipsid/engines/engine_settings.h>
#include <flipsid/profiles/profile.h>

namespace flipsid::ui {

// The panel's name, which also keys its docking state in the ini file.
inline constexpr const char* filterCurvesPanelName = "Filter curves";

class FilterCurvesPanel {
public:
    // The panel, for `profile`: the Engine panel's edited profile as it plays (null for
    // none). It shows that profile's chip model's curves until another model is picked,
    // and again whenever the profile's model changes.
    void draw(bool* open, const Profile* profile);

private:
    ChipModel model_ = ChipModel::Mos6581;
    ChipModel followedModel_ = ChipModel::Auto; // the profile's, when last drawn
    bool showMeasured_ = true;
    bool showReferences_ = true;
    bool showFitted_ = true;
    bool showPresets_ = false;
    bool showStyles_ = true;
    // The response graph's filter state; the cutoff graph's FC line drags fc_ too.
    double fc_ = 1024.0;
    int resonance_ = 0;
    bool lowPass_ = true;
    bool bandPass_ = false;
    bool highPass_ = false;
};

// The Engine panel's graph of a Lankila profile's cutoff against FC, the available width
// and `height` high: what it plays, the curve its preset was fitted with and the chip it
// was fitted to, where those exist. No input: the panel scrolls over it.
void drawLankilaCutoffGraph(const Profile& profile, float height);

// A small "?" button; clicked, a popup explains the three curves and the attenuation's
// part in them (#408). Beside the graph in the Engine panel and in the panel's toolbar.
void drawFilterCurvesHelp();

} // namespace flipsid::ui
