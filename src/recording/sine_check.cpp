// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/recording/sine_check.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace flipsid::recording {
namespace {

constexpr double twoPi = 2.0 * std::numbers::pi;
// Far above the phase noise of a sine at -40 dBFS over 10 ms (about 1e-4 rad), far below
// what one lost sample moves it at 997 Hz and 96 kHz (0.065 rad).
constexpr double jumpThreshold = 0.01;
// A block whose level is below this share of the normal level is a drop.
constexpr double dropRatio = 0.5;
// Blocks to learn the drift and the level after the sine appears.
constexpr std::uint32_t settleBlocks = 20;
constexpr double clipLevel = 0.999;

double wrap(double phase)
{
    phase = std::fmod(phase + std::numbers::pi, twoPi);
    if (phase < 0) {
        phase += twoPi;
    }
    return phase - std::numbers::pi;
}

double dbfs(double level) { return level > 0 ? 20.0 * std::log10(level) : -200.0; }

} // namespace

bool SineReport::passed() const
{
    if (eventCount != 0 || channels.empty()) {
        return false;
    }
    return std::all_of(channels.begin(), channels.end(), [](const SineChannelReport& c) {
        return c.presentSeconds > 0 && c.clippedSamples == 0;
    });
}

std::string SineReport::describe() const
{
    std::string out;
    char line[256];
    for (std::size_t c = 0; c < channels.size(); ++c) {
        const SineChannelReport& ch = channels[c];
        std::snprintf(line, sizeof(line),
                      "channel %zu: sine %.2f dBFS (RMS %.2f dBFS, peak %.2f dBFS), %.4f Hz "
                      "(%+.1f ppm), present %.1f of %.1f s, %llu clipped samples\n",
                      c + 1, ch.levelDbfs, ch.rmsDbfs, dbfs(ch.peak), ch.frequency, ch.ppm,
                      ch.presentSeconds, seconds,
                      static_cast<unsigned long long>(ch.clippedSamples));
        out += line;
    }
    if (eventCount == 0) {
        out += "no dropouts found\n";
    } else {
        std::snprintf(line, sizeof(line), "%llu dropout(s) found%s:\n",
                      static_cast<unsigned long long>(eventCount),
                      eventCount > events.size() ? " (the first ones listed)" : "");
        out += line;
        for (const SineEvent& e : events) {
            if (e.kind == SineEvent::Kind::PhaseJump) {
                std::snprintf(line, sizeof(line),
                              "  %10.3f s  channel %u  phase jump %+.3f rad (%+.1f samples, "
                              "modulo a period)\n",
                              e.seconds, e.channel + 1, e.phaseJump, e.samplesMoved);
            } else {
                std::snprintf(line, sizeof(line), "  %10.3f s  channel %u  level drop to %.0f %%\n",
                              e.seconds, e.channel + 1, e.levelRatio * 100.0);
            }
            out += line;
        }
    }
    return out;
}

SineChecker::SineChecker(std::uint32_t sampleRate, std::uint32_t channels, double frequency)
    : rate_(sampleRate)
    , channelCount_(channels)
    , frequency_(frequency)
    , blockFrames_(std::max<std::uint32_t>(1, sampleRate / 100))
    , channels_(channels)
{
}

void SineChecker::feed(const float* interleaved, std::size_t frames)
{
    const double cyclesPerFrame = frequency_ / rate_;
    for (std::size_t f = 0; f < frames; ++f) {
        const double t = cyclesPerFrame * static_cast<double>(frame_);
        const double phase = twoPi * (t - std::floor(t));
        const double c = std::cos(phase);
        const double s = std::sin(phase);
        for (std::uint32_t ch = 0; ch < channelCount_; ++ch) {
            const double x = interleaved[f * channelCount_ + ch];
            Channel& state = channels_[ch];
            state.i += x * c;
            state.q += x * s;
            state.sumSquares += x * x;
            const double magnitude = std::fabs(x);
            state.peak = std::max(state.peak, magnitude);
            if (magnitude >= clipLevel) {
                ++state.clipped;
            }
        }
        ++frame_;
        if (++inBlock_ == blockFrames_) {
            endBlock();
        }
    }
}

SineEvent SineChecker::finishJump(SineEvent event) const
{
    event.phaseJump = wrap(event.phaseJump);
    event.samplesMoved = event.phaseJump * rate_ / (twoPi * frequency_);
    return event;
}

void SineChecker::addEvent(const SineEvent& event)
{
    ++report_.eventCount;
    if (report_.events.size() < maxEvents) {
        report_.events.push_back(event);
    }
}

void SineChecker::endBlock()
{
    const double n = inBlock_;
    const double blockStart = static_cast<double>(frame_ - inBlock_) / rate_;
    for (std::uint32_t ch = 0; ch < channelCount_; ++ch) {
        Channel& s = channels_[ch];
        const double level = 2.0 * std::sqrt(s.i * s.i + s.q * s.q) / n;
        const double phase = std::atan2(-s.q, s.i);
        const bool present = dbfs(level) > presentDbfs;
        const bool low = present && s.settled >= settleBlocks && level < dropRatio * s.normalLevel;

        if (!present || low) {
            if (s.jumpPending) {
                addEvent(finishJump(s.pendingJump));
                s.jumpPending = false;
            }
            // A drop counts only once the sine is back: the end of the recording looks the same.
            if (s.havePhase && !s.lowPending && s.normalLevel > 0) {
                s.lowPending = true;
                s.pendingDrop = {SineEvent::Kind::LevelDrop, ch, blockStart, 0.0, 0.0,
                                 level / s.normalLevel};
            }
            s.havePhase = false;
        } else {
            if (s.lowPending) {
                addEvent(s.pendingDrop);
                s.lowPending = false;
            }
            if (s.firstPresentBlock < 0) {
                s.firstPresentBlock = static_cast<double>(block_);
            }
            s.presentBlocks += 1.0;
            s.presentSquares += s.sumSquares;
            if (!s.havePhase) {
                s.havePhase = true;
                s.settled = 0;
                s.drift = 0.0;
                s.unwrapped = 0.0;
                if (s.normalLevel <= 0) {
                    s.normalLevel = level;
                }
            } else {
                const double step = wrap(phase - s.lastPhase);
                if (s.settled < settleBlocks) {
                    s.drift += (step - s.drift) / (s.settled + 1);
                    s.normalLevel += (level - s.normalLevel) / (s.settled + 1);
                    s.unwrapped += step;
                    ++s.settled;
                    if (s.settled == settleBlocks) {
                        s.unwrappedAtSettle = s.unwrapped;
                        s.blockAtSettle = static_cast<double>(block_);
                    }
                } else {
                    const double deviation = wrap(step - s.drift);
                    if (std::fabs(deviation) > jumpThreshold) {
                        if (s.jumpPending) {
                            s.pendingJump.phaseJump += deviation;
                            addEvent(finishJump(s.pendingJump));
                            s.jumpPending = false;
                        } else {
                            s.pendingJump = {SineEvent::Kind::PhaseJump, ch, blockStart,
                                             deviation, 0.0, 0.0};
                            s.jumpPending = true;
                        }
                        // Measure the drift without the jump.
                        s.unwrapped += s.drift;
                    } else {
                        if (s.jumpPending) {
                            addEvent(finishJump(s.pendingJump));
                            s.jumpPending = false;
                        }
                        s.unwrapped += step;
                        const double blocks = static_cast<double>(block_) - s.blockAtSettle;
                        if (blocks > 0) {
                            s.drift = (s.unwrapped - s.unwrappedAtSettle) / blocks;
                        }
                    }
                    s.normalLevel += 0.01 * (level - s.normalLevel);
                }
            }
            s.lastPhase = phase;
        }
        s.i = 0.0;
        s.q = 0.0;
        s.sumSquares = 0.0;
    }
    inBlock_ = 0;
    ++block_;
}

SineReport SineChecker::finish()
{
    if (inBlock_ > 0) {
        // A short last block would read as a level drop; it's only the end of the file.
        for (Channel& s : channels_) {
            s.i = s.q = s.sumSquares = 0.0;
        }
        inBlock_ = 0;
    }
    for (Channel& s : channels_) {
        if (s.jumpPending) {
            addEvent(finishJump(s.pendingJump));
            s.jumpPending = false;
        }
    }
    report_.seconds = static_cast<double>(frame_) / rate_;
    report_.channels.clear();
    for (const Channel& s : channels_) {
        SineChannelReport ch;
        ch.peak = s.peak;
        ch.clippedSamples = s.clipped;
        ch.presentSeconds = s.presentBlocks * blockFrames_ / rate_;
        if (s.presentBlocks > 0) {
            ch.rmsDbfs = 10.0 * std::log10(std::max(1e-20, s.presentSquares /
                                                              (s.presentBlocks * blockFrames_)));
        }
        ch.levelDbfs = dbfs(s.normalLevel);
        ch.frequency = frequency_ + s.drift * rate_ / (twoPi * blockFrames_);
        ch.ppm = (ch.frequency / frequency_ - 1.0) * 1e6;
        report_.channels.push_back(ch);
    }
    return report_;
}

} // namespace flipsid::recording
