// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/player/song_end.h>

#include <algorithm>

namespace flipsid {

std::vector<bool> skippedSubtunes(std::uint32_t subtunes, std::uint32_t skipShorterThanMs,
                                  const std::function<std::optional<std::uint32_t>(std::uint32_t)>& lengthMs)
{
    std::vector<bool> skipped(subtunes, false);
    if (skipShorterThanMs == 0 || !lengthMs) {
        return skipped;
    }
    bool all = subtunes != 0;
    for (std::uint32_t s = 1; s <= subtunes; ++s) {
        const auto ms = lengthMs(s);
        skipped[s - 1] = ms && *ms < skipShorterThanMs;
        all = all && skipped[s - 1];
    }
    if (all) {
        skipped.assign(subtunes, false);
    }
    return skipped;
}

SongEndOptions fadesIfHeard(SongEndOptions options, bool heard)
{
    if (!heard) {
        options.fadeOutMs = 0;
        options.changeFadeMs = 0;
    }
    return options;
}

std::vector<bool> skippedSubtunesOf(std::uint32_t subtunes, std::uint32_t skipShorterThanMs,
                                    const std::vector<SubtuneLength>* lengths)
{
    return skippedSubtunes(subtunes, skipShorterThanMs, [lengths](std::uint32_t s) {
        const bool known = lengths && s <= lengths->size() &&
                           (*lengths)[s - 1].source == LengthSource::Songlengths;
        return known ? std::optional<std::uint32_t>((*lengths)[s - 1].ms) : std::nullopt;
    });
}

std::uint32_t stepSubtune(std::uint32_t subtune, int step, const std::vector<bool>& skipped)
{
    if (step == 0) {
        return 0;
    }
    const std::int64_t by = step > 0 ? 1 : -1;
    for (std::int64_t s = std::int64_t{subtune} + by; s >= 1 && s <= static_cast<std::int64_t>(skipped.size());
         s += by) {
        if (!skipped[static_cast<std::size_t>(s - 1)]) {
            return static_cast<std::uint32_t>(s);
        }
    }
    return 0;
}

StepLimit stepLimit(std::uint32_t subtune, int step, const std::vector<bool>& skipped)
{
    if (stepSubtune(subtune, step, skipped) != 0) {
        return StepLimit::None;
    }
    return stepSubtune(subtune, step, std::vector<bool>(skipped.size(), false)) != 0 ? StepLimit::JustSongs
                                                                                    : StepLimit::Subtunes;
}

std::uint32_t nextSubtune(std::uint32_t subtune, const std::vector<bool>& skipped)
{
    return stepSubtune(subtune, 1, skipped);
}

std::uint32_t firstSong(std::uint32_t start, const std::vector<bool>& skipped)
{
    if (start == 0 || start > skipped.size() || !skipped[start - 1]) {
        return start;
    }
    if (const std::uint32_t next = nextSubtune(start, skipped); next != 0) {
        return next;
    }
    const std::uint32_t first = nextSubtune(0, skipped);
    return first != 0 ? first : start;
}

float fadeOutGain(std::uint64_t remaining, std::uint64_t fadeFrames) noexcept
{
    if (fadeFrames == 0 || remaining >= fadeFrames) {
        return 1.0f;
    }
    const float t = static_cast<float>(remaining) / static_cast<float>(fadeFrames);
    return t * t;
}

void SilenceDetector::reset(std::uint32_t sampleRate) noexcept
{
    run_ = 0;
    soundFrames_ = 0;
    armed_ = false;
    const std::uint64_t rate = std::max<std::uint32_t>(sampleRate, 1);
    soundWindow_ = std::max<std::uint64_t>(1, rate / 50);
    armAfter_ = std::max<std::uint64_t>(1, rate / 4);
}

void SilenceDetector::feed(const float* frames, std::size_t count, std::uint32_t channels) noexcept
{
    const std::uint32_t used = std::min(channels, maxChannels);
    for (std::size_t i = 0; i < count; ++i) {
        const float* frame = frames + i * channels;
        bool moved = run_ == 0;
        for (std::uint32_t c = 0; c < used && !moved; ++c) {
            const float low = std::min(low_[c], frame[c]);
            const float high = std::max(high_[c], frame[c]);
            // !(<=) also counts a NaN as movement rather than as silence.
            moved = !(high - low <= threshold);
            low_[c] = low;
            high_[c] = high;
        }
        if (moved) {
            // A new flat stretch may start here.
            for (std::uint32_t c = 0; c < used; ++c) {
                low_[c] = frame[c];
                high_[c] = frame[c];
            }
            run_ = 1;
        } else {
            ++run_;
        }
        if (!armed_ && run_ <= soundWindow_ && ++soundFrames_ >= armAfter_) {
            armed_ = true;
        }
    }
}

} // namespace flipsid
