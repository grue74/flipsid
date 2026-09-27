// SPDX-License-Identifier: GPL-2.0-or-later
//
// Turns EngineSettings into what libsidplayfp needs: a builder (the SID emulation) and a
// SidConfig. Used off the audio thread: both allocate.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <sidplayfp/SidConfig.h>
#include <sidplayfp/sidbuilder.h>

#include <memory>
#include <string>

class sidplayfp;

namespace flipsid {

// A ReSIDfpBuilder or a ReSIDBuilder, with the settings that belong to the builder
// applied. On invalid settings returns null and puts the reason in error.
//
// The builder must outlive every sidplayfp engine configured with it, and a builder
// serves one engine: libsidplayfp creates the chips (up to three, for 3SID tunes) in the
// builder when a tune loads, and the builder deletes them.
std::unique_ptr<sidbuilder> makeBuilder(const EngineSettings& settings, std::string& error);

// The SidConfig for sidplayfp::config(). Auto chip and clock follow the tune's header
// (6581 and PAL when it doesn't say); an explicit choice is forced on every tune. Other
// fields keep libsidplayfp's defaults, including a random power-on delay.
SidConfig makeSidConfig(const EngineSettings& settings, sidbuilder* builder);

// Call after every successful sidplayfp::load() or config(): both recreate the chips,
// which drops per-chip state. Sets up the mixer (initMixer(settings.stereo)) and, for
// reSIDfp, the filter switch, which its 3.x builder doesn't offer. Does nothing while no
// tune is loaded.
void applyAfterLoad(sidplayfp& engine, const EngineSettings& settings);

} // namespace flipsid
