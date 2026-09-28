// SPDX-License-Identifier: GPL-2.0-or-later
#include <flipsid/player/song_end.h>

#include <algorithm>

namespace flipsid {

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
