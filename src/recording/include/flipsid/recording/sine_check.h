// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The capture's dropout check (DESIGN §7.3, "The recording tool", check 1): a steady sine
// goes into the input, and every 10 ms block of the recording is compared with it. A lost
// or repeated stretch of samples moves the sine's phase, a stretch of silence drops its
// level; both show up in the block where they happen.
//
// The phase is measured against the nominal frequency, so a generator whose clock differs
// from the interface's makes the phase drift slowly; that drift is tracked and reported
// in ppm, and only a step out of it counts. Pick a frequency that doesn't divide the rate
// (997 Hz, not 1000 Hz): with a whole number of periods in a second, a dropout of exactly
// one second would leave the phase where it was. At 997 Hz and 48 kHz one lost sample
// moves the phase by 0.13 rad, against a threshold of 0.01 rad.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace flipsid::recording {

struct SineEvent {
    enum class Kind : std::uint8_t {
        PhaseJump, // samples lost or repeated
        LevelDrop, // a stretch of silence or a glitch, with the sine back after it
    };
    Kind kind = Kind::PhaseJump;
    std::uint32_t channel = 0;
    double seconds = 0.0; // from the start of the file
    double phaseJump = 0.0;    // radians, for PhaseJump
    double samplesMoved = 0.0; // the jump as samples of the nominal frequency, modulo a period
    double levelRatio = 0.0;   // block level / normal level, for LevelDrop
};

struct SineChannelReport {
    double peak = 0.0;        // the highest |sample| in the file
    double rmsDbfs = -200.0;  // over the blocks with the sine present
    double levelDbfs = -200.0; // the sine's amplitude, as dBFS of its peak
    double frequency = 0.0;    // measured, from the phase drift
    double ppm = 0.0;          // measured against nominal (generator clock vs capture clock)
    double presentSeconds = 0.0;
    std::uint64_t clippedSamples = 0;
};

struct SineReport {
    std::vector<SineChannelReport> channels;
    std::vector<SineEvent> events; // at most maxEvents; eventCount has the total
    std::uint64_t eventCount = 0;
    double seconds = 0.0;
    bool passed() const;
    // Several lines for a terminal.
    std::string describe() const;
};

class SineChecker {
public:
    static constexpr std::size_t maxEvents = 200;
    // Below this level (dBFS) a block counts as "no sine": the lead-in and the tail.
    static constexpr double presentDbfs = -50.0;

    SineChecker(std::uint32_t sampleRate, std::uint32_t channels, double frequency);

    // Interleaved floats, any number of frames per call.
    void feed(const float* interleaved, std::size_t frames);
    // Ends the last block and returns the report.
    SineReport finish();

private:
    struct Channel {
        double i = 0.0;
        double q = 0.0;
        double sumSquares = 0.0;
        double peak = 0.0;
        std::uint64_t clipped = 0;
        // Per block, while the sine is present.
        bool havePhase = false;
        double lastPhase = 0.0;
        double unwrapped = 0.0;   // since the sine appeared
        double drift = 0.0;       // the tracked phase change per block
        std::uint32_t settled = 0; // blocks since the sine appeared
        double normalLevel = 0.0;  // a slow average of the amplitude
        bool lowPending = false;   // a level drop, held until the sine is back
        SineEvent pendingDrop;
        // A dropout inside a block moves its phase partly, the next block's the rest: a
        // jump waits one block to take in the rest.
        bool jumpPending = false;
        SineEvent pendingJump;
        double presentBlocks = 0.0;
        double presentSquares = 0.0;
        double firstPresentBlock = -1.0;
        double unwrappedAtSettle = 0.0;
        double blockAtSettle = 0.0;
    };

    void endBlock();
    void addEvent(const SineEvent& event);
    SineEvent finishJump(SineEvent event) const;

    std::uint32_t rate_;
    std::uint32_t channelCount_;
    double frequency_;
    std::uint32_t blockFrames_;
    std::uint32_t inBlock_ = 0;
    std::uint64_t frame_ = 0;
    std::uint64_t block_ = 0;
    std::vector<Channel> channels_;
    SineReport report_;
};

} // namespace flipsid::recording
