// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Triangular (TPDF) dither for rounding high-precision samples to 16 bits.

#pragma once

#include <algorithm>
#include <cstdint>

namespace flipsid {

// High-pass TPDF dither of +-1 LSB: each value is the difference of two consecutive
// uniform random numbers. That gives a triangular distribution, which makes the rounding
// error's mean and power independent of the signal (no distortion on quiet passages and
// fades), with the noise tilted towards high frequencies where it's least audible.
// JSIDPlay2 uses the same shape, but with 1-bit random numbers and added after rounding.
//
// Deterministic for a given seed and allocation-free: safe on the render thread. One
// instance per output channel, used by one thread.
class TpdfDither
{
public:
    // Samples going into quantise() carry this many fraction bits.
    static constexpr int fractionBits = 16;

    explicit constexpr TpdfDither(std::uint32_t seed = 1) noexcept
        : state_(seed != 0 ? seed : 1) // xorshift never leaves 0
    {
        previous_ = nextUniform();
    }

    // The next dither value in units of 2^-16 LSB, in (-65536, 65536).
    constexpr std::int32_t next() noexcept
    {
        const std::int32_t uniform = nextUniform();
        const std::int32_t value = uniform - previous_;
        previous_ = uniform;
        return value;
    }

    // Rounds value (with fractionBits fraction bits) to the nearest 16-bit sample after
    // adding dither, saturating at the 16-bit range.
    constexpr std::int16_t quantise(std::int64_t value) noexcept
    {
        return roundTo16(value + next());
    }

    // The same rounding without dither.
    static constexpr std::int16_t roundTo16(std::int64_t value) noexcept
    {
        constexpr std::int64_t half = std::int64_t{1} << (fractionBits - 1);
        const std::int64_t rounded = (value + half) >> fractionBits;
        return static_cast<std::int16_t>(std::clamp<std::int64_t>(rounded, INT16_MIN, INT16_MAX));
    }

private:
    // xorshift32 (Marsaglia 2003): fast, and plenty random for dither. Its top 16 bits are
    // the uniform value in units of 2^-16.
    constexpr std::int32_t nextUniform() noexcept
    {
        state_ ^= state_ << 13;
        state_ ^= state_ >> 17;
        state_ ^= state_ << 5;
        return static_cast<std::int32_t>(state_ >> 16);
    }

    std::uint32_t state_;
    std::int32_t previous_ = 0;
};

} // namespace flipsid
