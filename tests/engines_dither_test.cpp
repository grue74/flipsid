// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/engines: the high-pass TPDF dither used where reSID rounds to 16 bits.

#include <flipsid/engines/tpdf_dither.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace flipsid {
namespace {

constexpr int oneLsb = 1 << TpdfDither::fractionBits;

std::vector<std::int32_t> draw(TpdfDither& dither, int count)
{
    std::vector<std::int32_t> values(static_cast<std::size_t>(count));
    for (std::int32_t& value : values) {
        value = dither.next();
    }
    return values;
}

TEST_CASE("TPDF dither is triangular, zero-mean and high-pass")
{
    TpdfDither dither(12345);
    const std::vector<std::int32_t> values = draw(dither, 200000);

    double sum = 0.0;
    double sumSquares = 0.0;
    double lag1 = 0.0;
    int withinHalf = 0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const double v = static_cast<double>(values[i]) / oneLsb;
        REQUIRE(std::abs(values[i]) < oneLsb);
        sum += v;
        sumSquares += v * v;
        if (i > 0) {
            lag1 += v * static_cast<double>(values[i - 1]) / oneLsb;
        }
        withinHalf += std::abs(v) < 0.5 ? 1 : 0;
    }
    const double n = static_cast<double>(values.size());
    const double variance = sumSquares / n;

    CHECK(std::abs(sum / n) < 0.01);
    // Triangular on (-1, 1) LSB: variance 1/6, and 3/4 of the values within +-0.5.
    CHECK(variance == doctest::Approx(1.0 / 6.0).epsilon(0.02));
    CHECK(withinHalf / n == doctest::Approx(0.75).epsilon(0.01));
    // The difference of consecutive uniform values: neighbours correlate at -1/2, which
    // puts the noise at high frequencies.
    CHECK(lag1 / n / variance == doctest::Approx(-0.5).epsilon(0.02));
}

TEST_CASE("TPDF dither is deterministic per seed")
{
    TpdfDither a(7);
    TpdfDither b(7);
    TpdfDither c(8);
    const std::vector<std::int32_t> first = draw(a, 1000);
    CHECK(first == draw(b, 1000));
    CHECK(first != draw(c, 1000));

    // Seed 0 would lock xorshift at zero; it's mapped to a working seed.
    TpdfDither zero(0);
    const std::vector<std::int32_t> fromZero = draw(zero, 100);
    CHECK(std::any_of(fromZero.begin(), fromZero.end(), [](std::int32_t v) { return v != 0; }));
}

TEST_CASE("rounding to 16 bits")
{
    CHECK(TpdfDither::roundTo16(0) == 0);
    CHECK(TpdfDither::roundTo16(oneLsb / 2 - 1) == 0);
    CHECK(TpdfDither::roundTo16(oneLsb / 2) == 1);
    CHECK(TpdfDither::roundTo16(-oneLsb / 2) == 0);
    CHECK(TpdfDither::roundTo16(-oneLsb / 2 - 1) == -1);
    CHECK(TpdfDither::roundTo16(std::int64_t{1234} * oneLsb) == 1234);
    CHECK(TpdfDither::roundTo16(std::int64_t{40000} * oneLsb) == 32767);
    CHECK(TpdfDither::roundTo16(std::int64_t{-40000} * oneLsb) == -32768);
}

TEST_CASE("dithered rounding is unbiased and stays within one LSB")
{
    // A constant 0.3 LSB rounds to 0 every time without dither. With dither the average
    // comes out at 0.3: the rounding error no longer depends on the signal.
    TpdfDither dither(99);
    const std::int64_t value = oneLsb * 3 / 10;
    CHECK(TpdfDither::roundTo16(value) == 0);

    double sum = 0.0;
    constexpr int count = 100000;
    for (int i = 0; i < count; ++i) {
        const std::int16_t q = dither.quantise(value);
        REQUIRE(q >= -1);
        REQUIRE(q <= 1);
        sum += q;
    }
    CHECK(sum / count == doctest::Approx(0.3).epsilon(0.05));

    // Saturates instead of wrapping.
    CHECK(dither.quantise(std::int64_t{32767} * oneLsb + oneLsb / 2) == 32767);
    CHECK(dither.quantise(std::int64_t{-32768} * oneLsb - oneLsb / 2) == -32768);
}

} // namespace
} // namespace flipsid
