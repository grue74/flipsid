// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Turns EngineSettings into what libsidplayfp needs: a builder (the SID emulation) and a
// SidConfig. Used off the audio thread: both allocate.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <sidplayfp/SidConfig.h>
#include <sidplayfp/sidbuilder.h>

#include <cstdint>
#include <memory>
#include <string>

class sidplayfp;

namespace flipsid {

// A ReSIDfpBuilder, a ReSIDBuilder or a LankilaBuilder, with the settings that belong to
// the builder applied. On invalid settings returns null and puts the reason in error.
//
// The builder must outlive every sidplayfp engine configured with it, and a builder
// serves one engine: libsidplayfp creates the chips (up to three, for 3SID tunes) in the
// builder when a tune loads, and the builder deletes them.
std::unique_ptr<sidbuilder> makeBuilder(const EngineSettings& settings, std::string& error);

// The SidConfig for sidplayfp::config(). Auto chip and clock follow the tune's header
// (6581 and PAL when it doesn't say); an explicit choice is forced on every tune. Other
// fields keep libsidplayfp's defaults, including a random power-on delay.
SidConfig makeSidConfig(const EngineSettings& settings, sidbuilder* builder);

// The C64's CPU clock in Hz for a resolved clock (Pal or Ntsc), as libsidplayfp runs it.
double cpuClockHz(ClockMode clock);

// How many emulated CPU cycles one output sample stands for, exactly, with these settings
// at the given clock (Pal or Ntsc) and sample rate. It's not simply the clock over the
// rate: the engines step through cycles in fixed point, reSID in 1/65536ths and reSIDfp in
// 1/1024ths, rounded (reSIDfp's two-pass resampler, the Resample default, even twice), and
// Lankila's resid-fp in floats.
// At 48 kHz reSIDfp Resample makes about 48011 samples per emulated second, so two
// engines' sample counts drift apart by 0.022 % (13 ms a minute), and the player lines up
// sessions by emulated time with this. Mirrors libresidfp 1.2.2's, reSID's and resid-fp
// 0.1.1's arithmetic (tested against the engines in engines_render_test.cpp).
double cyclesPerSample(const EngineSettings& settings, ClockMode clock, std::uint32_t sampleRate);

// Call after every successful sidplayfp::load() or config(): both recreate the chips,
// which drops per-chip state. `builder` is the one the engine was configured with (a write
// tee, sid_write_sink.h, will do: the settings go to the builder it wraps). Sets up
// the mixer (initMixer(settings.stereo), the app's stereo setting), the filter switch, which the 3.x reSIDfp builder
// doesn't offer (libsidplayfp's register masking, for every engine), reSIDfp's
// combined waveforms, which depend on the chips' models (combinedWaveformsFor()), and
// reSIDfp's DC blocker, which needs the chips' clock. Does nothing while no tune is loaded.
void applyAfterLoad(sidplayfp& engine, sidbuilder& builder, const EngineSettings& settings);

} // namespace flipsid
